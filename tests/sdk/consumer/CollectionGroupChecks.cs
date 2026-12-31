using System.Collections.ObjectModel;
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
    }

    public static void Run()
    {
        using var app = new App(Renderer.Software, headless: true);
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
