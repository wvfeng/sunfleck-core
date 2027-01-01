using System.Collections.ObjectModel;
using System.Collections.Specialized;
using System.ComponentModel;
using Sunfleck;

internal static class CollectionGroupChecks
{
    private sealed class Row(string area, string kind, int rank) : INotifyPropertyChanged
    {
        private string kindValue = kind;
        private int rankValue = rank;
        public string Area { get; } = area;
        public string Kind
        {
            get => kindValue;
            set
            {
                kindValue = value;
                PropertyChanged?.Invoke(this, new(nameof(Kind)));
            }
        }
        public int Rank
        {
            get => rankValue;
            set
            {
                rankValue = value;
                PropertyChanged?.Invoke(this, new(nameof(Rank)));
            }
        }
        public event PropertyChangedEventHandler? PropertyChanged;
        internal int Handlers => PropertyChanged?.GetInvocationList().Length ?? 0;
    }

    private static void LiveNotifications(App app)
    {
        var source = new ObservableCollection<Row>();
        for (int i = 0; i < 2048; ++i) { source.Add(new("A", "X", i)); }
        using var view = new CollectionView<Row>(source);
        int filters = 0, keys = 0, comparisons = 0;
        using (view.DeferRefresh())
        {
            view.Filter = row => { ++filters; return row.Rank >= 0; };
            view.Sort = (a, b) => { ++comparisons; return a.Rank.CompareTo(b.Rank); };
            view.SetGroupLevels(row => { ++keys; return row.Area; }, row => { ++keys; return row.Kind; });
        }
        using var rows = app.CreatePropertyModel();
        rows.ObserveCollection(view);
        var firstId = rows.GetItem(0).Identity;
        int events = 0;
        bool nested = false;
        ((INotifyCollectionChanged)view).CollectionChanged += (_, change) =>
        {
            ++events;
            if (events == 1 && change.Action != NotifyCollectionChangedAction.Move)
            {
                throw new InvalidOperationException("A single sorted edit reset the projection.");
            }
            if (nested) { nested = false; source[1].Kind = "Z"; }
        };
        filters = keys = comparisons = 0;
        source[0].Rank = 3000;
        if (filters != 1 || keys != 2 || comparisons >= 32 || events != 1 || view[2047] != source[0] ||
            rows.GetItem(2047).Identity != firstId || rows.GroupCount != 2 || !view.MoveCurrentToLast())
        {
            throw new InvalidOperationException("A sorted move rescanned peers or lost native identity or groups.");
        }
        nested = true;
        source[0].Rank = 0;
        if (events != 3 || view[0] != source[0] || view[2047] != source[1] || view.CurrentItem != source[0] ||
            rows.GetGroupRange(2) != new CollectionGroupRange("Z", 2047, 1, 1))
        {
            throw new InvalidOperationException("An edit during collection publication was lost.");
        }
        bool edited = false;
        view.CurrentChanged += (_, _) =>
        {
            if (!edited) { edited = true; source[1].Kind = "X"; }
        };
        if (!view.MoveCurrentToLast() || !edited || view.CurrentItem != source[1] || view.CurrentPosition != 1 ||
            rows.GroupCount != 2 || rows.GetGroupRange(1).Count != source.Count)
        {
            throw new InvalidOperationException("A nested edit during currency navigation left stale groups.");
        }
    }

    private static void DuplicateSubscriptions()
    {
        var item = new Row("A", "X", 2);
        var other = new Row("B", "Y", 1);
        var source = new ObservableCollection<Row> { item, item, other };
        CollectionView<Row>? closing = null;
        source.CollectionChanged += (_, _) => closing?.Dispose();
        using var view = new CollectionView<Row>(source) { Filter = row => row.Rank >= 0 };
        view.SetGroupLevels(row => row.Area, row => row.Kind);
        item.Rank = -1;
        if (view.Count != 1 || item.Handlers != 1) { throw new InvalidOperationException("Duplicate subscription."); }
        item.Rank = 0;
        if (view.Groups[0].Count != 2) { throw new InvalidOperationException("Hidden duplicates stopped updating."); }
        source.RemoveAt(0);
        if (item.Handlers != 1) { throw new InvalidOperationException("A surviving occurrence was detached."); }
        source.RemoveAt(0);
        if (item.Handlers != 0 || other.Handlers != 1) { throw new InvalidOperationException("Removed row still observed."); }
        closing = view;
        source.Add(item); // The in-flight invocation list still contains the disposed view.
        if (item.Handlers != 0 || other.Handlers != 0) { throw new InvalidOperationException("Disposed view retained rows."); }
    }

    public static void Run()
    {
        using var app = new App(Renderer.Software, headless: true);
        LiveNotifications(app);
        DuplicateSubscriptions();
        var chosen = new Row("A", "X", 3);
        var other = new Row("A", "Y", 1);
        var hidden = new Row("A", "X", -1);
        var source = new ObservableCollection<Row> { new("B", "X", 2), chosen, other, hidden };
        using var view = new CollectionView<Row>(source)
        {
            Filter = row => row.Rank >= 0,
            Sort = (a, b) => a.Rank.CompareTo(b.Rank)
        };
        view.SetGroupLevels(row => row.Area, row => row.Kind);
        using var rows = app.CreatePropertyModel();
        rows.ObserveCollection(view, row => row.Kind);
        if (view.Groups.Count != 2 || view.Groups[0].Children.Count != 2 || !view.MoveCurrentTo(chosen) ||
            rows.GroupCount != 5 || rows.GetGroupRange(1) != new CollectionGroupRange("X", 0, 1, 1))
        {
            throw new InvalidOperationException("Missing typed or native group ranges.");
        }
        app.LoadFleck("""
            <Window xmlns="urn:sunfleck:v1"><DataGrid Id="grid" SelectionUnit="Cell"/></Window>
            """);
        var grid = app.FindFleckNode("grid");
        grid.SetGridColumns(new DataGridColumn("Rank", "Rank"));
        grid.SetItemsSource(rows);
        app.OpenWindow();
        var host = new HostedSurface(app);
        host.Resize(480, 480);
        app.Poll();
        var id = rows.GetItem(0).Identity;
        var before = grid.GetRealizedItem(id) ?? throw new InvalidOperationException("Missing first row.");
        if (before.ToWindow(default).Y <= 50)
        {
            throw new InvalidOperationException("Group headers did not reserve space above the first row.");
        }
        grid.SelectCell(id, 0);
        var second = rows.GetItem(1).Identity;
        other.Kind = "X";
        app.Poll();
        if (rows.GetItem(0) != (second, "X") || rows.GetItem(1).Identity != id ||
            rows.GetGroupRange(1).Count != 2 || !grid.IsCellSelected(id, 0) || view.CurrentItem != chosen)
        {
            throw new InvalidOperationException("Regrouping reassigned an identity, label, current item or selection.");
        }
        hidden.Rank = 0;
        if (view.Count != 4 || view[0] != hidden || rows.GetItem(2).Identity != id)
        {
            throw new InvalidOperationException("Filtered-out rows stopped receiving property notifications.");
        }
        using (view.DeferRefresh())
        {
            hidden.Rank = -1;
            other.Rank = 6;
            if (view.Count != 4) { throw new InvalidOperationException("Live refresh escaped a deferral."); }
        }
        app.Poll();
        if (view.Count != 3 || view[0] != chosen || rows.GetItem(0).Identity != id || !grid.IsCellSelected(id, 0))
        {
            throw new InvalidOperationException("Live sorting or filtering lost the selected row.");
        }
        using var projected = app.CreatePropertyModel();
        projected.SetCollectionView(rows);
        projected.SetGroupPaths("Area", "Kind");
        if (projected.GroupCount != 4 || projected.GetGroupRange(3).Level != 1)
        {
            throw new InvalidOperationException("Native model path grouping failed.");
        }
        view.SetGroupLevels();
        view.IsLiveShaping = false;
        other.Rank = -1;
        if (view.Count != 3 || rows.GroupCount != 0) { throw new InvalidOperationException("Live shaping opt-out failed."); }
        view.Refresh();
        if (view.Count != 2) { throw new InvalidOperationException("Manual refresh failed."); }
    }
}
