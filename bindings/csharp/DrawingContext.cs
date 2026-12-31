using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;

namespace Sunfleck;

/// <summary>
/// Draw on a node in local device-independent pixels, clipped to its bounds.
/// The context is valid only on the UI thread during the render callback.
/// </summary>
public sealed class DrawingContext
{
    private readonly int thread = Environment.CurrentManagedThreadId;
    private readonly Size size;
    private readonly uint dpi;
    private nint handle;

    internal DrawingContext(nint handle, Size size, uint dpi)
    {
        this.handle = handle;
        this.size = size;
        this.dpi = dpi;
    }

    private nint Handle
    {
        get
        {
            if (Environment.CurrentManagedThreadId != thread)
            {
                throw new SunfleckException(Result.WrongThread);
            }
            ObjectDisposedException.ThrowIf(handle == 0, this);
            return handle;
        }
    }

    internal static Result Invoke(App app, Action<DrawingContext> callback, nint draw, Size size, uint dpi)
    {
        DrawingContext? drawing = null;
        app.EnterBindingCallback();
        try
        {
            drawing = new DrawingContext(draw, size, dpi);
            callback(drawing);
            return Result.Ok;
        }
        catch (Exception error)
        {
            app.CaptureBindingError(error);
            return Result.InvalidState;
        }
        finally
        {
            drawing?.Invalidate();
            app.ExitBindingCallback();
        }
    }

    private void Invalidate() => handle = 0;
    public Size Size { get { _ = Handle; return size; } }
    public uint Dpi { get { _ = Handle; return dpi; } }

    public void FillRectangle(LayoutRect bounds, Color color, double radius = 0)
        => SunfleckException.Check(Native.DrawingFillRectangle(Handle, bounds, color, radius));

    public void DrawRectangle(LayoutRect bounds, Color color, double width = 1, double radius = 0)
        => SunfleckException.Check(Native.DrawingDrawRectangle(Handle, bounds, color, width, radius));

    public void DrawLine(Point start, Point end, Color color, double width = 1)
        => SunfleckException.Check(Native.DrawingDrawLine(Handle, start, end, color, width));

    public void FillEllipse(LayoutRect bounds, Color color)
        => SunfleckException.Check(Native.DrawingFillEllipse(Handle, bounds, color));

    public void DrawEllipse(LayoutRect bounds, Color color, double width = 1)
        => SunfleckException.Check(Native.DrawingDrawEllipse(Handle, bounds, color, width));

    /// <summary>Draw text centered in the specified bounds.</summary>
    public void DrawText(LayoutRect bounds, string text, Color color)
        => SunfleckException.Check(Native.DrawingDrawText(Handle, bounds, App.Utf8(text), color));

    /// <summary>Draw a tightly packed RGBA8 image. Width and height describe the source pixels.</summary>
    public unsafe void DrawImage(LayoutRect bounds, ReadOnlySpan<byte> rgba, uint width, uint height)
    {
        fixed (byte* pixels = rgba)
        {
            SunfleckException.Check(Native.DrawingDrawImage(Handle, bounds, pixels, width, height, (nuint)rgba.Length));
        }
    }

    /// <summary>Intersect the current clip with these bounds. Pair each push with a pop before returning.</summary>
    public void PushClip(LayoutRect bounds) => SunfleckException.Check(Native.DrawingPushClip(Handle, bounds));
    public void PopClip() => SunfleckException.Check(Native.DrawingPopClip(Handle));
}

public sealed partial class Node
{
    /// <summary>
    /// Replace the callback that draws after the node's content and children.
    /// Prepare any state before drawing. Do not access the node tree during the callback.
    /// </summary>
    public unsafe void SetRenderCallback(Action<DrawingContext> callback)
    {
        ArgumentNullException.ThrowIfNull(callback);
        var node = Handle;
        var state = GCHandle.Alloc((App, callback));
        try
        {
            var registration = new Native.RenderCallback
            {
                StructSize = (uint)sizeof(Native.RenderCallback),
                Version = 1,
                Render = &Render,
                Context = GCHandle.ToIntPtr(state),
                Release = &ReleaseRenderCallback
            };
            SunfleckException.Check(Native.SetRenderCallback(node, &registration));
        }
        catch
        {
            state.Free();
            throw;
        }
    }

    public unsafe void ClearRenderCallback() => SunfleckException.Check(Native.SetRenderCallback(Handle, null));

    /// <summary>Request a repaint after the data used by the render callback changes.</summary>
    public void InvalidateVisual() => SunfleckException.Check(Native.InvalidateVisual(Handle));

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static Result Render(nint context, nint draw, Size size, uint dpi)
    {
        var (app, callback) = ((App, Action<DrawingContext>))GCHandle.FromIntPtr(context).Target!;
        return DrawingContext.Invoke(app, callback, draw, size, dpi);
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static void ReleaseRenderCallback(nint context) => GCHandle.FromIntPtr(context).Free();
}

internal static unsafe partial class Native
{
    [StructLayout(LayoutKind.Sequential)]
    internal struct RenderCallback
    {
        internal uint StructSize, Version;
        internal delegate* unmanaged[Cdecl]<nint, nint, Size, uint, Result> Render;
        internal nint Context;
        internal delegate* unmanaged[Cdecl]<nint, void> Release;
    }

    [DllImport(Library, EntryPoint = "ui_node_set_render_callback", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result SetRenderCallback(nint node, RenderCallback* callback);
    [DllImport(Library, EntryPoint = "ui_node_invalidate_visual", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result InvalidateVisual(nint node);
    [DllImport(Library, EntryPoint = "ui_drawing_fill_rectangle", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result DrawingFillRectangle(nint draw, LayoutRect bounds, Color color, double radius);
    [DllImport(Library, EntryPoint = "ui_drawing_draw_rectangle", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result DrawingDrawRectangle(nint draw, LayoutRect bounds, Color color, double width, double radius);
    [DllImport(Library, EntryPoint = "ui_drawing_draw_line", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result DrawingDrawLine(nint draw, Point start, Point end, Color color, double width);
    [DllImport(Library, EntryPoint = "ui_drawing_fill_ellipse", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result DrawingFillEllipse(nint draw, LayoutRect bounds, Color color);
    [DllImport(Library, EntryPoint = "ui_drawing_draw_ellipse", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result DrawingDrawEllipse(nint draw, LayoutRect bounds, Color color, double width);
    [DllImport(Library, EntryPoint = "ui_drawing_draw_text", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result DrawingDrawText(nint draw, LayoutRect bounds,
        [MarshalAs(UnmanagedType.LPUTF8Str)] string text, Color color);
    [DllImport(Library, EntryPoint = "ui_drawing_draw_image", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result DrawingDrawImage(nint draw, LayoutRect bounds, byte* rgba, uint width, uint height, nuint bytes);
    [DllImport(Library, EntryPoint = "ui_drawing_push_clip", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result DrawingPushClip(nint draw, LayoutRect bounds);
    [DllImport(Library, EntryPoint = "ui_drawing_pop_clip", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result DrawingPopClip(nint draw);
}
