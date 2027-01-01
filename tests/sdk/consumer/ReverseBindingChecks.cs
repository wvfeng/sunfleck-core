using Sunfleck;

internal static class ReverseBindingChecks
{
    private static void Edit(App app, HostedSurface host, Node input, string text)
    {
        input.Focus();
        app.Poll();
        var state = host.ReadText() ?? throw new InvalidOperationException("Editor is inactive.");
        if (host.UpdateText(state.Session, state.Revision, text, (uint)text.Length, (uint)text.Length) != Result.Ok)
        {
            throw new InvalidOperationException("Editor rejected the draft.");
        }
    }

    private static void SourceOnly()
    {
        using var app = new App(Renderer.Software, headless: true);
        var count = 7;
        using var model = app.CreatePropertyModel().Add("Count", () => count, value => count = value);
        app.LoadFleck("""
            <Window xmlns="urn:sunfleck:v1"><StackPanel>
              <TextBox Id="input" Text="12"/>
              <Button Id="other" Content="Other"/>
            </StackPanel></Window>
            """, model);
        var input = app.FindFleckNode("input");
        model.Bind(input, PropertyTarget.Text, "Count", PropertyBindingMode.OneWayToSource, UpdateSourceTrigger.LostFocus);
        if (count != 7 || input.Text != "12")
        {
            throw new InvalidOperationException("OneWayToSource transferred a value during attachment.");
        }
        app.OpenWindow();
        var host = new HostedSurface(app);
        host.Focus(true);
        app.Poll();
        Edit(app, host, input, "23");
        count = 8;
        model.NotifyPropertyChanged("Count");
        if (input.Text != "23" || count != 8)
        {
            throw new InvalidOperationException("Source notification lost the pending input.");
        }
        app.FindFleckNode("other").Focus();
        app.Poll();
        if (count != 23)
        {
            throw new InvalidOperationException("OneWayToSource did not commit on blur.");
        }

        var group = new BindingGroup();
        input.BindingGroup = group;
        Edit(app, host, input, "45");
        var blockedWrite = false;
        var blockedRelease = false;
        group.ValidationRules.Add(_ =>
        {
            try { input.UpdateSource(PropertyTarget.Text); }
            catch (SunfleckException error) when (error.Result == Result.InvalidState) { blockedWrite = true; }
            try { model.Dispose(); }
            catch (SunfleckException error) when (error.Result == Result.InvalidState) { blockedRelease = true; }
            return "Rejected.";
        });
        if (group.ValidateWithoutUpdate() || !blockedWrite || !blockedRelease ||
            !group.IsDirty || input.Text != "45" || count != 23)
        {
            throw new InvalidOperationException("Validation allowed a nested write or destroyed the source.");
        }
        group.ValidationRules.Clear();
        if (!group.CommitEdit() || count != 45 || group.IsDirty)
        {
            throw new InvalidOperationException("A rejected validation left an unusable binding.");
        }
    }

    private static void Multi()
    {
        using var app = new App(Renderer.Software, headless: true);
        var first = 7;
        var second = 8;
        var writes = 0;
        using var model = app.CreatePropertyModel()
            .Add("First", () => first, value =>
            {
                ++writes;
                first = value;
                second = 88; // Restoring the old value also changes the sibling.
                if (value == 22) { throw new InvalidOperationException("reject after mutation"); }
            })
            .Add("Second", () => second, value =>
            {
                ++writes;
                second = value;
                if (value == 99) { throw new InvalidOperationException("reject after mutation"); }
            })
            .AddMultiConverter<string>("Pair", values => $"{values[0]},{values[1]}", text =>
            {
                if (text == "short") { return [11]; }
                if (text == "wrong") { return [11, "12"]; }
                if (text == "null") { return [11, null]; }
                var parts = text.Split(',');
                if (parts.Length != 2) { throw new FormatException(); }
                return [int.Parse(parts[0]), int.Parse(parts[1])];
            })
            .AddMultiBinding("Combined", "Pair", "First", "Second");
        app.LoadFleck("""
            <Window xmlns="urn:sunfleck:v1"><StackPanel>
              <TextBox Id="input"><TextBox.Text>
                <MultiBinding Converter="Pair" Mode="TwoWay" UpdateSourceTrigger="Explicit">
                  <Binding Path="First"/><Binding Path="Second"/>
                </MultiBinding>
              </TextBox.Text></TextBox>
              <TextBlock Id="output" Text="{Binding Combined}"/>
            </StackPanel></Window>
            """, model);
        var input = app.FindFleckNode("input");
        var output = app.FindFleckNode("output");
        app.OpenWindow();
        var host = new HostedSurface(app);
        host.Focus(true);
        app.Poll();
        foreach (var draft in new[] { "11,12x", "short", "wrong", "null" })
        {
            Edit(app, host, input, draft);
            try
            {
                input.UpdateSource(PropertyTarget.Text);
                throw new InvalidOperationException("Invalid reverse conversion succeeded.");
            }
            catch (SunfleckException error) when (error.Result == Result.InvalidArgument) { }
            model.NotifyPropertyChanged("First");
            if (writes != 0 || first != 7 || second != 8 || input.Text != draft || output.Text != "7,8")
            {
                throw new InvalidOperationException("Failed conversion changed the model or discarded the draft.");
            }
        }
        foreach (var draft in new[] { "11,99", "22,12" })
        {
            Edit(app, host, input, draft);
            try
            {
                input.UpdateSource(PropertyTarget.Text);
                throw new InvalidOperationException("Failed setter was ignored.");
            }
            catch (InvalidOperationException error) when (error.Message == "reject after mutation") { }
            if (first != 7 || second != 8 || input.Text != draft || output.Text != "7,8")
            {
                throw new InvalidOperationException("MultiBinding rollback did not restore all values.");
            }
        }
        Edit(app, host, input, "11,12");
        input.UpdateSource(PropertyTarget.Text);
        if (first != 11 || second != 12 || output.Text != "11,12")
        {
            throw new InvalidOperationException("Corrected draft did not commit.");
        }
        var group = new BindingGroup();
        input.BindingGroup = group;
        foreach (var draft in new[] { "21,99", "22,13" })
        {
            Edit(app, host, input, draft);
            if (group.CommitEdit() || !group.IsDirty || !group.HasValidationError ||
                (first, second) != (11, 12) || input.Text != draft || output.Text != "11,12")
            {
                throw new InvalidOperationException("BindingGroup left a partially updated pair.");
            }
        }
        Edit(app, host, input, "21,12");
        if (!group.CommitEdit() || (first, second) != (21, 12) || output.Text != "21,12")
        {
            throw new InvalidOperationException("The second proposal was skipped after the first changed it.");
        }
        var before = writes;
        group.BeginEdit();
        Edit(app, host, input, "021,012");
        if (!group.UpdateSources()) { throw new InvalidOperationException("Same-value update failed."); }
        group.CancelEdit();
        if (writes != before || input.Text != "21,12")
        {
            throw new InvalidOperationException("Cancelling an unchanged pair called business setters.");
        }
    }

    public static void Run()
    {
        SourceOnly();
        Multi();
    }
}
