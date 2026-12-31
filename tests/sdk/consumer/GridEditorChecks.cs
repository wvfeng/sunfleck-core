using Sunfleck;

internal static class GridEditorChecks
{
    private sealed class Order
    {
        private int quantity = 7;
        public int Choice { get; set; }
        public int Quantity
        {
            get => quantity;
            set
            {
                quantity = value;
                if (value == 13) { throw new FormatException("Rejected quantity."); }
            }
        }
    }

    public static void Run()
    {
        using var app = new App(Renderer.Software, headless: true);
        var order = new Order();
        using var model = app.LoadFleck("""
            <Window xmlns="urn:sunfleck:v1">
              <StackPanel>
                <Button Id="save" Content="Save"/>
                <DataGrid Id="grid" ItemsSource="{Binding Rows}" Height="160">
                  <DataGrid.Columns>
                    <DataGridTemplateColumn Header="Order" Binding="{Binding Quantity}" Width="300">
                      <DataGridTemplateColumn.CellTemplate>
                        <DataTemplate><TextBlock Text="{Binding Quantity}"/></DataTemplate>
                      </DataGridTemplateColumn.CellTemplate>
                      <DataGridTemplateColumn.CellEditingTemplate>
                        <DataTemplate><StackPanel Orientation="Horizontal">
                          <ComboBox Width="110" SelectedIndex="{Binding Choice, Mode=TwoWay}">
                            <ListItem Text="First"/><ListItem Text="Second"/>
                          </ComboBox>
                          <TextBox Width="110" Text="{Binding Quantity, Mode=TwoWay, UpdateSourceTrigger=Explicit}"/>
                        </StackPanel></DataTemplate>
                      </DataGridTemplateColumn.CellEditingTemplate>
                    </DataGridTemplateColumn>
                  </DataGrid.Columns>
                </DataGrid>
              </StackPanel>
            </Window>
            """, new { Rows = new[] { order } });
        var button = app.FindFleckNode("save");
        var grid = app.FindFleckNode("grid");
        var saved = new List<(int Choice, int Quantity)>();
        button.SetAction(_ => saved.Add((order.Choice, order.Quantity)));
        app.OpenWindow();
        var host = new HostedSurface(app);
        host.Focus(true);
        app.Poll();
        var row = grid.GetChild(TreeKind.Visual, 0);

        void Edit(string value)
        {
            var state = host.ReadText() ?? throw new InvalidOperationException("Missing quantity editor.");
            var end = (uint)value.Length;
            if (host.UpdateText(state.Session, state.Revision, value, end, end) != Result.Ok)
            {
                throw new InvalidOperationException("Cannot update the quantity draft.");
            }
        }

        var choice = row.BeginCellEdit(0);
        var amount = row.GetCellEditInput(1);
        app.Poll();
        if (choice.DebugId != row.GetCellEditInput(0).DebugId || !choice.HasFocus ||
            !host.KeyDown(InputKey.Down) || !host.KeyDown(InputKey.Tab))
        {
            throw new InvalidOperationException("The first writable input did not receive keyboard selection.");
        }
        app.Poll();
        if (!amount.HasFocus || choice.Value != 1 || order.Choice != 0)
        {
            throw new InvalidOperationException("Tab committed the ComboBox before leaving the cell.");
        }
        Edit("12x");
        button.Focus();
        app.Poll();
        if (order.Choice != 0 || order.Quantity != 7 || !button.HasFocus)
        {
            throw new InvalidOperationException("Explicit editing did not defer the entire cell.");
        }
        app.ActivateButton();
        if (saved.Count != 0 || !amount.HasFocus || amount.Text != "12x" || choice.Value != 1 ||
            amount.GetValidation(PropertyTarget.Text).Status != Result.InvalidArgument ||
            order.Choice != 0 || order.Quantity != 7)
        {
            throw new InvalidOperationException("A failed conversion changed the source or lost a field draft.");
        }
        Edit("13");
        try
        {
            choice.FinishCellEdit(true);
            throw new InvalidOperationException("A rejected setter completed the cell edit.");
        }
        catch (FormatException error) when (error.Message == "Rejected quantity.") { }
        if (order.Choice != 0 || order.Quantity != 7 || amount.Text != "13" || choice.Value != 1)
        {
            throw new InvalidOperationException("A setter failure did not restore the original managed values.");
        }
        Edit("12");
        app.ActivateButton();
        app.Poll();
        if (saved.Count != 1 || saved[0] != (1, 12))
        {
            throw new InvalidOperationException("Save did not observe both corrected fields exactly once.");
        }
        choice = row.BeginCellEdit(0);
        amount = row.GetCellEditInput(1);
        app.Poll();
        host.Key(HostedKey.Up);
        host.Key(HostedKey.Tab);
        Edit("48");
        amount.FinishCellEdit(false);
        if (order.Choice != 1 || order.Quantity != 12 || amount.Text != "12" || choice.Value != 1)
        {
            throw new InvalidOperationException("Cancelling from the second editor did not reset both inputs.");
        }
        app.Poll();
    }
}
