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
    private sealed class Position(int sourceIndex)
    {
        internal int Source { get; } = sourceIndex;
        internal int Visible = -1;
    }
    private Dictionary<INotifyPropertyChanged, Position> observed = new(ReferenceEqualityComparer.Instance);
    private bool indexed;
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

    public bool MoveCurrentTo(object? item) => Navigate(() => currency.MoveTo(item));
    public bool MoveCurrentToPosition(int position) => Navigate(() => currency.MoveToPosition(position));

    private bool Navigate(Func<bool> move)
    {
        ObjectDisposedException.ThrowIf(disposed, this);
        if (refreshing) { return move(); }
        refreshing = true;
        try { return move(); }
        finally
        {
            refreshing = false;
            if (pending && !disposed && depth == 0) { Refresh(); }
        }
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

    private void Changed(object? sender, NotifyCollectionChangedEventArgs args)
    {
        if (!disposed) { Refresh(); }
    }
    private void ListChanged(object? sender, ListChangedEventArgs args)
    {
        if (!disposed && (live || args.ListChangedType != ListChangedType.ItemChanged || args.PropertyDescriptor is null))
        {
            Refresh();
        }
    }

    private void RowChanged(object? sender, PropertyChangedEventArgs args)
    {
        if (disposed || !live) { return; }
        if (sender is not INotifyPropertyChanged row) { RequestRefresh(false); }
        else if (observed.TryGetValue(row, out var position))
        {
            if (indexed && (source.Count != observed.Count || !ReferenceEquals(source[position.Source], row)))
            {
                Refresh();
                return;
            }
            RequestRefresh(false, indexed ? position : null);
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
        bool track = live && (filter is not null || sort is not null || levels.Length != 0);
        var next = new Dictionary<INotifyPropertyChanged, Position>(track ? source.Count : 0, ReferenceEqualityComparer.Instance);
        if (track)
        {
            for (int i = 0; i < source.Count; ++i)
            {
                if (source[i] is INotifyPropertyChanged item && !next.ContainsKey(item))
                {
                    next.Add(item, new Position(i));
                }
            }
        }
        foreach (var item in observed.Keys)
        {
            if (!next.ContainsKey(item)) { item.PropertyChanged -= RowChanged; }
        }
        foreach (var item in next.Keys)
        {
            if (!observed.ContainsKey(item)) { item.PropertyChanged += RowChanged; }
        }
        observed = next;
        // Duplicate occurrences share one subscription. A change to such an
        // object can move several rows at once, so use the full stable projection.
        indexed = track && !typeof(T).IsValueType && observed.Count == source.Count;
    }

    public IDisposable DeferRefresh()
    {
        ObjectDisposedException.ThrowIf(disposed, this);
        ++depth;
        return new Deferral(this);
    }

    public void Refresh() => RequestRefresh(true);

    private void RequestRefresh(bool observe, Position? changed = null)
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
                if (changed is null) { Project(); }
                else { UpdateRow(changed); }
                changed = null;
            }
            while (pending && !disposed && depth == 0);
        }
        catch
        {
            // A failed getter or consumer must not leave a usable stale index.
            indexed = false;
            observePending = true;
            throw;
        }
        finally
        {
            refreshing = false;
        }
    }

    private Position Locate(T item) => observed[(INotifyPropertyChanged)(object)item!];

    private void UpdateRow(Position changed)
    {
        var selectors = levels;
        T item = source[changed.Source];
        int before = changed.Visible;
        bool include = filter?.Invoke(item) ?? true;
        if (before < 0 && !include) { return; }
        var keys = include && selectors.Length > 0 ? new string[selectors.Length] : Array.Empty<string>();
        for (int i = 0; i < keys.Length; ++i) { keys[i] = selectors[i](item) ?? string.Empty; }
        if (pending || disposed) { return; }

        // Remove the changed row virtually. Its peers are still sorted, including
        // source-order ties and the nested group ranges of the old projection.
        int others = Count - (before >= 0 ? 1 : 0);
        int after = -1;
        if (include)
        {
            int low = 0, high = others;
            while (low < high)
            {
                int mid = low + (high - low) / 2;
                int index = before >= 0 && mid >= before ? mid + 1 : mid;
                int order = CompareGroup(index, keys);
                if (order == 0) { order = sort?.Invoke(this[index], item) ?? 0; }
                if (pending || disposed) { return; }
                if (order == 0) { order = Locate(this[index]).Source.CompareTo(changed.Source); }
                if (order < 0) { low = mid + 1; }
                else { high = mid; }
            }
            after = low;
        }
        bool regroup = selectors.Length != 0 && (before < 0 || !include || CompareGroup(before, keys) != 0);
        if (before == after && !regroup) { return; }
        var groups = Groups;
        if (regroup)
        {
            if (before >= 0) { groups = ChangeGroups(groups, before, null, 0); }
            if (include) { groups = ChangeGroups(groups, after, keys, 0); }
        }
        T Next(int index)
        {
            if (index == after) { return item; }
            int peer = include && index > after ? index - 1 : index;
            return this[before >= 0 && peer >= before ? peer + 1 : peer];
        }
        currency.Refresh(others + (include ? 1 : 0), index => Next(index), () =>
        {
            Groups = groups;
            changed.Visible = after;
            if (before < 0) { projection.Insert(after, item); }
            else if (!include) { projection.RemoveAt(before); }
            else { projection.Move(before, after); }
            if (disposed) { return; }
            int first = before < 0 ? after : !include ? before : Math.Min(before, after);
            int end = before < 0 || !include ? Count : Math.Max(before, after) + 1;
            for (int i = first; i < end; ++i) { Locate(this[i]).Visible = i; }
            if (regroup) { OnPropertyChanged(new PropertyChangedEventArgs(nameof(Groups))); }
        });
    }

    private int CompareGroup(int index, string[] keys)
    {
        var groups = Groups;
        foreach (var key in keys)
        {
            int low = 0, high = groups.Count;
            while (low < high)
            {
                int mid = low + (high - low) / 2;
                if (groups[mid].Start <= index) { low = mid + 1; }
                else { high = mid; }
            }
            var group = groups[low - 1];
            int order = StringComparer.Ordinal.Compare(group.Key, key);
            if (order != 0) { return order; }
            groups = group.Children;
        }
        return 0;
    }

    private static Group Shift(Group group, int delta) => group with
    {
        Start = group.Start + delta,
        Children = group.Children.Count == 0 ? group.Children :
            Array.AsReadOnly(group.Children.Select(child => Shift(child, delta)).ToArray())
    };

    // A removal follows the old ranges. An insertion follows the new keys.
    // Reuse unaffected subtrees so callers can keep immutable group snapshots.
    private static IReadOnlyList<Group> ChangeGroups(IReadOnlyList<Group> groups, int index, string[]? keys, int level)
    {
        var result = new List<Group>(groups.Count + 1);
        bool found = false;
        foreach (var group in groups)
        {
            int order = keys is null ? (index >= group.Start + group.Count ? -1 : 0)
                : StringComparer.Ordinal.Compare(group.Key, keys[level]);
            if (!found && order < 0) { result.Add(group); continue; }
            if (!found && order == 0)
            {
                found = true;
                int count = group.Count + (keys is null ? -1 : 1);
                if (count != 0)
                {
                    var children = group.Children.Count == 0 ? group.Children :
                        ChangeGroups(group.Children, index, keys, level + 1);
                    result.Add(group with { Count = count, Children = children });
                }
                continue;
            }
            if (!found) { result.Add(NewBranch()); found = true; }
            result.Add(Shift(group, keys is null ? -1 : 1));
        }
        if (!found) { result.Add(NewBranch()); }
        return result.AsReadOnly();

        Group NewBranch()
        {
            var group = new Group(keys![^1], index, 1);
            for (int i = keys.Length - 2; i >= level; --i)
            {
                group = new Group(keys[i], index, 1) { Children = Array.AsReadOnly(new[] { group }) };
            }
            return group;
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

    private static IReadOnlyList<Group> GroupRows(IEnumerable<T> rows, Func<T, string>[] selectors, int level, List<T> result)
    {
        var groups = new List<Group>();
        var key = selectors[level];
        var ordered = rows.GroupBy(item => key(item) ?? string.Empty, StringComparer.Ordinal)
            .OrderBy(group => group.Key, StringComparer.Ordinal);
        foreach (var group in ordered)
        {
            int start = result.Count;
            IReadOnlyList<Group> children = [];
            if (level + 1 == selectors.Length) { result.AddRange(group); }
            else { children = GroupRows(group, selectors, level + 1, result); }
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
            groups = GroupRows(rows, levels, 0, grouped);
            rows = grouped;
        }
        var next = rows.ToArray();
        if (pending || disposed) { return; }
        if (indexed)
        {
            foreach (var position in observed.Values) { position.Visible = -1; }
            for (int i = 0; i < next.Length; ++i) { Locate(next[i]).Visible = i; }
        }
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
        if (disposed) { return; }
        disposed = true;
        foreach (var item in observed.Keys)
        {
            item.PropertyChanged -= RowChanged;
        }
        observed.Clear();
        if (source is INotifyCollectionChanged events) { events.CollectionChanged -= Changed; }
        else if (source is IBindingList { SupportsChangeNotification: true } list) { list.ListChanged -= ListChanged; }
    }
}
