using System.Collections;
using System.Runtime.InteropServices;

namespace Sunfleck;

internal static partial class Native
{
    [DllImport(Library, EntryPoint = "ui_node_insert", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result InsertChild(nint parent, uint index, nint child);
    [DllImport(Library, EntryPoint = "ui_node_remove", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result RemoveChild(nint parent, nint child);
    [DllImport(Library, EntryPoint = "ui_node_remove_at", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result RemoveChildAt(nint parent, uint index);
    [DllImport(Library, EntryPoint = "ui_node_clear_children", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result ClearChildren(nint parent);
    [DllImport(Library, EntryPoint = "ui_node_move_to", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result MoveNodeTo(nint child, nint newParent, uint index);
    [DllImport(Library, EntryPoint = "ui_node_detach", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result DetachNode(nint child);
}

public sealed partial class Node
{
    private NodeChildren? children;
    public NodeChildren Children => children ??= new NodeChildren(this);

    public void Insert(uint index, Node child)
    {
        ArgumentNullException.ThrowIfNull(child);
        App.CheckOwner(child.App);
        App.CheckBindingResult(Native.InsertChild(Handle, index, child.Handle));
    }

    public void Remove(Node child)
    {
        ArgumentNullException.ThrowIfNull(child);
        App.CheckOwner(child.App);
        App.CheckBindingResult(Native.RemoveChild(Handle, child.Handle));
    }

    public void RemoveAt(uint index) => App.CheckBindingResult(Native.RemoveChildAt(Handle, index));
    public void ClearChildren() => App.CheckBindingResult(Native.ClearChildren(Handle));
    public void Detach() => App.CheckBindingResult(Native.DetachNode(Handle));

    /// <summary>Attach or move this node to its final index, defaulting to the end.</summary>
    public void MoveTo(Node newParent, uint index = uint.MaxValue)
    {
        ArgumentNullException.ThrowIfNull(newParent);
        App.CheckOwner(newParent.App);
        App.CheckBindingResult(Native.MoveNodeTo(Handle, newParent.Handle, index));
    }
}

public abstract partial class FrameworkElement
{
    public NodeChildren Children => Node.Children;
}

/// <summary>
/// Live logical children. Removing a child preserves the node for reuse.
/// Use the source collection to change generated items.
/// </summary>
public sealed class NodeChildren : IReadOnlyList<Node>
{
    private readonly Node parent;
    internal NodeChildren(Node parent) => this.parent = parent;

    public int Count => checked((int)parent.GetChildCount(TreeKind.Logical));
    public Node this[int index] => parent.GetChild(TreeKind.Logical, Index(index));
    public void Add(Node child) => parent.Append(child);
    public void Add(FrameworkElement child) => Add(Unwrap(child));
    public void Insert(int index, Node child) => parent.Insert(Index(index), child);
    public void Insert(int index, FrameworkElement child) => Insert(index, Unwrap(child));
    public void Remove(Node child) => parent.Remove(child);
    public void Remove(FrameworkElement child) => Remove(Unwrap(child));
    public void RemoveAt(int index) => parent.RemoveAt(Index(index));
    public void Clear() => parent.ClearChildren();

    public IEnumerator<Node> GetEnumerator()
    {
        var count = Count;
        for (var index = 0; index < count; ++index)
        {
            yield return this[index];
        }
    }

    IEnumerator IEnumerable.GetEnumerator() => GetEnumerator();

    private static uint Index(int index)
    {
        ArgumentOutOfRangeException.ThrowIfNegative(index);
        return (uint)index;
    }

    private static Node Unwrap(FrameworkElement child)
    {
        ArgumentNullException.ThrowIfNull(child);
        return child.Node;
    }
}
