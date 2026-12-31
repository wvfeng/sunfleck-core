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
    }

    public static void Run()
    {
        SourceOnly();
    }
}
