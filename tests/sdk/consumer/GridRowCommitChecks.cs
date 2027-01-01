using Sunfleck;

internal static class GridRowCommitChecks
{
    private sealed class Row
    {
        private int first = 7;
        private int second = 8;
        public int Writes { get; private set; }
        public int First
        {
            get => first;
            set
            {
                ++Writes;
                first = value;
                second = 99;
                if (value == 22) { throw new FormatException("Rejected after write."); }
            }
        }
        public int Second
        {
            get => second;
            set
            {
                ++Writes;
                second = value;
                if (value == 13) { throw new FormatException("Rejected after write."); }
            }
        }
    }

    public static void Run()
    {
        using var app = new App(Renderer.Software, headless: true);
        var values = new Row();
        using var model = app.LoadFleck("""
            <Window xmlns="urn:sunfleck:v1" Width="480" Height="260">
              <StackPanel>
                <Button Id="save" Content="Save"/>
                <DataGrid Id="grid" ItemsSource="{Binding Rows}" Height="160">
                  <DataGrid.Columns>
                    <DataGridTextColumn Header="First" Binding="{Binding First, Mode=TwoWay, UpdateSourceTrigger=Explicit}"/>
                    <DataGridTextColumn Header="Second" Binding="{Binding Second, Mode=TwoWay, UpdateSourceTrigger=Explicit}"/>
                  </DataGrid.Columns>
                </DataGrid>
              </StackPanel>
            </Window>
            """, new { Rows = new[] { values } });
        var saved = new List<(int, int)>();
        var grid = app.FindFleckNode("grid");
        using var command = app.CreateCommand(_ => saved.Add((values.First, values.Second)));
        app.FindFleckNode("save").BindCommand(command);
        app.OpenWindow();
        var host = new HostedSurface(app);
        host.Focus(true);
        app.Poll();
        var row = grid.GetChild(TreeKind.Visual, 0);
        var cells = row.GetChild(TreeKind.Visual, 0);
        var first = cells.GetChild(TreeKind.Visual, 0);
        var second = cells.GetChild(TreeKind.Visual, 1);
        void Edit(Node input, string draft)
        {
            input.Focus();
            app.Poll();
            var state = host.ReadText() ?? throw new InvalidOperationException("Missing row input.");
            if (host.UpdateText(state.Session, state.Revision, draft, (uint)draft.Length, (uint)draft.Length) != Result.Ok)
            {
                throw new InvalidOperationException("Rejected grid draft.");
            }
        }

        Edit(first, "11");
        Edit(second, "12x");
        app.ActivateButton();
        if (values.Writes != 0 || (values.First, values.Second) != (7, 8) || saved.Count != 0 ||
            first.Text != "11" || second.Text != "12x" || !second.HasFocus)
        {
            throw new InvalidOperationException("An invalid row wrote to the model, saved or lost a draft.");
        }
        Edit(second, "12");
        app.ActivateButton();
        row.FinishRowEdit(true);
        if (values.Writes != 2 || saved.Count != 1 || saved[0] != (11, 12))
        {
            throw new InvalidOperationException("Expected one command after committing both fields.");
        }
        Edit(first, "16");
        Edit(second, "17");
        row.FinishRowEdit(false);
        if (values.Writes != 2 || first.Text != "11" || second.Text != "12")
        {
            throw new InvalidOperationException("Cancelling the row did not restore both fields.");
        }

        // A single pending setter can mutate its field before failing. A
        // second pending setter can also observe changes from the first one.
        foreach (var changeFirst in new[] { false, true })
        {
            if (changeFirst) { Edit(first, "21"); }
            Edit(second, "13");
            try
            {
                row.FinishRowEdit(true);
                throw new InvalidOperationException("The failing row was accepted.");
            }
            catch (FormatException error) when (error.Message == "Rejected after write.") { }
            if ((values.First, values.Second) != (11, 12) || saved.Count != 1 || second.Text != "13" ||
                (changeFirst && first.Text != "21"))
            {
                throw new InvalidOperationException("Row rollback lost original CLR values or editor drafts.");
            }
            row.FinishRowEdit(false);
        }
        Edit(first, "22");
        Edit(second, "14");
        try
        {
            row.FinishRowEdit(true);
            throw new InvalidOperationException("A failed first setter was accepted.");
        }
        catch (FormatException error) when (error.Message == "Rejected after write.") { }
        if ((values.First, values.Second) != (11, 12) || saved.Count != 1 || first.Text != "22" || second.Text != "14")
        {
            throw new InvalidOperationException("Row rollback missed the sibling changed by a failing setter.");
        }
        row.FinishRowEdit(false);
    }
}
