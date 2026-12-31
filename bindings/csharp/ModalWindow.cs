using System.Runtime.InteropServices;

namespace Sunfleck;

internal static partial class Native
{
    [DllImport(Library, EntryPoint = "ui_window_set_owner", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result SetWindowOwner(nint window, nint owner);
    [DllImport(Library, EntryPoint = "ui_window_get_owner", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result GetWindowOwner(nint window, out nint owner);
    [DllImport(Library, EntryPoint = "ui_window_begin_dialog", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result BeginDialog(nint window, nint owner);
    [DllImport(Library, EntryPoint = "ui_window_show_dialog", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result ShowDialog(nint window, nint owner, out int result);
    [DllImport(Library, EntryPoint = "ui_window_end_dialog", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result EndDialog(nint window, int result);
    [DllImport(Library, EntryPoint = "ui_window_get_dialog_result", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result GetDialogResult(nint window, out int result);
}

public sealed partial class App
{
    internal Window ResolveWindow(nint handle)
    {
        foreach (var window in windows)
        {
            if (window.NativeHandle == handle) { return window; }
        }
        return primaryWindow ??= new Window(this, handle);
    }
}

public sealed partial class Window
{
    public Window? Owner
    {
        get
        {
            _ = app.Handle;
            SunfleckException.Check(Native.GetWindowOwner(handle, out var owner));
            return owner == 0 ? null : app.ResolveWindow(owner);
        }
        set
        {
            _ = app.Handle;
            SunfleckException.Check(Native.SetWindowOwner(handle, value is null ? 0 : CheckOwner(value)));
        }
    }

    private nint CheckOwner(Window owner)
    {
        _ = app.Handle;
        if (owner.app != app) { throw new ArgumentException("Windows must belong to the same app.", nameof(owner)); }
        return owner.handle;
    }

    /// <summary>Open without a nested event loop. Use this from an action, then continue calling Poll.</summary>
    public void BeginDialog(Window? owner = null)
    {
        var parent = owner ?? Owner ?? throw new InvalidOperationException("A dialog requires an owner.");
        app.CheckBindingResult(Native.BeginDialog(handle, CheckOwner(parent)));
    }

    /// <summary>Pump the application until the close decision is final. Call outside event callbacks.</summary>
    public bool ShowDialog(Window? owner = null)
    {
        var parent = owner ?? Owner ?? throw new InvalidOperationException("A dialog requires an owner.");
        app.CheckBindingResult(Native.ShowDialog(handle, CheckOwner(parent), out var result));
        return result == 1;
    }

    public void EndDialog(bool accepted)
    {
        _ = app.Handle;
        app.CheckBindingResult(Native.EndDialog(handle, accepted ? 1 : 2));
    }

    public bool? DialogResult
    {
        get
        {
            _ = app.Handle;
            SunfleckException.Check(Native.GetDialogResult(handle, out var result));
            return result == 0 ? null : result == 1;
        }
    }
}
