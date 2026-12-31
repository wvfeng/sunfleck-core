using Sunfleck;

internal static class GridSelectionChecks
{
    public static void Run()
    {
        using var app = new App(Renderer.Software, headless: true);
        using var first = app.CreatePropertyModel().Add("Value", () => 8);
        using var second = app.CreatePropertyModel().Add("Value", () => 1);
        using var rows = app.CreatePropertyModel();
        using var view = app.CreatePropertyModel();
        rows.EnableTextCollection();
        rows.SpliceModels(0, 0, ("first", first), ("second", second), ("third", first));
        view.SetCollectionView(rows);
        app.LoadFleck("""
            <Window xmlns="urn:sunfleck:v1">
              <DataGrid Id="grid" SelectionUnit="Cell" FrozenColumnCount="1"/>
            </Window>
            """);
        var grid = app.FindFleckNode("grid");
        grid.SetGridColumns(new("Value", "A"), new("Value", "B"), new("Value", "C"));
        grid.SetItemsSource(view);
        app.OpenWindow();
        app.Poll();
        var a = rows.GetItem(0).Identity;
        var b = rows.GetItem(1).Identity;
        var c = rows.GetItem(2).Identity;
        var changes = new List<GridChangedEvent>();
        grid.OnGridChanged(changes.Add);
        grid.SelectCell(c, 2);
        grid.SelectCell(a, 1, extend: true);
        if (grid.GridSelectionUnit != GridSelectionUnit.Cell || grid.FrozenColumnCount != 1 ||
            grid.CellSelection != new GridCellSelection(c, a, 2, 1) ||
            !grid.IsCellSelected(b, 1) || grid.IsCellSelected(b, 0) ||
            !grid.SelectedCellRows().SequenceEqual(new[] { a, b, c }) ||
            changes.Count != 2 || changes[^1].Change != GridChange.CellSelectionChanged || changes[^1].Column != 1)
        {
            throw new Exception("Installed DataGrid range or callback did not round-trip.");
        }
        grid.SortColumn(0);
        app.Poll();
        view.SetCollectionView(rows, filter: "second");
        app.Poll();
        if (grid.GetChild(TreeKind.Visual, 0).ItemIdentity != b ||
            !grid.IsCellSelected(a, 2) || !grid.IsCellSelected(c, 1))
        {
            throw new Exception("A filter discarded the selected identities.");
        }
        view.SetCollectionView(rows);
        app.Poll();
        rows.SpliceItems(1, 1);
        app.Poll();
        if (grid.IsCellSelected(b, 1) || !grid.SelectedCellRows().SequenceEqual(new[] { a, c }))
        {
            throw new Exception("Removed or recycled rows retained a cell selection.");
        }
        grid.ClearCellSelection();
        grid.SetGridSelectionUnit(GridSelectionUnit.Row);
        if (grid.CellSelection != default || grid.SelectedCellRows().Length != 0 ||
            grid.GridSelectionUnit != GridSelectionUnit.Row)
        {
            throw new Exception("Clearing an installed cell range failed.");
        }
        grid.OnGridChanged(null);
    }
}
