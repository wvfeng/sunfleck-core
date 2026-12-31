using System.Runtime.CompilerServices;
using Sunfleck;

internal static class DrawingChecks
{
    private const uint Dpi = 192;
    private const uint Background = 0xff112233;

    private sealed class Painter
    {
        internal Color Ink = new(0xffd54321);
        internal int Calls;
        internal DrawingContext? Last;

        internal void Paint(DrawingContext draw)
        {
            if (draw.Size != new Size(144, 64) || draw.Dpi != Dpi)
            {
                throw new InvalidOperationException("Expected local drawing size in DIPs and the host DPI.");
            }
            if (++Calls == 1)
            {
                Exception? failure = null;
                var worker = new Thread(() =>
                {
                    try
                    {
                        draw.PopClip();
                    }
                    catch (Exception error)
                    {
                        failure = error;
                    }
                });
                worker.Start();
                worker.Join();
                if (failure is not SunfleckException { Result: Result.WrongThread })
                {
                    throw new InvalidOperationException("Drawing on a worker thread was not rejected.", failure);
                }
            }
            Last = draw;
            draw.PushClip(new(4, 4, 16, 16));
            draw.FillRectangle(new(0, 0, 32, 24), Ink, 1);
            draw.PopClip();
            draw.DrawImage(new(34, 4, 14, 16), [10, 44, 219, 255], 1, 1);
            draw.DrawRectangle(new(54, 4, 24, 16), Ink, 2, 3);
            draw.FillEllipse(new(84, 4, 20, 16), Ink);
            draw.DrawEllipse(new(110, 4, 20, 16), Ink, 2);
            draw.DrawLine(new(4, 28), new(130, 28), Ink, 2);
            draw.DrawText(new(4, 32, 126, 24), "Sunfleck 绘图", Ink);
        }
    }

    // Keep the caller's stack from retaining a reference to the registered delegate.
    [MethodImpl(MethodImplOptions.NoInlining)]
    private static WeakReference Register(Node node, Painter painter)
    {
        Action<DrawingContext> callback = painter.Paint;
        node.SetRenderCallback(callback);
        return new WeakReference(callback);
    }

    private static void CheckReleased(WeakReference callback)
    {
        GC.Collect();
        if (callback.IsAlive)
        {
            throw new InvalidOperationException("The render delegate is still rooted after removal.");
        }
    }

    private static void CheckExpired(DrawingContext? context)
    {
        ArgumentNullException.ThrowIfNull(context);
        try
        {
            context.PopClip();
            throw new InvalidOperationException("A drawing context escaped its callback.");
        }
        catch (ObjectDisposedException) { }
    }

    private static void CheckPixel(PixelFrame frame, Node node, int localX, int localY, uint expected)
    {
        var point = node.ToWindow(new Point(localX, localY));
        var x = (int)Math.Round(point.X * Dpi / 96);
        var y = (int)Math.Round(point.Y * Dpi / 96);
        var offset = checked((y * (int)frame.Width + x) * 4);
        var p = frame.Rgba;
        var actual = ((uint)p[offset + 3] << 24) | ((uint)p[offset] << 16) | ((uint)p[offset + 1] << 8) | p[offset + 2];
        if (actual != expected)
        {
            throw new InvalidOperationException($"Expected {expected:x8} at ({localX}, {localY}), got {actual:x8}.");
        }
    }

    public static void Run()
    {
        WeakReference atShutdown;
        using (var app = new App(Renderer.Software, headless: true))
        {
            app.LoadFleck("""
                <Window xmlns="urn:sunfleck:v1">
                  <Canvas>
                    <Canvas Id="surface" Canvas.Left="12" Canvas.Top="8" Width="144" Height="64">
                      <Border Width="144" Height="64" Background="#112233"/>
                    </Canvas>
                  </Canvas>
                </Window>
                """);
            app.OpenWindow();
            new HostedSurface(app).Resize(480, 320, Dpi);
            var node = app.FindFleckNode("surface");
            var painter = new Painter();
            var first = Register(node, painter);
            GC.Collect();
            if (!first.IsAlive)
            {
                throw new InvalidOperationException("The node lost its installed render delegate.");
            }
            app.Poll();
            CheckExpired(painter.Last);
            var frame = app.ReadPixels();
            CheckPixel(frame, node, 10, 10, painter.Ink.Argb);
            CheckPixel(frame, node, 26, 10, Background);
            CheckPixel(frame, node, 40, 10, 0xff0a2cdb);
            CheckPixel(frame, node, 94, 12, painter.Ink.Argb);
            CheckPixel(frame, node, 60, 28, painter.Ink.Argb);
            CheckPixel(frame, node, 120, 12, Background);

            var calls = painter.Calls;
            painter.Ink = new Color(0xff00cc66);
            node.InvalidateVisual();
            app.Poll();
            if (painter.Calls <= calls)
            {
                throw new InvalidOperationException("Visual invalidation did not repaint the node.");
            }
            CheckPixel(app.ReadPixels(), node, 10, 10, painter.Ink.Argb);

            var failure = new FormatException("Drawing failed.");
            DrawingContext? failed = null;
            node.SetRenderCallback(draw =>
            {
                failed = draw;
                draw.FillRectangle(new(0, 0, 32, 24), new Color(0xffff0000));
                try
                {
                    app.Dispose();
                    throw new InvalidOperationException("App disposal was allowed while drawing.");
                }
                catch (SunfleckException error) when (error.Result == Result.InvalidState) { }
                throw failure;
            });
            CheckReleased(first);
            try
            {
                app.Poll();
                throw new InvalidOperationException("Poll lost the drawing exception.");
            }
            catch (FormatException error) when (ReferenceEquals(error, failure)) { }
            CheckExpired(failed);
            CheckPixel(app.ReadPixels(), node, 10, 10, Background);

            node.SetRenderCallback(draw => draw.PushClip(new(0, 0, 8, 8)));
            try
            {
                app.Poll();
                throw new InvalidOperationException("Poll accepted an unbalanced clip.");
            }
            catch (SunfleckException error) when (error.Result == Result.InvalidState) { }

            var recovered = Register(node, painter);
            app.Poll();
            CheckPixel(app.ReadPixels(), node, 10, 10, painter.Ink.Argb);
            node.ClearRenderCallback();
            CheckReleased(recovered);
            app.Poll();
            CheckPixel(app.ReadPixels(), node, 10, 10, Background);
            atShutdown = Register(node, painter);
        }
        CheckReleased(atShutdown);
    }
}
