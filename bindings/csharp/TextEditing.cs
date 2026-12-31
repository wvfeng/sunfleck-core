using System.Runtime.InteropServices;

namespace Sunfleck;

public sealed partial class Node
{
    /// <summary>Prevents user edits while keeping selection, copying and model updates available.</summary>
    public bool IsReadOnly
    {
        get => (bool)GetProperty(PropertyTarget.IsReadOnly)!;
        set => SetProperty(PropertyTarget.IsReadOnly, value);
    }

    /// <summary>Maximum user input length in UTF-16 code units. Zero means unlimited.</summary>
    public int MaxLength
    {
        get => checked((int)(long)GetProperty(PropertyTarget.MaxLength)!);
        set => SetProperty(PropertyTarget.MaxLength, value);
    }

    public bool CanUndo
    {
        get
        {
            SunfleckException.Check(Native.CanUndo(Handle, out var available));
            return available != 0;
        }
    }

    public bool CanRedo
    {
        get
        {
            SunfleckException.Check(Native.CanRedo(Handle, out var available));
            return available != 0;
        }
    }

    /// <summary>Applies one undoable user edit to the current TextBox selection.</summary>
    public void ReplaceSelection(string text)
    {
        ArgumentNullException.ThrowIfNull(text);
        if (text.Contains('\0'))
        {
            throw new ArgumentException("Text cannot contain embedded nulls.", nameof(text));
        }
        SunfleckException.Check(Native.ReplaceSelection(Handle, text));
    }

    public void Undo() => SunfleckException.Check(Native.Undo(Handle));
    public void Redo() => SunfleckException.Check(Native.Redo(Handle));
    public void ClearUndo() => SunfleckException.Check(Native.ClearUndo(Handle));
}

internal static unsafe partial class Native
{
    [DllImport(Library, EntryPoint = "ui_node_replace_selection", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result ReplaceSelection(nint node, [MarshalAs(UnmanagedType.LPUTF8Str)] string text);

    [DllImport(Library, EntryPoint = "ui_node_can_undo", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result CanUndo(nint node, out uint available);

    [DllImport(Library, EntryPoint = "ui_node_can_redo", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result CanRedo(nint node, out uint available);

    [DllImport(Library, EntryPoint = "ui_node_undo", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result Undo(nint node);

    [DllImport(Library, EntryPoint = "ui_node_redo", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result Redo(nint node);

    [DllImport(Library, EntryPoint = "ui_node_clear_undo", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result ClearUndo(nint node);
}
