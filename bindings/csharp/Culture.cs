using System.Globalization;
using System.Runtime.InteropServices;

namespace Sunfleck;

public sealed partial class App
{
    /// <summary>Default editor culture. Set null to restore the original defaults.</summary>
    public CultureInfo? Culture
    {
        get
        {
            SunfleckException.Check(Native.GetAppCulture(Handle, out var value));
            var name = Marshal.PtrToStringUTF8(value);
            return string.IsNullOrEmpty(name) ? null : CultureInfo.GetCultureInfo(name);
        }
        set => SunfleckException.Check(Native.SetAppCulture(Handle, value?.Name ?? string.Empty));
    }
}

public sealed partial class Node
{
    /// <summary>Effective culture of a NumericBox editor or date root. Set null to inherit.</summary>
    public CultureInfo? Culture
    {
        get
        {
            SunfleckException.Check(Native.GetNodeCulture(Handle, out var value));
            var name = Marshal.PtrToStringUTF8(value);
            return string.IsNullOrEmpty(name) ? null : CultureInfo.GetCultureInfo(name);
        }
        set => SunfleckException.Check(Native.SetNodeCulture(Handle, value?.Name));
    }
}

internal static partial class Native
{
    [DllImport(Library, EntryPoint = "ui_app_set_culture", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result SetAppCulture(nint handle, [MarshalAs(UnmanagedType.LPUTF8Str)] string? name);

    [DllImport(Library, EntryPoint = "ui_app_get_culture", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result GetAppCulture(nint handle, out nint name);

    [DllImport(Library, EntryPoint = "ui_node_set_culture", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result SetNodeCulture(nint handle, [MarshalAs(UnmanagedType.LPUTF8Str)] string? name);

    [DllImport(Library, EntryPoint = "ui_node_get_culture", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result GetNodeCulture(nint handle, out nint name);
}
