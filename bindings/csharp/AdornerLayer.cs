using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;

namespace Sunfleck;

/// <summary>Draw overlays on existing nodes without changing layout or the visual tree.</summary>
public static class AdornerLayer
{
    /// <summary>
    /// Add an overlay in the target's local DIPs. Later overlays on the same target appear on top.
    /// Outset (0 to 4096 DIPs) extends the drawing and hit area, subject to ancestor clips.
    /// Without a pointer callback the overlay is transparent to input. Handling Down
    /// captures subsequent pointer events even outside the area. Dispose to remove it.
    /// </summary>
    public static Adorner Add(Node target, Action<DrawingContext> render,
        Func<PointerAction, Point, bool>? pointer = null, double outset = 0)
    {
        ArgumentNullException.ThrowIfNull(target);
        ArgumentNullException.ThrowIfNull(render);
        return new Adorner(target, render, pointer, outset);
    }
}

/// <summary>A UI-thread registration that expires when its target is removed.</summary>
public sealed class Adorner : IDisposable
{
    private sealed record Callbacks(Adorner Owner, App App, Action<DrawingContext> Render,
        Func<PointerAction, Point, bool>? Pointer);

    private readonly int thread = Environment.CurrentManagedThreadId;
    private nint handle;

    internal unsafe Adorner(Node target, Action<DrawingContext> render,
        Func<PointerAction, Point, bool>? pointer, double outset)
    {
        var node = target.Handle;
        var callbacks = GCHandle.Alloc(new Callbacks(this, target.App, render, pointer));
        try
        {
            var registration = new Native.RenderCallback
            {
                StructSize = (uint)sizeof(Native.RenderCallback),
                Version = 1,
                Render = &Render,
                Context = GCHandle.ToIntPtr(callbacks),
                Release = &Release
            };
            var input = pointer is null ? 0 : (nint)(delegate* unmanaged[Cdecl]<nint, PointerAction, Point, int>)&Pointer;
            SunfleckException.Check(Native.AddAdorner(node, &registration, outset, input, out handle));
        }
        catch
        {
            callbacks.Free();
            throw;
        }
    }

    public bool IsAttached
    {
        get
        {
            if (handle == 0) { return false; }
            CheckThread();
            SunfleckException.Check(Native.IsAdornerAttached(handle, out var attached));
            return attached != 0;
        }
    }

    /// <summary>Request a repaint after the overlay's data changes.</summary>
    public void Invalidate()
    {
        if (handle == 0) { throw new SunfleckException(Result.InvalidState); }
        CheckThread();
        SunfleckException.Check(Native.InvalidateAdorner(handle));
    }

    public void Dispose()
    {
        if (handle == 0) { return; }
        CheckThread();
        var token = handle;
        // Explicit removal may synchronously call Release. Only one path owns the token.
        handle = 0;
        try
        {
            SunfleckException.Check(Native.DestroyAdorner(token));
        }
        catch
        {
            handle = token;
            throw;
        }
    }

    private void CheckThread()
    {
        if (Environment.CurrentManagedThreadId != thread)
        {
            throw new SunfleckException(Result.WrongThread);
        }
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static Result Render(nint context, nint draw, Size size, uint dpi)
    {
        var callbacks = (Callbacks)GCHandle.FromIntPtr(context).Target!;
        return DrawingContext.Invoke(callbacks.App, callbacks.Render, draw, size, dpi);
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int Pointer(nint context, PointerAction action, Point local)
    {
        var callbacks = (Callbacks)GCHandle.FromIntPtr(context).Target!;
        callbacks.App.EnterBindingCallback();
        try
        {
            return callbacks.Pointer!(action, local) ? 1 : 0;
        }
        catch (Exception error)
        {
            callbacks.App.CaptureBindingError(error);
            return -1;
        }
        finally
        {
            callbacks.App.ExitBindingCallback();
        }
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static void Release(nint context)
    {
        var root = GCHandle.FromIntPtr(context);
        var callbacks = (Callbacks)root.Target!;
        try
        {
            // On automatic expiry the native registration is gone. Free its weak token too.
            callbacks.Owner.Dispose();
        }
        catch (Exception error)
        {
            callbacks.App.CaptureBindingError(error);
        }
        finally
        {
            root.Free();
        }
    }
}

internal static unsafe partial class Native
{
    [DllImport(Library, EntryPoint = "ui_adorner_layer_add", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result AddAdorner(nint target, RenderCallback* callback, double outset, nint pointer, out nint token);
    [DllImport(Library, EntryPoint = "ui_adorner_destroy", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result DestroyAdorner(nint token);
    [DllImport(Library, EntryPoint = "ui_adorner_invalidate", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result InvalidateAdorner(nint token);
    [DllImport(Library, EntryPoint = "ui_adorner_is_attached", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result IsAdornerAttached(nint token, out uint attached);
}
