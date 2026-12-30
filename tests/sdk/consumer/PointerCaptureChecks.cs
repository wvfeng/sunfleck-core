using Sunfleck;

internal static class PointerCaptureChecks
{
    public static void Run()
    {
        using var app = new App(Renderer.Software, headless: true);
        var button = app.CreateNode(NodeKind.Button);
        var events = new List<PointerAction>();
        var clicks = 0;
        button.SetAction(_ => ++clicks);
        foreach (var action in new[] { PointerAction.Down, PointerAction.Move, PointerAction.Up,
                                      PointerAction.Cancel, PointerAction.CaptureLost })
        {
            button.SetPointerHandler(action, EventPhase.Direct, (sender, source, x, y) =>
            {
                if (sender.DebugId != button.DebugId || source.DebugId != sender.DebugId)
                {
                    throw new Exception("Capture was routed to another node.");
                }
                events.Add(action);
                if (action == PointerAction.Down)
                {
                    sender.CapturePointer();
                }
                if (action == PointerAction.Move && (x != -25 || y != 300))
                {
                    throw new Exception("An outside pointer position was clipped.");
                }
                if (action == PointerAction.CaptureLost && sender.HasPointerCapture)
                {
                    throw new Exception("The owner still held capture during the lost event.");
                }
                return false;
            });
        }
        app.SetRoot(button);
        app.OpenWindow();
        var host = new HostedSurface(app);
        host.Resize(280, 150);
        host.Focus(true);
        app.Poll();
        host.Pointer(PointerAction.Down, 40, 40);
        if (!button.HasPointerCapture)
        {
            throw new Exception("The pressed button did not capture.");
        }
        GC.Collect();
        host.Pointer(PointerAction.Move, -25, 300);
        host.Pointer(PointerAction.Up, 40, 40);
        if (button.HasPointerCapture || clicks != 0 ||
            !events.SequenceEqual(new[] { PointerAction.Down, PointerAction.Move, PointerAction.Up, PointerAction.CaptureLost }))
        {
            throw new Exception($"Unexpected capture sequence: {string.Join(", ", events)}.");
        }
        events.Clear();
        button.CapturePointer();
        button.CapturePointer();
        button.ReleasePointer();
        button.ReleasePointer();
        if (!events.SequenceEqual(new[] { PointerAction.CaptureLost }))
        {
            throw new Exception("Repeated capture or release sent duplicate notifications.");
        }
        events.Clear();
        button.CapturePointer();
        host.Focus(false);
        app.Poll();
        if (button.HasPointerCapture || !events.SequenceEqual(new[] { PointerAction.Cancel, PointerAction.CaptureLost }))
        {
            throw new Exception("Window deactivation did not cancel capture.");
        }
        events.Clear();
        host.Focus(true);
        button.CapturePointer();
        app.Dispose();
        if (!events.SequenceEqual(new[] { PointerAction.Cancel, PointerAction.CaptureLost }))
        {
            throw new Exception("Disposal did not notify the captured node.");
        }
    }
}
