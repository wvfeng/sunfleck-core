using Sunfleck;

internal static class GridCommitChecks
{
    private sealed class Row
    {
        private decimal value = 7m;
        public int Writes { get; private set; }
        public decimal Value
        {
            get => value;
            set
            {
                ++Writes;
                this.value = value;
            }
        }
    }

    public static void Run()
    {
        using var app = new App(Renderer.Software, headless: true);
        var row = new Row();
        using var model = app.LoadFleck("""
            <Window xmlns="urn:sunfleck:v1" Width="400" Height="260">
              <StackPanel>
                <Button Id="save" Content="Save"/>
                <DataGrid Id="grid" ItemsSource="{Binding Rows}" Height="160">
                  <DataGrid.Columns>
                    <DataGridTemplateColumn Header="Value" Binding="{Binding Value}">
                      <DataGridTemplateColumn.CellTemplate>
                        <DataTemplate><TextBlock Text="{Binding Value}"/></DataTemplate>
                      </DataGridTemplateColumn.CellTemplate>
                      <DataGridTemplateColumn.CellEditingTemplate>
                        <DataTemplate><TextBox Text="{Binding Value, Mode=TwoWay, UpdateSourceTrigger=Explicit}"/></DataTemplate>
                      </DataGridTemplateColumn.CellEditingTemplate>
                    </DataGridTemplateColumn>
                  </DataGrid.Columns>
                </DataGrid>
              </StackPanel>
            </Window>
            """, new { Rows = new[] { row } });
        var button = app.FindFleckNode("save");
        var grid = app.FindFleckNode("grid");
        var saved = new List<decimal>();
        using var command = app.CreateCommand(_ => saved.Add(row.Value));
        button.BindCommand(command);
        app.OpenWindow();
        var host = new HostedSurface(app);
        host.Focus(true);
        app.Poll();
        void Edit(string text)
        {
            var state = host.ReadText() ?? throw new InvalidOperationException("Grid editor is inactive.");
            if (host.UpdateText(state.Session, state.Revision, text, (uint)text.Length, (uint)text.Length) != Result.Ok)
            {
                throw new InvalidOperationException("Grid input failed.");
            }
        }

        var input = grid.GetChild(TreeKind.Visual, 0).BeginCellEdit(0);
        Edit("1e-29");
        app.ActivateButton();
        if (saved.Count != 0 || row.Writes != 0 || input.Text != "1e-29")
        {
            throw new InvalidOperationException("An invalid grid draft was lost or reached the command.");
        }
        const decimal expected = 12345678901234567890.125m;
        Edit(expected.ToString());
        button.Focus();
        app.Poll();
        if (row.Writes != 0 || row.Value != 7m)
        {
            throw new InvalidOperationException("An explicit grid draft was committed on blur.");
        }
        app.ActivateButton();
        app.Poll();
        if (saved.Count != 1 || saved[0] != expected || row.Writes != 1)
        {
            throw new InvalidOperationException("Save did not observe exactly one grid write.");
        }
        input = grid.GetChild(TreeKind.Visual, 0).BeginCellEdit(0);
        Edit("2");
        input.FinishCellEdit(false);
        app.ActivateButton();
        if (saved.Count != 2 || saved[1] != expected || row.Writes != 1)
        {
            throw new InvalidOperationException("A cancelled editor wrote to the source.");
        }
    }
}
