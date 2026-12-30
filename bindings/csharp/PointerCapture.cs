using System.Runtime.InteropServices;

namespace Sunfleck;

public sealed partial class Node
{
    /// <summary>Receive subsequent primary pointer events until release, cancellation or loss of capture.</summary>
    public void CapturePointer() => App.CheckBindingResult(Native.CapturePointer(Handle));

    public void ReleasePointer() => App.CheckBindingResult(Native.ReleasePointer(Handle));

    public bool HasPointerCapture
    {
        get
        {
            SunfleckException.Check(Native.HasPointerCapture(Handle, out var captured));
            return captured != 0;
        }
    }
}

internal static partial class Native
{
    [DllImport(Library, EntryPoint = "ui_node_capture_pointer", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result CapturePointer(nint node);
    [DllImport(Library, EntryPoint = "ui_node_release_pointer", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result ReleasePointer(nint node);
    [DllImport(Library, EntryPoint = "ui_node_has_pointer_capture", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result HasPointerCapture(nint node, out int captured);
}
