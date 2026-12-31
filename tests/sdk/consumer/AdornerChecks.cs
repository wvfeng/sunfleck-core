using System.Runtime.CompilerServices;
using Sunfleck;

internal static class AdornerChecks
{
    private const uint Dpi = 192;
    private const uint Red = 0xffd54321;

    private sealed class Overlay
    {
        internal Color Ink = new(0xff03bc49);
        internal DrawingContext? Last;
        private readonly List<(PointerAction Action, Point Position)> events = [];
        internal Exception? RenderError;
        internal Exception? PointerError;

        internal void Render(DrawingContext draw)
        {
            if (draw.Size != new Size(80, 48) || draw.Dpi != Dpi)
            {
                throw new InvalidOperationException("Outset changed the adorner's local size or DPI.");
            }
            Last = draw;
            draw.FillRectangle(new(-12, -12, 48, 40), Ink);
            if (RenderError is not null) { throw RenderError; }
        }

        internal bool Pointer(PointerAction action, Point local)
        {
            events.Add((action, local));
            if (PointerError is not null) { throw PointerError; }
            return true;
        }

        internal bool Received(PointerAction action, double x, double y) =>
            events.Any(e => e.Action == action &&
                Math.Abs(e.Position.X - x) < 0.5 && Math.Abs(e.Position.Y - y) < 0.5);
    }

    [MethodImpl(MethodImplOptions.NoInlining)]
    private static Adorner Register(Node node, Overlay overlay, out (WeakReference Render, WeakReference Pointer) refs)
    {
        Action<DrawingContext> render = overlay.Render;
        Func<PointerAction, Point, bool> pointer = overlay.Pointer;
        refs = (new WeakReference(render), new WeakReference(pointer));
        return AdornerLayer.Add(node, render, pointer, outset: 6);
    }

    private static void CheckRemoved(Adorner token, (WeakReference Render, WeakReference Pointer) refs)
    {
        GC.Collect();
        if (token.IsAttached || refs.Render.IsAlive || refs.Pointer.IsAlive)
        {
            throw new InvalidOperationException("An expired adorner retained its registration or callbacks.");
        }
        try
        {
            token.Invalidate();
            throw new InvalidOperationException("An expired adorner accepted invalidation.");
        }
        catch (SunfleckException error) when (error.Result == Result.InvalidState) { }
        token.Dispose();
    }

    public static void Run()
    {
        using var app = new App(Renderer.Software, headless: true);
        var root = app.CreateNode(NodeKind.Canvas);
        var button = app.CreateNode(NodeKind.Button);
        button.Width = 80;
        button.Height = 48;
        button.SetCanvasPosition(20, 20);
        var presses = 0;
        button.SetPointerHandler(PointerAction.Down, EventPhase.Direct, (_, _, _, _) =>
        {
            ++presses;
            return false;
        });
        root.Append(button);
        app.SetRoot(root);
        app.OpenWindow();
        var host = new HostedSurface(app);
        host.Resize(480, 320, Dpi);
        host.Focus(true);
        app.Poll();

        (int X, int Y) Pixels(int x, int y)
        {
            var point = button.ToWindow(new Point(x, y));
            return ((int)Math.Round(point.X * Dpi / 96), (int)Math.Round(point.Y * Dpi / 96));
        }
        uint Pixel(int x, int y)
        {
            var frame = app.ReadPixels();
            var at = Pixels(x, y);
            var index = checked((at.Y * (int)frame.Width + at.X) * 4);
            var p = frame.Rgba;
            return ((uint)p[index + 3] << 24) | ((uint)p[index] << 16) | ((uint)p[index + 1] << 8) | p[index + 2];
        }
        void Send(PointerAction action, int x, int y)
        {
            var at = Pixels(x, y);
            host.Pointer(action, at.X, at.Y);
        }

        var outside = Pixel(-9, 10);
        using var lower = AdornerLayer.Add(button, draw => draw.FillRectangle(new(-12, -12, 108, 72), new Color(Red)));
        app.Poll();
        Send(PointerAction.Down, 10, 10);
        Send(PointerAction.Up, 10, 10);
        if (presses != 1 || Pixel(10, 10) != Red || Pixel(-9, 10) != outside)
        {
            throw new InvalidOperationException("The default adorner intercepted input or escaped its target.");
        }

        var overlay = new Overlay();
        using var upper = Register(button, overlay, out var callbacks);
        GC.Collect();
        if (!upper.IsAttached || !callbacks.Render.IsAlive || !callbacks.Pointer.IsAlive)
        {
            throw new InvalidOperationException("A live adorner lost a callback.");
        }
        app.Poll();
        if (Pixel(10, 10) != overlay.Ink.Argb || Pixel(52, 10) != Red ||
            Pixel(-3, 10) != overlay.Ink.Argb || Pixel(-9, 10) != outside)
        {
            throw new InvalidOperationException("Incorrect adorner stacking order or outset clipping.");
        }
        Send(PointerAction.Down, -3, 10);
        Send(PointerAction.Move, 110, 70);
        Send(PointerAction.Up, 110, 70);
        if (!overlay.Received(PointerAction.Down, -3, 10) ||
            !overlay.Received(PointerAction.Move, 110, 70) || !overlay.Received(PointerAction.Up, 110, 70))
        {
            throw new InvalidOperationException("Captured events did not use target-local DIP coordinates.");
        }

        overlay.PointerError = new FormatException("Pointer failed.");
        try
        {
            Send(PointerAction.Down, 10, 10);
            throw new InvalidOperationException("The pointer callback exception was lost.");
        }
        catch (FormatException error) when (ReferenceEquals(error, overlay.PointerError)) { }
        overlay.PointerError = null;
        Send(PointerAction.Down, 10, 10);
        Send(PointerAction.Up, 10, 10);
        if (presses != 1) { throw new InvalidOperationException("A handled press reached the underlying button."); }

        overlay.RenderError = new FormatException("Render failed.");
        upper.Invalidate();
        try
        {
            app.Poll();
            throw new InvalidOperationException("The render callback exception was lost.");
        }
        catch (FormatException error) when (ReferenceEquals(error, overlay.RenderError)) { }
        if (Pixel(10, 10) != Red) { throw new InvalidOperationException("The failed adorner did not roll back."); }
        try
        {
            overlay.Last!.PopClip();
            throw new InvalidOperationException("An adorner drawing context escaped its callback.");
        }
        catch (ObjectDisposedException) { }
        overlay.RenderError = null;
        overlay.Ink = new Color(0xff172cf0);
        upper.Invalidate();
        app.Poll();
        if (Pixel(10, 10) != overlay.Ink.Argb) { throw new InvalidOperationException("The adorner did not recover."); }

        upper.Dispose();
        CheckRemoved(upper, callbacks);
        app.Poll();
        Send(PointerAction.Down, 10, 10);
        Send(PointerAction.Up, 10, 10);
        if (presses != 2 || Pixel(10, 10) != Red)
        {
            throw new InvalidOperationException("A removed adorner still handled input or painted.");
        }

        Adorner? self = null;
        self = AdornerLayer.Add(button, overlay.Render, (action, _) =>
        {
            if (action == PointerAction.Down) { self!.Dispose(); }
            return true;
        });
        app.Poll();
        Send(PointerAction.Down, 10, 10);
        Send(PointerAction.Up, 10, 10);
        if (self.IsAttached || presses != 2)
        {
            throw new InvalidOperationException("Removing an adorner during Down leaked the press to its target.");
        }

        using var detached = Register(button, overlay, out var onDetach);
        button.Detach();
        CheckRemoved(detached, onDetach);
        root.Append(button);
        if (lower.IsAttached) { throw new InvalidOperationException("Reattaching the target restored an old adorner."); }
        using var shutdown = Register(button, overlay, out var onShutdown);
        app.Dispose();
        CheckRemoved(shutdown, onShutdown);
    }
}
