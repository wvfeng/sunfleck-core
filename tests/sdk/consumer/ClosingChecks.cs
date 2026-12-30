using Sunfleck;

internal static class ClosingChecks
{
    public static void Run()
    {
        using var app = new App(Renderer.Software, headless: true);
        var primary = app.CurrentWindow;
        var secondary = app.CreateWindow();
        app.LoadFleck("<Window xmlns='urn:sunfleck:v1'><TextBox Id='draft' Text='Uncommitted'/></Window>");
        secondary.WithContext(current =>
        {
            current.LoadFleck("<Window xmlns='urn:sunfleck:v1'><TextBlock Text='Second'/></Window>");
        });
        app.OpenWindow();
        secondary.Open();
        app.Poll();
        primary.SetClosingHandler((_, _) => throw new ApplicationException("Closing failed"));
        try
        {
            app.RequestClose();
            throw new Exception("Closing exception was swallowed");
        }
        catch (ApplicationException error) when (error.Message == "Closing failed")
        {
            // The exception is delivered after returning from native code.
        }
        int confirmations = 0;
        ulong pending = 0;
        primary.SetClosingHandler((_, _) => WindowCloseDecision.Cancel);
        secondary.SetClosingHandler((reason, id) =>
        {
            if (app.CurrentWindow != secondary || reason != WindowCloseReason.Programmatic || id == 0)
            {
                throw new Exception("Closing callback used the wrong session");
            }
            ++confirmations;
            pending = id;
            secondary.RequestClose();
            return WindowCloseDecision.Defer;
        });
        GC.Collect();
        app.RequestClose();
        secondary.RequestClose();
        secondary.RequestClose();
        if (confirmations != 1 || app.CurrentWindow != primary || app.Poll() == Result.Exited ||
            app.FindFleckNode("draft").Text != "Uncommitted")
        {
            throw new Exception("Cancelling or deferring affected another window");
        }
        var previous = pending;
        secondary.CompleteClose(pending, WindowCloseDecision.Cancel);
        secondary.RequestClose();
        if (confirmations != 2 || pending == previous)
        {
            throw new Exception("A fresh confirmation was not requested");
        }
        try
        {
            secondary.CompleteClose(previous, WindowCloseDecision.Allow);
            throw new Exception("Stale close request was accepted");
        }
        catch (SunfleckException error) when (error.Result == Result.InvalidState)
        {
            // Only the newest deferred request may complete.
        }
        Task.Run(() => app.Post(() => secondary.CompleteClose(pending, WindowCloseDecision.Allow)))
            .GetAwaiter().GetResult();
        if (app.Poll() == Result.Exited || confirmations != 2)
        {
            throw new Exception("Completing a deferred close affected the primary window");
        }
        primary.SetClosingHandler(null);
        app.RequestClose();
        if (app.Poll() != Result.Exited)
        {
            throw new Exception("The last window did not close");
        }
    }
}
