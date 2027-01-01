using System.Runtime.InteropServices;
using System.Text;

namespace Sunfleck;

/// <summary>Committed text and selection. Length, anchor and caret count UTF-16 code units.</summary>
public sealed record AccessibleText(string Text, uint Length, uint Anchor, uint Caret, bool ReadOnly, bool Selectable);

public sealed partial class Node
{
    /// <summary>Read the accessible document and its selection. Passwords are never exposed.</summary>
    public AccessibleText GetAccessibleText()
    {
        nuint size = 0;
        SunfleckException.Check(Native.GetAccessibleText(Handle, out _, null, ref size));
        var text = new byte[checked((int)size)];
        SunfleckException.Check(Native.GetAccessibleText(Handle, out var info, text, ref size));
        return new(Encoding.UTF8.GetString(text, 0, checked((int)size - 1)), info.Length,
            info.Anchor, info.Caret, info.ReadOnly != 0, info.Selectable != 0);
    }

    /// <summary>Set the selection direction explicitly. Equal endpoints place the caret.</summary>
    public void SelectAccessibleText(uint anchor, uint caret)
        => App.CheckBindingResult(Native.SelectAccessibleText(Handle, anchor, caret));

    /// <summary>Reveal a half-open UTF-16 range without changing the selection.</summary>
    public void ScrollTextIntoView(uint start, uint end, bool alignTop = true)
        => App.CheckBindingResult(Native.ScrollTextIntoView(Handle, start, end, alignTop ? 1u : 0u));
}

internal static partial class Native
{
    [StructLayout(LayoutKind.Sequential)]
    internal struct AccessibleTextInfo
    {
        internal uint Length, Anchor, Caret, ReadOnly, Selectable;
    }

    [DllImport(Library, EntryPoint = "ui_node_get_accessible_text", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result GetAccessibleText(nint node, out AccessibleTextInfo info, [Out] byte[]? text, ref nuint size);
    [DllImport(Library, EntryPoint = "ui_node_select_accessible_text", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result SelectAccessibleText(nint node, uint anchor, uint caret);
    [DllImport(Library, EntryPoint = "ui_node_scroll_text_into_view", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result ScrollTextIntoView(nint node, uint start, uint end, uint alignTop);
}
