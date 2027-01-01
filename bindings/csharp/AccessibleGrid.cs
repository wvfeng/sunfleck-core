using System.Runtime.InteropServices;
using System.Text;

namespace Sunfleck;

/// <summary>Visible bounds in client-area device pixels. Off-screen elements have empty bounds.</summary>
[StructLayout(LayoutKind.Sequential)]
public readonly record struct AccessibleBounds(int X, int Y, int Width, int Height);

public readonly record struct AccessibleColumnHeader(string Text, AccessibleBounds Bounds);
public readonly record struct AccessibleGridCell(string Text, ulong Identity, AccessibleBounds Bounds,
    bool Selected, bool Frozen, bool Editing, bool Visible);

public sealed partial class Node
{
    /// <summary>View rows and logical columns, including columns outside the viewport.</summary>
    public (uint Rows, uint Columns) AccessibleGridSize
    {
        get
        {
            SunfleckException.Check(Native.AccessibleGridSize(Handle, out var rows, out var columns));
            return (rows, columns);
        }
    }

    public AccessibleColumnHeader GetAccessibleColumnHeader(uint column)
    {
        nuint size = 0;
        App.CheckBindingResult(Native.AccessibleGridHeader(Handle, column, null, ref size, out _));
        var text = new byte[checked((int)size)];
        App.CheckBindingResult(Native.AccessibleGridHeader(Handle, column, text, ref size, out var bounds));
        return new(Encoding.UTF8.GetString(text, 0, checked((int)size - 1)), bounds);
    }

    /// <summary>Read a zero-based view row and logical column without scrolling or realizing a row.</summary>
    public AccessibleGridCell GetAccessibleCell(uint row, uint column)
    {
        nuint size = 0;
        App.CheckBindingResult(Native.AccessibleGridCell(Handle, row, column, null, ref size, out _));
        var text = new byte[checked((int)size)];
        App.CheckBindingResult(Native.AccessibleGridCell(Handle, row, column, text, ref size, out var cell));
        return new(Encoding.UTF8.GetString(text, 0, checked((int)size - 1)), cell.Identity, cell.Bounds,
            cell.Selected != 0, cell.Frozen != 0, cell.Editing != 0, cell.Visible != 0);
    }

    /// <summary>Request visibility on the next layout pass without changing selection.</summary>
    public void ScrollCellIntoView(uint row, uint column)
        => App.CheckBindingResult(Native.ScrollCellIntoView(Handle, row, column));
}

internal static partial class Native
{
    [StructLayout(LayoutKind.Sequential)]
    internal struct AccessibleCellInfo
    {
        internal ulong Identity;
        internal AccessibleBounds Bounds;
        internal uint Selected, Frozen, Editing, Visible;
    }

    [DllImport(Library, EntryPoint = "ui_data_grid_accessible_size", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result AccessibleGridSize(nint grid, out uint rows, out uint columns);
    [DllImport(Library, EntryPoint = "ui_data_grid_accessible_header", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result AccessibleGridHeader(nint grid, uint column, [Out] byte[]? text, ref nuint size,
        out AccessibleBounds bounds);
    [DllImport(Library, EntryPoint = "ui_data_grid_accessible_cell", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result AccessibleGridCell(nint grid, uint row, uint column, [Out] byte[]? text, ref nuint size,
        out AccessibleCellInfo cell);
    [DllImport(Library, EntryPoint = "ui_data_grid_scroll_cell_into_view", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result ScrollCellIntoView(nint grid, uint row, uint column);
}
