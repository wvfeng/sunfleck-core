using Sunfleck;

internal static class KeyboardChecks
{
    public static void Run()
    {
        using var app = new App(Renderer.Software, headless: true);
        app.LoadFleck("""
            <Window xmlns="urn:sunfleck:v1" Width="420" Height="240">
              <StackPanel Id="root">
                <TextBox Id="field" Text="Draft"/>
                <Button Id="next" Content="Next"/>
              </StackPanel>
            </Window>
            """);
        var root = app.FindFleckNode("root");
        var field = app.FindFleckNode("field");
        var next = app.FindFleckNode("next");
        var log = new List<string>();
        root.SetKeyHandler(EventPhase.Preview, (_, source, key) =>
        {
            if (source.DebugId != field.DebugId || key.Phase != EventPhase.Preview)
            {
                throw new Exception("Wrong key source or phase.");
            }
            log.Add("preview");
            return key.Is(InputKey.Tab);
        });
        field.SetKeyHandler(EventPhase.Direct, (_, _, key) =>
        {
            log.Add("direct");
            return key.Is(FunctionKey.F8);
        });
        root.SetKeyHandler(EventPhase.Bubble, (_, _, key) =>
        {
            log.Add("bubble");
            return key.Is('X') && key.Modifiers == KeyModifiers.Shift && key.IsRepeat;
        });
        field.SetFocusHandler(FocusAction.Lost, EventPhase.Direct, (_, _, other) =>
        {
            if (other?.DebugId == next.DebugId) { log.Add("lost"); }
            return false;
        });
        next.SetFocusHandler(FocusAction.Gained, EventPhase.Direct, (_, _, other) =>
        {
            if (other?.DebugId == field.DebugId) { log.Add("gained"); }
            return false;
        });
        app.OpenWindow();
        var host = new HostedSurface(app);
        host.Focus(true);
        app.Poll();
        field.Focus();
        GC.Collect();
        if (!host.KeyDown('x', KeyModifiers.Shift, true) || !host.KeyDown(FunctionKey.F8) ||
            !host.KeyDown(InputKey.Tab) || !field.HasFocus || next.HasFocus ||
            string.Join(",", log) != "preview,direct,bubble,preview,direct,preview")
        {
            throw new Exception("Key handling did not follow the logical route.");
        }
        log.Clear();
        root.SetKeyHandler(EventPhase.Preview, null);
        host.Key(HostedKey.Tab);
        app.Poll();
        if (!next.HasFocus || field.HasFocus || string.Join(",", log) != "direct,bubble,lost,gained")
        {
            throw new Exception("Focus did not move once after detaching the preview handler.");
        }
    }
}
