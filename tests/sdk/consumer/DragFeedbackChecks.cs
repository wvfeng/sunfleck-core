using Sunfleck;

internal static class DragFeedbackChecks
{
    public static void Run()
    {
        using var app = new App(Renderer.Software, headless: true);
        var target = app.CreateNode(NodeKind.Button);
        var events = new List<DragEvent>();
        var delivered = new List<DropData>();
        const DropKind kinds = DropKind.Text | DropKind.Files | DropKind.Object;
        target.SetDragFeedbackHandler(kinds, (node, drag) =>
        {
            if (node.DebugId != target.DebugId || (drag.Data != null) != (drag.Action == DragAction.Drop))
            {
                throw new Exception("Incorrect target or data lifetime.");
            }
            events.Add(drag);
            return drag.X < 30 ? DropEffect.None : DropEffect.Copy;
        });
        target.SetDropHandler(kinds, (_, item) =>
        {
            delivered.Add(item);
            return item.Text != "reject";
        });
        app.SetRoot(target);
        app.OpenWindow();
        var host = new HostedSurface(app);
        host.Resize(300, 180);
        host.Focus(true);
        app.Poll();
        GC.Collect();
        if (host.Drag(DragAction.Enter, 40, 40, DropKind.Text) != DropEffect.Copy ||
            host.Drag(DragAction.Move, 24, 40, DropKind.Text) != DropEffect.None ||
            host.Drag(DragAction.Move, 38, 41, DropKind.Text) != DropEffect.Copy ||
            host.Drag(DragAction.Drop, 38, 41, data: new DropData(DropKind.Text, "中文 β")) != DropEffect.Copy ||
            delivered.Count != 1 || delivered[0].Text != "中文 β" || events.Count != 4 ||
            events[^1].X != 38 || events[^1].Y != 41 || events[^1].Data?.Text != "中文 β")
        {
            throw new Exception("Hosted text drop or coordinate feedback failed.");
        }
        host.Drag(DragAction.Enter, 32, 40, DropKind.Files);
        host.Drag(DragAction.Leave, 0, 0);
        if (events[^1].Action != DragAction.Leave || delivered.Count != 1)
        {
            throw new Exception("Cancelled drag delivered data or missed leave.");
        }
        string[] paths = ["first.txt", "第二份.txt"];
        host.Drag(DragAction.Enter, 35, 40, DropKind.Files);
        var files = new DropData(DropKind.Files, Files: paths);
        if (host.Drag(DragAction.Drop, 35, 40, data: files) != DropEffect.Copy ||
            !events[^1].Data!.Files!.SequenceEqual(paths) || !delivered[^1].Files!.SequenceEqual(paths))
        {
            throw new Exception("Multiple UTF-8 paths were not preserved.");
        }
        host.Drag(DragAction.Enter, 38, 40, DropKind.Text);
        if (host.Drag(DragAction.Drop, 38, 40, data: new DropData(DropKind.Text, "reject")) != DropEffect.None)
        {
            throw new Exception("The existing drop handler must still be able to reject.");
        }
        target.SetDropHandler(kinds, null);
        target.SetDragFeedbackHandler(kinds, (_, drag) => DropEffect.Move);
        if (host.Drag(DragAction.Enter, 40, 40, DropKind.Object) != DropEffect.None ||
            host.Drag(DragAction.Move, 40, 40, DropKind.Object, DropEffect.Move) != DropEffect.Move ||
            host.Drag(DragAction.Drop, 40, 40, DropKind.Object, DropEffect.Move, new DropData(DropKind.Object, ObjectId: 1)) != DropEffect.Move)
        {
            throw new Exception("An effect outside the source mask was accepted or a valid effect was lost.");
        }
        target.SetDragFeedbackHandler(kinds, (_, _) => throw new InvalidOperationException("feedback test"));
        try
        {
            host.Drag(DragAction.Enter, 38, 40, DropKind.Text);
            throw new Exception("Feedback exception did not return to the host.");
        }
        catch (InvalidOperationException error) when (error.Message == "feedback test")
        {
            // The callback returned None to native code and rethrew on the managed side.
        }
        try
        {
            target.SetDragFeedbackHandler(kinds, null);
            throw new Exception("An exception from Leave was not propagated on unsubscribe.");
        }
        catch (InvalidOperationException error) when (error.Message == "feedback test")
        {
            // Unsubscribing ended the old hover before returning to the caller.
        }
        host.Drag(DragAction.Leave, 0, 0);
        if (host.Drag(DragAction.Enter, 40, 40, DropKind.Text) != DropEffect.None)
        {
            throw new Exception("Unsubscribed handler still accepted input.");
        }
        host.Drag(DragAction.Leave, 0, 0);
    }
}
