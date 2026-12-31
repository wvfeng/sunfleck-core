using System.Collections.ObjectModel;
using System.Collections.Specialized;
using System.ComponentModel;

namespace Sunfleck;

/// <summary>Independent UI-thread projection. Notifying rows are observed even while filtered out.</summary>
public sealed class CollectionView<T> : ReadOnlyObservableCollection<T>, IDisposable, ICurrentItemSource, IGroupedRows
{
    public sealed record Group(string Key, int Start, int Count)
    {
        public IReadOnlyList<Group> Children { get; init; } = [];
    }
    private sealed class Projection : ObservableCollection<T>
    {
        internal void Publish(T[] next)
        {
            CheckReentrancy();
            bool countChanged = next.Length != Count;
            Items.Clear();
            foreach (var item in next) { Items.Add(item); }
            if (countChanged) { OnPropertyChanged(new PropertyChangedEventArgs(nameof(Count))); }
            OnPropertyChanged(new PropertyChangedEventArgs("Item[]"));
            OnCollectionChanged(new NotifyCollectionChangedEventArgs(NotifyCollectionChangedAction.Reset));
        }
    }

    private sealed class Deferral(CollectionView<T> owner) : IDisposable
    {
        private CollectionView<T>? active = owner;
        public void Dispose()
        {
            var view = Interlocked.Exchange(ref active, null);
            if (view is not null && --view.depth == 0 && view.pending && !view.disposed) { view.Refresh(); }
        }
    }

    private readonly IReadOnlyList<T> source;
    private readonly Projection projection;
    private readonly CollectionCurrency currency;
    private int depth;
    private bool pending;
    private bool disposed;
    private Predicate<T>? filter;
    private Comparison<T>? sort;
    private Func<T, string>[] levels = [];
    private readonly HashSet<INotifyPropertyChanged> observed = new(ReferenceEqualityComparer.Instance);
    private bool live = true;
    private bool refreshing;
    private bool observePending;
    public IReadOnlyList<Group> Groups { get; private set; } = [];
    public Predicate<T>? Filter { get => filter; set { filter = value; Refresh(); } }
    public Comparison<T>? Sort { get => sort; set { sort = value; Refresh(); } }
    public Func<T, string>? GroupBy
    {
        get => levels.FirstOrDefault();
        set
        {
            levels = value is null ? [] : [value];
            Refresh();
        }
    }

    public bool IsLiveShaping
    {
        get => live;
        set
        {
            live = value;
            Refresh();
        }
    }

    /// <summary>Group outermost first. Pass no selectors to return to a flat view.</summary>
    public void SetGroupLevels(params Func<T, string>[] selectors)
    {
        ArgumentNullException.ThrowIfNull(selectors);
        foreach (var selector in selectors)
        {
            ArgumentNullException.ThrowIfNull(selector);
        }
        levels = selectors.ToArray();
        Refresh();
    }

    void IGroupedRows.PublishGroups(PropertyModel model)
    {
        var ranges = new List<CollectionGroupRange>();
        void Append(IReadOnlyList<Group> siblings, uint level)
        {
            foreach (var group in siblings)
            {
                ranges.Add(new(group.Key, (uint)group.Start, (uint)group.Count, level));
                Append(group.Children, level + 1);
            }
        }
        Append(Groups, 0);
        model.SetGroupRanges(ranges);
    }

    CollectionCurrency ICurrentItemSource.Currency => currency;
    Type ICurrentItemSource.ElementType => typeof(T);
    public object? CurrentItem => currency.Item;
    public int CurrentPosition => currency.Position;
    public bool IsCurrentBeforeFirst => currency.BeforeFirst;
    public bool IsCurrentAfterLast => currency.AfterLast;
    public event EventHandler<CurrentChangingEventArgs>? CurrentChanging
    {
        add => currency.CurrentChanging += value;
        remove => currency.CurrentChanging -= value;
    }
    public event EventHandler? CurrentChanged
    {
        add => currency.CurrentChanged += value;
        remove => currency.CurrentChanged -= value;
    }

    public bool MoveCurrentTo(object? item)
    {
        ObjectDisposedException.ThrowIf(disposed, this);
        return currency.MoveTo(item);
    }

    public bool MoveCurrentToPosition(int position)
    {
        ObjectDisposedException.ThrowIf(disposed, this);
        return currency.MoveToPosition(position);
    }

    public bool MoveCurrentToFirst() => MoveCurrentToPosition(Count == 0 ? -1 : 0);
    public bool MoveCurrentToLast() => MoveCurrentToPosition(Count - 1);
    public bool MoveCurrentToNext() => MoveCurrentToPosition(IsCurrentAfterLast ? CurrentPosition : CurrentPosition + 1);
    public bool MoveCurrentToPrevious() => MoveCurrentToPosition(IsCurrentBeforeFirst ? CurrentPosition : CurrentPosition - 1);

    public CollectionView(IReadOnlyList<T> source) : this(source, new Projection()) { }
    private CollectionView(IReadOnlyList<T> source, Projection projection) : base(projection)
    {
        this.source = source ?? throw new ArgumentNullException(nameof(source));
        this.projection = projection;
        currency = new CollectionCurrency(this, 0, index => this[index]);
        currency.PropertyChanged += name => OnPropertyChanged(new PropertyChangedEventArgs(name));
        Refresh();
        if (source is INotifyCollectionChanged events) { events.CollectionChanged += Changed; }
        else if (source is IBindingList { SupportsChangeNotification: true } list) { list.ListChanged += ListChanged; }
    }

    private void Changed(object? sender, NotifyCollectionChangedEventArgs args) => Refresh();
    private void ListChanged(object? sender, ListChangedEventArgs args)
    {
        if (live || args.ListChangedType != ListChangedType.ItemChanged || args.PropertyDescriptor is null)
        {
            Refresh();
        }
    }

    private void RowChanged(object? sender, PropertyChangedEventArgs args)
    {
        if (!disposed && live)
        {
            RequestRefresh(false);
        }
    }

    private void ObserveRows()
    {
        // BindingList<T> already relays row changes as ListChanged. Track each
        // reference once even when it occurs multiple times in the collection.
        if (source is IRaiseItemChangedEvents { RaisesItemChangedEvents: true } &&
            source is not INotifyCollectionChanged)
        {
            return;
        }
        var next = new HashSet<INotifyPropertyChanged>(ReferenceEqualityComparer.Instance);
        if (live && (filter is not null || sort is not null || levels.Length != 0))
        {
            foreach (var row in source)
            {
                if (row is INotifyPropertyChanged item && next.Add(item) && observed.Add(item))
                {
                    item.PropertyChanged += RowChanged;
                }
            }
        }
        observed.RemoveWhere(item =>
        {
            if (next.Contains(item))
            {
                return false;
            }
            item.PropertyChanged -= RowChanged;
            return true;
        });
    }

    public IDisposable DeferRefresh()
    {
        ObjectDisposedException.ThrowIf(disposed, this);
        ++depth;
        return new Deferral(this);
    }

    public void Refresh() => RequestRefresh(true);

    private void RequestRefresh(bool observe)
    {
        ObjectDisposedException.ThrowIf(disposed, this);
        pending = true;
        observePending |= observe;
        if (depth > 0 || refreshing) { return; }
        refreshing = true;
        try
        {
            do
            {
                pending = false;
                if (observePending)
                {
                    observePending = false;
                    ObserveRows();
                }
                Project();
            }
            while (pending && !disposed && depth == 0);
        }
        finally
        {
            refreshing = false;
        }
    }

    private static bool SameGroups(IReadOnlyList<Group> first, IReadOnlyList<Group> second)
    {
        if (first.Count != second.Count) { return false; }
        for (int i = 0; i < first.Count; ++i)
        {
            var a = first[i];
            var b = second[i];
            if (a.Key != b.Key || a.Start != b.Start || a.Count != b.Count || !SameGroups(a.Children, b.Children))
            {
                return false;
            }
        }
        return true;
    }

    private IReadOnlyList<Group> GroupRows(IEnumerable<T> rows, int level, List<T> result)
    {
        var groups = new List<Group>();
        var key = levels[level];
        var ordered = rows.GroupBy(item => key(item) ?? string.Empty, StringComparer.Ordinal)
            .OrderBy(group => group.Key, StringComparer.Ordinal);
        foreach (var group in ordered)
        {
            int start = result.Count;
            IReadOnlyList<Group> children = [];
            if (level + 1 == levels.Length) { result.AddRange(group); }
            else { children = GroupRows(group, level + 1, result); }
            groups.Add(new Group(group.Key, start, result.Count - start) { Children = children });
        }
        return groups.AsReadOnly();
    }

    private void Project()
    {
        IEnumerable<T> rows = source;
        if (filter is { } include) { rows = rows.Where(item => include(item)); }
        if (sort is { } compare) { rows = rows.Order(Comparer<T>.Create(compare)); }
        IReadOnlyList<Group> groups = [];
        if (levels.Length != 0)
        {
            var grouped = new List<T>();
            groups = GroupRows(rows, 0, grouped);
            rows = grouped;
        }
        var next = rows.ToArray();
        bool groupsChanged = !SameGroups(groups, Groups);
        if (next.Length == Count && !groupsChanged)
        {
            int i = 0;
            while (i < Count && SameItem(this[i], next[i])) { ++i; }
            if (i == Count) { return; }
        }
        currency.Refresh(next.Length, index => next[index], () =>
        {
            Groups = groups;
            projection.Publish(next);
            if (groupsChanged)
            {
                OnPropertyChanged(new PropertyChangedEventArgs(nameof(Groups)));
            }
        });
    }

    private static bool SameItem(T current, T next)
    {
        if (!typeof(T).IsValueType) { return ReferenceEquals(current, next); }
        if (!EqualityComparer<T>.Default.Equals(current, next)) { return false; }
        // Value equality ignores metadata that changes the displayed value.
        return (current, next) switch
        {
            (DateTimeOffset left, DateTimeOffset right) => left.Offset == right.Offset,
            (DateTime left, DateTime right) => left.Kind == right.Kind,
            (decimal left, decimal right) => left.Scale == right.Scale,
            _ => true
        };
    }

    public void Dispose()
    {
        foreach (var item in observed)
        {
            item.PropertyChanged -= RowChanged;
        }
        observed.Clear();
        if (source is INotifyCollectionChanged events) { events.CollectionChanged -= Changed; }
        else if (source is IBindingList { SupportsChangeNotification: true } list) { list.ListChanged -= ListChanged; }
        disposed = true;
    }
}
