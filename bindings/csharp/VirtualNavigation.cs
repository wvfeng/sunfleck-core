using System.Runtime.InteropServices;

namespace Sunfleck;

[StructLayout(LayoutKind.Sequential)]
public readonly record struct ScrollMetrics(
    double Left, double Top, double ViewportWidth, double ViewportHeight,
    double ExtentWidth, double ExtentHeight, double MaxLeft, double MaxTop);

[Flags]
public enum ScrollChange : uint
{
    OffsetChanged = 1, ViewportChanged = 2, ExtentChanged = 4, User = 8, Programmatic = 16
}

public readonly record struct ScrollChangedEvent(ScrollChange Changes, ScrollMetrics Metrics);
public enum RevealMode { Only, Focus, Edit }
public enum RevealStatus { None, Pending, Completed, Unavailable, NotFocusable }

internal static unsafe partial class Native
{
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)]
    internal delegate void ScrollCallback(nint context, nint node, ScrollChange changes, in ScrollMetrics metrics);

    [DllImport(Library, EntryPoint = "ui_scroll_get_metrics", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result GetScrollMetrics(nint node, out ScrollMetrics metrics);
    [DllImport(Library, EntryPoint = "ui_scroll_set_changed_handler", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result SetScrollCallback(nint node, ScrollCallback? handler, nint context);
    [DllImport(Library, EntryPoint = "ui_node_reveal_item", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result RevealItem(nint node, ulong identity, uint column, RevealMode mode);
    [DllImport(Library, EntryPoint = "ui_node_get_reveal_status", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result GetRevealStatus(nint node, out RevealStatus status);
    [DllImport(Library, EntryPoint = "ui_node_get_realized_item", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result GetRealizedItem(nint node, ulong identity, uint column, out nint target);
}

public sealed partial class App
{
    private readonly Dictionary<nint, Native.ScrollCallback> scrollCallbacks = [];

    internal void SetScrollCallback(nint node, Action<ScrollChangedEvent>? handler)
    {
        Native.ScrollCallback? callback = null;
        if (handler is not null)
        {
            callback = (nint _, nint _, ScrollChange changes, in ScrollMetrics metrics) =>
            {
                EnterBindingCallback();
                try { handler(new(changes, metrics)); }
                catch (Exception error) { CaptureBindingError(error); }
                finally { ExitBindingCallback(); }
            };
            scrollCallbacks.EnsureCapacity(scrollCallbacks.Count + 1);
        }
        SunfleckException.Check(Native.SetScrollCallback(node, callback, 0));
        if (callback is null)
        {
            scrollCallbacks.Remove(node);
        }
        else
        {
            scrollCallbacks[node] = callback;
        }
    }
}

public sealed partial class Node
{
    public ScrollMetrics ScrollMetrics
    {
        get
        {
            SunfleckException.Check(Native.GetScrollMetrics(Handle, out var metrics));
            return metrics;
        }
    }

    public void OnScrollChanged(Action<ScrollChangedEvent>? handler) => App.SetScrollCallback(Handle, handler);

    public void RevealItem(ulong identity, uint column = uint.MaxValue, RevealMode mode = RevealMode.Only)
        => SunfleckException.Check(Native.RevealItem(Handle, identity, column, mode));

    public RevealStatus RevealStatus
    {
        get
        {
            SunfleckException.Check(Native.GetRevealStatus(Handle, out var status));
            return status;
        }
    }

    public Node? GetRealizedItem(ulong identity, uint column = uint.MaxValue)
    {
        SunfleckException.Check(Native.GetRealizedItem(Handle, identity, column, out var target));
        return target == 0 ? null : new Node(App, target);
    }
}
