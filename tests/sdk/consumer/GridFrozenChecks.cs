using Sunfleck;

internal static class GridFrozenChecks
{
    public static void Run()
    {
        using var app = new App(Renderer.Software, headless: true);
        using var model = app.LoadFleck("""
            <Window xmlns="urn:sunfleck:v1">
              <DataGrid Id="grid" ItemsSource="{Binding Rows}" FrozenColumnCount="1" Height="160">
                <DataGrid.Columns>
                  <DataGridTextColumn Header="Key" Binding="{Binding Key}" Width="96"/>
                  <DataGridTextColumn Header="First" Binding="{Binding Name}" Width="240"/>
                  <DataGridTextColumn Header="Second" Binding="{Binding Name}" Width="240"/>
                  <DataGridTextColumn Header="Last" Binding="{Binding Name}" Width="240"/>
                </DataGrid.Columns>
              </DataGrid>
            </Window>
            """, new { Rows = new[] { new { Key = "id", Name = "value" } } });
        var grid = app.FindFleckNode("grid");
        app.OpenWindow();
        var host = new HostedSurface(app);
        host.Resize(540, 300, 144);
        app.Poll();
        var identity = grid.GetChild(TreeKind.Visual, 0).ItemIdentity;
        Node Cell(uint column) => grid.GetRealizedItem(identity, column) ??
            throw new InvalidOperationException($"Column {column} is missing.");
        var left = Cell(0).ToWindow(default).X;
        if (grid.FrozenColumnCount != 1 || Cell(0).Text != "id")
        {
            throw new InvalidOperationException("The declared frozen column was not applied.");
        }
        grid.RevealItem(identity, 3);
        app.Poll();
        var offset = grid.ScrollMetrics.Left;
        if (grid.RevealStatus != RevealStatus.Completed || offset <= 0 || Cell(3).Text != "value" ||
            grid.GetRealizedItem(identity, 1) is not null || Cell(0).ToWindow(default).X != left)
        {
            throw new InvalidOperationException("The virtual column range displaced the frozen cell.");
        }
        grid.RevealItem(identity, 0);
        app.Poll();
        if (grid.ScrollMetrics.Left != offset)
        {
            throw new InvalidOperationException("Revealing a frozen column scrolled the other columns.");
        }
        grid.SetColumnWidth(0, 120);
        grid.ScrollTo(264, 0);
        app.Poll();
        if (Cell(0).ToWindow(default).X != left || Math.Abs(Cell(2).ToWindow(default).X - left - 96) > 0.01)
        {
            throw new InvalidOperationException("The resized column and scrolling cells are misaligned.");
        }
        grid.FrozenColumnCount = 0;
        app.Poll();
        if (grid.FrozenColumnCount != 0 || grid.GetRealizedItem(identity, 0) is not null)
        {
            throw new InvalidOperationException("Clearing the frozen prefix did not restore virtualization.");
        }
    }
}
