using System.Runtime.InteropServices;
using System.Text;

namespace Sunfleck;

internal static partial class Native
{
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)]
    internal delegate Result ItemSelector(nint context, ulong identity, nint label, nint model, out nint key);

    [DllImport(Library, EntryPoint = "ui_data_grid_set_cell_template_selector", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result SetCellSelector(nint node, uint column, ItemSelector? selector, nint context);

    [DllImport(Library, EntryPoint = "ui_data_grid_set_cell_editing_template_selector", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result SetCellEditingSelector(nint node, uint column, ItemSelector? selector, nint context);

    [DllImport(Library, EntryPoint = "ui_node_set_selector_dependencies", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result SetSelectorDependencies(nint node, [In] nint[] paths, nuint count);

    [DllImport(Library, EntryPoint = "ui_node_set_item_template_selector", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result SetItemSelector(nint node, ItemSelector? selector, nint context);

    [DllImport(Library, EntryPoint = "ui_node_set_selection_box_item_template_selector", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result SetSelectionBoxSelector(nint node, ItemSelector? selector, nint context);

    [DllImport(Library, EntryPoint = "ui_node_set_content_template_selector", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result SetContentSelector(nint node, ItemSelector? selector, nint context);

    [DllImport(Library, EntryPoint = "ui_node_set_item_container_style_selector", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result SetContainerStyleSelector(nint node, ItemSelector? selector, nint context);

    [DllImport(Library, EntryPoint = "ui_model_set_data_type", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result SetDataType(nint model, [MarshalAs(UnmanagedType.LPUTF8Str)] string type);
}

public sealed partial class PropertyModel
{
    /// <summary>Sets the stable type key used by implicit DataTemplate resources once.</summary>
    public void SetDataType(string type) =>
        SunfleckException.Check(Native.SetDataType(Handle, Sunfleck.App.Utf8(type)));
}

internal enum SelectorKind { Item, ContainerStyle, Content, SelectionBox, Cell, CellEdit }

public readonly record struct ItemTemplateContext(ulong Identity, string Label, PropertyModel? Model)
{
    public Node? Host { get; init; }
    public uint? ColumnIndex { get; init; }
}

public sealed partial class Node
{
    /// <summary>Limit SDK selector refresh to these model paths. An empty list observes all paths.</summary>
    public void SetSelectorDependencies(params string[] paths)
    {
        ArgumentNullException.ThrowIfNull(paths);
        var pointers = new nint[paths.Length];
        try
        {
            for (int i = 0; i < paths.Length; i++)
            {
                pointers[i] = Marshal.StringToCoTaskMemUTF8(Sunfleck.App.Utf8(paths[i]));
            }
            SunfleckException.Check(Native.SetSelectorDependencies(Handle, pointers, (nuint)pointers.Length));
        }
        finally
        {
            foreach (var pointer in pointers)
            {
                Marshal.FreeCoTaskMem(pointer);
            }
        }
    }

    /// <summary>Select a display template for an absolute, zero-based DataGrid column.</summary>
    public void SetCellTemplateSelector(uint column, Func<ItemTemplateContext, string?>? selector) =>
        App.SetItemSelector(this, selector, SelectorKind.Cell, column);

    /// <summary>Select the editor at the beginning of each edit session.</summary>
    public void SetCellEditingTemplateSelector(uint column, Func<ItemTemplateContext, string?>? selector) =>
        App.SetItemSelector(this, selector, SelectorKind.CellEdit, column);

    /// <summary>Return a template key or null for fallback. Pass null to restore declarative selection.</summary>
    public void SetItemTemplateSelector(Func<ItemTemplateContext, string?>? selector) =>
        App.SetItemSelector(this, selector, SelectorKind.Item);

    /// <summary>Choose the selected item preview independently of the drop-down list.</summary>
    public void SetSelectionBoxItemTemplateSelector(Func<ItemTemplateContext, string?>? selector) =>
        App.SetItemSelector(this, selector, SelectorKind.SelectionBox);

    /// <summary>Choose a keyed content template. Pass null to restore declarative selection.</summary>
    public void SetContentTemplateSelector(Func<ItemTemplateContext, string?>? selector) =>
        App.SetItemSelector(this, selector, SelectorKind.Content);

    /// <summary>Return a StyleCase value or null for the default style. Pass null to restore declarative selection.</summary>
    public void SetItemContainerStyleSelector(Func<ItemTemplateContext, string?>? selector) =>
        App.SetItemSelector(this, selector, SelectorKind.ContainerStyle);
}

public sealed partial class App
{
    private readonly Dictionary<(nint Node, SelectorKind Kind, uint? Column), (ulong Id, Native.ItemSelector Callback)> itemSelectors = [];

    internal void SetItemSelector(Node host, Func<ItemTemplateContext, string?>? selector, SelectorKind kind, uint? column = null)
    {
        var node = host.Handle;
        var id = host.DebugId;
        Native.ItemSelector? callback = null;
        if (selector is not null)
        {
            itemSelectors.EnsureCapacity(itemSelectors.Count + 1);
            // Native code borrows this buffer until the next invocation.
            byte[] buffer = [];
            callback = (nint _, ulong identity, nint label, nint model, out nint key) =>
            {
                key = 0;
                EnterBindingCallback();
                try
                {
                    var item = new ItemTemplateContext(identity, Marshal.PtrToStringUTF8(label) ?? string.Empty,
                        model == 0 ? null : ResolveComponentModel(model)) { Host = host, ColumnIndex = column };
                    var selected = selector(item);
                    if (selected is not null)
                    {
                        int size = Encoding.UTF8.GetByteCount(Utf8(selected));
                        if (buffer.Length <= size)
                        {
                            buffer = GC.AllocateArray<byte>(checked(size + 1), pinned: true);
                        }
                        Encoding.UTF8.GetBytes(selected, buffer);
                        buffer[size] = 0;
                        key = Marshal.UnsafeAddrOfPinnedArrayElement(buffer, 0);
                    }
                    return Result.Ok;
                }
                catch (Exception error)
                {
                    CaptureBindingError(error);
                    return Result.InvalidState;
                }
                finally
                {
                    ExitBindingCallback();
                }
            };
        }
        Result result = kind switch
        {
            SelectorKind.Cell => Native.SetCellSelector(node, column!.Value, callback, 0),
            SelectorKind.CellEdit => Native.SetCellEditingSelector(node, column!.Value, callback, 0),
            SelectorKind.Content => Native.SetContentSelector(node, callback, 0),
            SelectorKind.SelectionBox => Native.SetSelectionBoxSelector(node, callback, 0),
            SelectorKind.ContainerStyle => Native.SetContainerStyleSelector(node, callback, 0),
            _ => Native.SetItemSelector(node, callback, 0)
        };
        if (result == Result.Ok)
        {
            if (callback is null)
            {
                itemSelectors.Remove((node, kind, column));
            }
            else
            {
                itemSelectors[(node, kind, column)] = (id, callback);
            }
        }
        CheckBindingResult(result);
    }
}
