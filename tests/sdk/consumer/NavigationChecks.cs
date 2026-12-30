using Sunfleck;

internal static class NavigationChecks
{
    public static void Run()
    {
        using var app = new App(Renderer.Software, headless: true);
        using var rows = app.CreatePropertyModel();
        rows.EnableTextCollection();
        rows.SpliceItems(0, 0, Enumerable.Repeat("row", 1000).ToArray());
        var target = rows.GetItem(930).Identity;
        var list = app.CreateNode(NodeKind.ListView);
        list.SetItemsSource(rows);
        app.SetRoot(list);
        var events = new List<ScrollChangedEvent>();
        list.OnScrollChanged(events.Add);
        app.OpenWindow();
        var host = new HostedSurface(app);
        host.Resize(480, 280, 120);
        host.Focus(true);
        app.Poll();
        if (list.GetRealizedItem(target) is not null || list.ScrollMetrics.MaxTop <= 0)
        {
            throw new InvalidOperationException("The initial list was not virtualized.");
        }
        list.RevealItem(target, mode: RevealMode.Focus);
        if (list.RevealStatus != RevealStatus.Pending)
        {
            throw new InvalidOperationException("The reveal should run after layout.");
        }
        rows.MoveItems(930, 1, 750);
        app.Poll();
        var row = list.GetRealizedItem(target);
        if (list.RevealStatus != RevealStatus.Completed || row?.ItemIdentity != target || !row.HasFocus)
        {
            throw new InvalidOperationException("A moved row did not receive focus by identity.");
        }
        if (events.Count == 0 || events[^1].Metrics != list.ScrollMetrics ||
            !events[^1].Changes.HasFlag(ScrollChange.Programmatic | ScrollChange.OffsetChanged))
        {
            throw new InvalidOperationException("The managed scroll snapshot differs from the arranged list.");
        }
        var lost = 0;
        row.SetPointerHandler(PointerAction.CaptureLost, EventPhase.Direct, (_, source, _, _) =>
        {
            if (source.ItemIdentity != target)
            {
                throw new Exception("Capture changed identity during virtualization.");
            }
            ++lost;
            return false;
        });
        row.CapturePointer();
        list.RevealItem(target, mode: RevealMode.Focus);
        rows.SpliceItems(750, 1);
        app.Poll();
        if (list.RevealStatus != RevealStatus.Unavailable || list.GetRealizedItem(target) is not null)
        {
            throw new InvalidOperationException("A removed identity resolved to a different row.");
        }
        if (lost != 1)
        {
            throw new Exception("Removing a captured item did not send exactly one lost event.");
        }
        list.OnScrollChanged(null);
        var eventCount = events.Count;
        list.ScrollTo(0, 20);
        app.Poll();
        if (events.Count != eventCount || list.ScrollMetrics.Top != 20)
        {
            throw new InvalidOperationException("Scroll event removal or logical pixel conversion failed.");
        }
    }
}
