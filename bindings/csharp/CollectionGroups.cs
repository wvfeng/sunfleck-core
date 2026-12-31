using System.Runtime.InteropServices;

namespace Sunfleck;

public readonly record struct CollectionGroupRange(string Key, uint First, uint Count, uint Level);

internal interface IGroupedRows
{
    void PublishGroups(PropertyModel model);
}

internal static partial class Native
{
    [StructLayout(LayoutKind.Sequential)]
    internal struct GroupRange
    {
        internal nint Key;
        internal uint First, Count, Level;
    }

    [DllImport(Library, EntryPoint = "ui_collection_set_group_paths", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result SetGroupPaths(nint view, nint[] paths, uint count);

    [DllImport(Library, EntryPoint = "ui_collection_set_group_ranges", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result SetGroupRanges(nint model, GroupRange[] groups, uint count);

    [DllImport(Library, EntryPoint = "ui_collection_group_at", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result GroupAt(nint view, uint index, out GroupRange group);
}

public sealed partial class PropertyModel
{
    public void SetGroupPaths(params string[] paths)
    {
        ArgumentNullException.ThrowIfNull(paths);
        var native = new nint[paths.Length];
        try
        {
            for (int i = 0; i < paths.Length; ++i)
            {
                native[i] = Marshal.StringToCoTaskMemUTF8(Sunfleck.App.Utf8(paths[i]));
            }
            App.CheckBindingResult(Native.SetGroupPaths(Handle, native, (uint)native.Length));
        }
        finally
        {
            foreach (var path in native) { Marshal.FreeCoTaskMem(path); }
        }
    }

    public CollectionGroupRange GetGroupRange(uint index)
    {
        SunfleckException.Check(Native.GroupAt(Handle, index, out var range));
        return new(Marshal.PtrToStringUTF8(range.Key)!, range.First, range.Count, range.Level);
    }

    internal void SetGroupRanges(IReadOnlyList<CollectionGroupRange> groups)
    {
        var native = new Native.GroupRange[groups.Count];
        try
        {
            for (int i = 0; i < groups.Count; ++i)
            {
                var range = groups[i];
                native[i] = new Native.GroupRange
                {
                    Key = Marshal.StringToCoTaskMemUTF8(Sunfleck.App.Utf8(range.Key)),
                    First = range.First,
                    Count = range.Count,
                    Level = range.Level
                };
            }
            App.CheckBindingResult(Native.SetGroupRanges(Handle, native, (uint)native.Length));
        }
        finally
        {
            foreach (var range in native) { Marshal.FreeCoTaskMem(range.Key); }
        }
    }
}
