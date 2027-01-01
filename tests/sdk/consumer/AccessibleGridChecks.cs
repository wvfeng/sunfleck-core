using Sunfleck;

internal static class AccessibleGridChecks
{
    private sealed class Row(int index)
    {
        public int Key { get; } = index;
        public string Name { get; } = $"姓名 {index}";
        public int Value { get; set; } = 1000 + index;
    }

    public static void Run()
    {
        using var app = new App(Renderer.Software, headless: true);
        using var model = app.LoadFleck("""
            <Window xmlns="urn:sunfleck:v1">
              <DataGrid Id="grid" ItemsSource="{Binding Rows}" FrozenColumnCount="1" SelectionUnit="Cell" Height="160">
                <DataGrid.Columns>
                  <DataGridTextColumn Header="Key" Binding="{Binding Key}" Width="76"/>
                  <DataGridTextColumn Header="姓名" Binding="{Binding Name}" Width="320"/>
                  <DataGridTemplateColumn Header="Value" Width="240" Binding="{Binding Value}">
                    <DataGridTemplateColumn.CellTemplate>
                      <DataTemplate><TextBlock Text="{Binding Value}"/></DataTemplate>
                    </DataGridTemplateColumn.CellTemplate>
                    <DataGridTemplateColumn.CellEditingTemplate>
                      <DataTemplate><TextBox Text="{Binding Value, Mode=TwoWay, UpdateSourceTrigger=Explicit}"/></DataTemplate>
                    </DataGridTemplateColumn.CellEditingTemplate>
                  </DataGridTemplateColumn>
                </DataGrid.Columns>
              </DataGrid>
            </Window>
            """, new { Rows = Enumerable.Range(0, 100).Select(i => new Row(i)).ToArray() });
        var grid = app.FindFleckNode("grid");
        app.OpenWindow();
        var host = new HostedSurface(app);
        host.Resize(540, 300, 144);
        host.Focus(true);
        app.Poll();
        var first = grid.GetAccessibleCell(0, 0);
        var header = grid.GetAccessibleColumnHeader(0);
        if (grid.AccessibleGridSize != (100u, 3u) || !first.Visible || !first.Frozen || first.Text != "0" ||
            first.Bounds.Width <= 0 || header.Text != "Key" || header.Bounds.X != first.Bounds.X ||
            grid.GetAccessibleColumnHeader(1).Text != "姓名")
        {
            throw new InvalidOperationException("Accessible grid shape, text or frozen header geometry is incorrect.");
        }
        grid.SelectCell(first.Identity, 0);
        var last = grid.GetAccessibleCell(99, 2);
        if (last.Visible || last.Bounds != default || last.Frozen || last.Text != "1099" ||
            grid.GetAccessibleCell(99, 1).Text != "姓名 99" || grid.GetRealizedItem(last.Identity) is not null ||
            !grid.GetAccessibleCell(0, 0).Selected)
        {
            throw new InvalidOperationException("Reading a virtual row changed selection or realized a container.");
        }
        grid.ScrollCellIntoView(99, 2);
        app.Poll();
        var visible = grid.GetAccessibleCell(99, 2);
        var frozen = grid.GetAccessibleCell(99, 0);
        if (!visible.Visible || visible.Identity != last.Identity || visible.Bounds.Width <= 0 || visible.Bounds.Height <= 0 ||
            !frozen.Visible || frozen.Bounds.X != first.Bounds.X || visible.Bounds.X < frozen.Bounds.X + frozen.Bounds.Width ||
            !grid.GetAccessibleCell(0, 0).Selected || grid.ScrollMetrics.Left <= 0 || grid.ScrollMetrics.Top <= 0)
        {
            throw new InvalidOperationException("Revealing a virtual cell displaced the frozen column or changed selection.");
        }
        var row = grid.GetRealizedItem(last.Identity) ?? throw new InvalidOperationException("Virtual row not realized.");
        var input = row.BeginCellEdit(2);
        app.Poll();
        if (!input.HasFocus || !grid.GetAccessibleCell(99, 2).Editing)
        {
            throw new InvalidOperationException("Active grid editor is missing from accessibility state.");
        }
        input.FinishCellEdit(false);
        app.Poll();
        if (grid.GetAccessibleCell(99, 2).Editing) { throw new InvalidOperationException("Stale grid editor state."); }
        try { grid.GetAccessibleCell(100, 0); }
        catch (SunfleckException error) when (error.Result == Result.InvalidArgument) { return; }
        throw new InvalidOperationException("Out-of-range accessible row was accepted.");
    }
}
