using System.Collections.ObjectModel;
using System.Collections.Specialized;
using System.ComponentModel;

namespace Sunfleck;

/// <summary>Independent, UI-thread projection. Call Refresh after changing a row's sort or filter keys.</summary>
public sealed class CollectionView<T> : ReadOnlyObservableCollection<T>, IDisposable, ICurrentItemSource
{
    public sealed record Group(string Key, int Start, int Count);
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
    private Func<T, string>? groupBy;
    public IReadOnlyList<Group> Groups { get; private set; } = [];
    public Predicate<T>? Filter { get => filter; set { filter = value; Refresh(); } }
    public Comparison<T>? Sort { get => sort; set { sort = value; Refresh(); } }
    public Func<T, string>? GroupBy { get => groupBy; set { groupBy = value; Refresh(); } }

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
    private void ListChanged(object? sender, ListChangedEventArgs args) => Refresh();

    public IDisposable DeferRefresh()
    {
        ObjectDisposedException.ThrowIf(disposed, this);
        ++depth;
        return new Deferral(this);
    }

    public void Refresh()
    {
        ObjectDisposedException.ThrowIf(disposed, this);
        pending = true;
        if (depth > 0) { return; }
        IEnumerable<T> rows = source;
        if (filter is { } include) { rows = rows.Where(item => include(item)); }
        if (sort is { } compare) { rows = rows.Order(Comparer<T>.Create(compare)); }
        var groups = new List<Group>();
        if (groupBy is { } key)
        {
            var ordered = rows.GroupBy(key, StringComparer.Ordinal).OrderBy(g => g.Key, StringComparer.Ordinal).ToArray();
            int start = 0;
            foreach (var group in ordered)
            {
                groups.Add(new Group(group.Key, start, group.Count()));
                start += group.Count();
            }
            rows = ordered.SelectMany(g => g);
        }
        var next = rows.ToArray();
        pending = false;
        if (next.Length == Count && groups.SequenceEqual(Groups))
        {
            int i = 0;
            while (i < Count && SameItem(this[i], next[i])) { ++i; }
            if (i == Count) { return; }
        }
        currency.Refresh(next.Length, index => next[index], () =>
        {
            Groups = groups.AsReadOnly();
            projection.Publish(next);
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
        if (source is INotifyCollectionChanged events) { events.CollectionChanged -= Changed; }
        else if (source is IBindingList { SupportsChangeNotification: true } list) { list.ListChanged -= ListChanged; }
        disposed = true;
    }
}
