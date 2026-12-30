using System.Runtime.InteropServices;

namespace Sunfleck;

public enum WindowDisplayState { Normal, Maximized, Minimized }

[Flags]
public enum WindowChange : uint
{
    None = 0, Created = 1, FirstShown = 2, Moved = 4, Resized = 8, DpiChanged = 16,
    ActivationChanged = 32, DisplayChanged = 64, VisibilityChanged = 128, Closed = 256
}

/// <summary>Outer origin in screen pixels, client dimensions in physical pixels.</summary>
public readonly record struct WindowState(int X, int Y, uint ClientWidth, uint ClientHeight, uint Dpi,
    bool Visible, bool Active, WindowDisplayState Display);

internal static partial class Native
{
    [StructLayout(LayoutKind.Sequential)]
    internal struct WindowSnapshot
    {
        internal uint Size, Version;
        internal int X, Y;
        internal uint Width, Height, Dpi, Visible, Active;
        internal WindowDisplayState Display;
        internal readonly WindowState ToState() => new(X, Y, Width, Height, Dpi, Visible != 0, Active != 0, Display);
    }
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)]
    internal delegate void WindowStateHandler(nint window, WindowChange changes, in WindowSnapshot state, nint context);
    [DllImport(Library, EntryPoint = "ui_window_set_state_handler", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result SetWindowStateHandler(nint window, WindowStateHandler? handler, nint context);
    [DllImport(Library, EntryPoint = "ui_window_get_state", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result GetWindowState(nint window, ref WindowSnapshot state);
    [DllImport(Library, EntryPoint = "ui_window_get_native_handle", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result GetNativeWindowHandle(nint window, out nint nativeHandle);
    [DllImport(Library, EntryPoint = "ui_window_create_hidden", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result CreateHiddenWindow(nint window);
    [DllImport(Library, EntryPoint = "ui_window_show", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result ShowWindow(nint window);
    [DllImport(Library, EntryPoint = "ui_window_set_position", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result SetWindowPosition(nint window, int x, int y);
    [DllImport(Library, EntryPoint = "ui_window_set_client_size", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result SetWindowClientSize(nint window, uint width, uint height);
    [DllImport(Library, EntryPoint = "ui_window_set_minimum_size", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result SetWindowMinimumSize(nint window, uint width, uint height);
    [DllImport(Library, EntryPoint = "ui_window_activate", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result ActivateWindow(nint window);
    [DllImport(Library, EntryPoint = "ui_window_set_display_state", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result SetWindowDisplayState(nint window, WindowDisplayState display);
}

public sealed partial class Window
{
    private Native.WindowStateHandler? stateCallback;
    private Action<WindowChange, WindowState>? stateHandler;
    private nint CheckedWindow
    {
        get
        {
            _ = app.Handle;
            return handle;
        }
    }

    /// <summary>Borrow the Win32 HWND until closure is approved. Unsupported on headless and other backends.</summary>
    public nint NativeWindowHandle
    {
        get
        {
            SunfleckException.Check(GetNativeWindowHandle(out var value));
            return value;
        }
    }

    public Result GetNativeWindowHandle(out nint value) => Native.GetNativeWindowHandle(CheckedWindow, out value);
    public WindowState State
    {
        get
        {
            var state = new Native.WindowSnapshot { Size = (uint)Marshal.SizeOf<Native.WindowSnapshot>(), Version = 1 };
            SunfleckException.Check(Native.GetWindowState(CheckedWindow, ref state));
            return state.ToState();
        }
    }

    public void CreateHidden() => app.CheckBindingResult(Native.CreateHiddenWindow(CheckedWindow));
    public void Show() => app.CheckBindingResult(Native.ShowWindow(CheckedWindow));
    public void Activate() => app.CheckBindingResult(Native.ActivateWindow(CheckedWindow));
    public void SetPosition(int x, int y) => app.CheckBindingResult(Native.SetWindowPosition(CheckedWindow, x, y));
    public void SetClientSize(uint width, uint height) => app.CheckBindingResult(Native.SetWindowClientSize(CheckedWindow, width, height));
    /// <summary>Minimum client size in DIPs. Pass zero for both dimensions to clear it.</summary>
    public void SetMinimumSize(uint width, uint height) => app.CheckBindingResult(Native.SetWindowMinimumSize(CheckedWindow, width, height));
    public void SetDisplayState(WindowDisplayState display) => app.CheckBindingResult(Native.SetWindowDisplayState(CheckedWindow, display));

    /// <summary>Register before opening to see Created and FirstShown. Use App.Post for mutations.</summary>
    public void SetStateHandler(Action<WindowChange, WindowState>? handler)
    {
        stateCallback ??= OnStateChanged;
        SunfleckException.Check(Native.SetWindowStateHandler(CheckedWindow, handler is null ? null : stateCallback, 0));
        stateHandler = handler;
    }

    private void OnStateChanged(nint window, WindowChange changes, in Native.WindowSnapshot state, nint context)
    {
        app.EnterBindingCallback();
        try
        {
            stateHandler!(changes, state.ToState());
        }
        catch (Exception error)
        {
            app.CaptureBindingError(error);
        }
        finally
        {
            app.ExitBindingCallback();
        }
    }
}
