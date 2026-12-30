using System.Runtime.InteropServices;

namespace Sunfleck;

/// <summary>Half-open range in UTF-16 code units. Backward places the caret at Start.</summary>
public readonly record struct TextSelection(uint Start, uint End, bool Backward = false)
{
    public uint CaretIndex => Backward ? Start : End;
}

public sealed partial class Node
{
    /// <summary>The committed TextBox or PasswordBox selection, excluding any IME preview.</summary>
    public TextSelection TextSelection
    {
        get
        {
            SunfleckException.Check(Native.GetTextSelection(Handle, out var range));
            return new(range.Start, range.End, range.Backward != 0);
        }
        set => SunfleckException.Check(Native.SetTextSelection(Handle, value.Start, value.End, value.Backward ? 1u : 0u));
    }

    public uint CaretIndex
    {
        get => TextSelection.CaretIndex;
        set => TextSelection = new(value, value);
    }

    public void SelectAll() => SunfleckException.Check(Native.SelectAll(Handle));
}

internal static unsafe partial class Native
{
    [StructLayout(LayoutKind.Sequential)]
    internal struct SelectionRange
    {
        public uint Start, End, Backward;
    }

    [DllImport(Library, EntryPoint = "ui_node_get_text_selection", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result GetTextSelection(nint node, out SelectionRange selection);

    [DllImport(Library, EntryPoint = "ui_node_set_text_selection", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result SetTextSelection(nint node, uint start, uint end, uint backward);

    [DllImport(Library, EntryPoint = "ui_node_select_all", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result SelectAll(nint node);
}
