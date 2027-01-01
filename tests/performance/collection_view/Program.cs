using System.Collections.ObjectModel;
using System.Collections.Specialized;
using System.ComponentModel;
using System.Diagnostics;
using Sunfleck;

// Run against an installed SDK. Timing excludes setup, warm-up and assertions.
Console.WriteLine("bound rows edit median_us bytes_per_edit filters_per_edit keys_per_edit comparisons_per_edit events");
Measure(10000, false);
Measure(2000, true);

static void Measure(int count, bool bound)
{
    var source = new ObservableCollection<Row>(Enumerable.Range(0, count).Select(i => new Row(i)));
    using var view = new CollectionView<Row>(source);
    int filters = 0, keys = 0, comparisons = 0, events = 0;
    using (view.DeferRefresh())
    {
        view.Filter = row => { ++filters; return row.Rank >= 0; };
        view.Sort = (a, b) => { ++comparisons; return a.Rank.CompareTo(b.Rank); };
        view.SetGroupLevels(row => { ++keys; return row.Area; }, row => { ++keys; return row.Kind; });
    }
    using var app = bound ? new App(Renderer.Software, headless: true) : null;
    using var model = app?.CreatePropertyModel();
    model?.ObserveCollection(view);
    ((INotifyCollectionChanged)view).CollectionChanged += (_, _) => ++events;
    var item = source[0];
    var id = model?.GetItem(0).Identity;
    var handlers = item.Handlers;
    Sample("same", toggle => item.Rank = toggle ? 1 : 0);
    Sample("move", toggle => item.Rank = toggle ? count * 2 + 1 : 0);
    Sample("regroup", toggle => item.Area = toggle ? "6" : "0");
    Sample("filter", toggle => item.Rank = toggle ? -1 : 0);

    void Sample(string edit, Action<bool> change)
    {
        const int samples = 20;
        for (int i = 0; i < 8; ++i) { change(i % 2 == 0); }
        filters = keys = comparisons = events = 0;
        var times = new double[samples];
        long bytes = 0;
        for (int i = 0; i < samples; ++i)
        {
            var allocated = GC.GetAllocatedBytesForCurrentThread();
            var start = Stopwatch.GetTimestamp();
            change(i % 2 == 0);
            times[i] = Stopwatch.GetElapsedTime(start).TotalMicroseconds;
            bytes += GC.GetAllocatedBytesForCurrentThread() - allocated;
        }
        Array.Sort(times);
        double median = (times[samples / 2 - 1] + times[samples / 2]) / 2;
        if (view.Count != count || view[0] != item || view.Groups.Count != 8 || item.Handlers != handlers ||
            events != (edit == "same" ? 0 : samples) ||
            (model is not null && (model.GroupCount != 48 || (edit != "filter" && model.GetItem(0).Identity != id))))
        {
            throw new InvalidOperationException($"Unexpected projection after {edit}.");
        }
        Console.WriteLine(FormattableString.Invariant(
            $"{bound} {count} {edit} {median:F2} {bytes / samples} {filters / samples} {keys / samples} {comparisons / samples} {events}"));
    }
}

sealed class Row(int index) : INotifyPropertyChanged
{
    public int Rank
    {
        get;
        set { field = value; PropertyChanged?.Invoke(this, new(nameof(Rank))); }
    } = index * 2;
    public string Area
    {
        get;
        set { field = value; PropertyChanged?.Invoke(this, new(nameof(Area))); }
    } = (index % 8).ToString();
    public string Kind { get; } = (index % 5).ToString();
    internal int Handlers => PropertyChanged?.GetInvocationList().Length ?? 0;
    public event PropertyChangedEventHandler? PropertyChanged;
}
