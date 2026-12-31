using System.Runtime.InteropServices;

namespace Sunfleck;

public enum NativeControlBackend { None, Win32Child }

public enum NativeControlOwnership
{
    /// <summary>Removal hides the control and clears the host's clip. The caller owns the control.</summary>
    Borrowed,
    /// <summary>After a successful attachment, removal destroys the control.</summary>
    Owned
}

/// <summary>Host an existing platform child control in a Canvas, Border or Panel.</summary>
public static class NativeControlHost
{
    /// <summary>Headless sessions and platforms without a native control backend return None.</summary>
    public static NativeControlBackend GetBackend(App app)
    {
        ArgumentNullException.ThrowIfNull(app);
        SunfleckException.Check(Native.GetNativeControlBackend(app.Handle, out var backend));
        return backend;
    }

    /// <summary>
    /// On Win32, pass an existing WS_CHILD window created on the UI thread with the
    /// target's Sunfleck window as its parent. Use Node.Focus and Node.HasFocus for focus.
    /// </summary>
    public static void Attach(Node target, nint handle, NativeControlOwnership ownership = NativeControlOwnership.Borrowed)
    {
        ArgumentNullException.ThrowIfNull(target);
        target.App.CheckBindingResult(Native.AttachNativeControl(target.Handle, handle, ownership));
    }

    /// <summary>Remove the hosted control according to its ownership. An empty host is unchanged.</summary>
    public static void Detach(Node target)
    {
        ArgumentNullException.ThrowIfNull(target);
        target.App.CheckBindingResult(Native.DetachNativeControl(target.Handle));
    }

    /// <summary>Borrow the attached handle, or return zero for an empty host.</summary>
    public static nint GetHandle(Node target)
    {
        ArgumentNullException.ThrowIfNull(target);
        SunfleckException.Check(Native.GetNativeControl(target.Handle, out var handle));
        return handle;
    }
}

internal static partial class Native
{
    [DllImport(Library, EntryPoint = "ui_app_get_native_control_backend", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result GetNativeControlBackend(nint app, out NativeControlBackend backend);
    [DllImport(Library, EntryPoint = "ui_node_attach_native_control", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result AttachNativeControl(nint target, nint handle, NativeControlOwnership ownership);
    [DllImport(Library, EntryPoint = "ui_node_detach_native_control", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result DetachNativeControl(nint target);
    [DllImport(Library, EntryPoint = "ui_node_get_native_control", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result GetNativeControl(nint target, out nint handle);
}
