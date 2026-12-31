using System.Collections.Specialized;
using System.Runtime.InteropServices;

namespace Sunfleck;

public sealed record DataGridColumn(string Path,string Header,double Width=120,bool Editable=true);

public enum GridChange { ColumnWidthChanged, SortChanged, SelectionChanged, CellSelectionChanged }
public enum GridSelectionUnit { Row, Cell }
[StructLayout(LayoutKind.Sequential)]
public readonly record struct GridCellSelection(ulong AnchorIdentity, ulong ActiveIdentity, uint AnchorColumn, uint ActiveColumn);
public readonly record struct GridChangedEvent(GridChange Change, uint Column, double Width, bool Descending);

public enum CollectionSort { SourceOrder, Ascending, Descending }

internal static unsafe partial class Native
{
    [DllImport(Library, EntryPoint = "ui_data_grid_set_selection_unit", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result SetGridSelectionUnit(nint grid, GridSelectionUnit unit);
    [DllImport(Library, EntryPoint = "ui_data_grid_get_selection_unit", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result GetGridSelectionUnit(nint grid, out GridSelectionUnit unit);
    [DllImport(Library, EntryPoint = "ui_data_grid_select_cell", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result SelectCell(nint grid, ulong identity, uint column, uint extend);
    [DllImport(Library, EntryPoint = "ui_data_grid_clear_cell_selection", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result ClearCellSelection(nint grid);
    [DllImport(Library, EntryPoint = "ui_data_grid_get_cell_selection", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result GetCellSelection(nint grid, out GridCellSelection selection);
    [DllImport(Library, EntryPoint = "ui_data_grid_is_cell_selected", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result IsCellSelected(nint grid, ulong identity, uint column, out uint selected);
    [DllImport(Library, EntryPoint = "ui_data_grid_selected_cell_rows", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result SelectedCellRows(nint grid, [Out] ulong[]? rows, ref uint count);
    [StructLayout(LayoutKind.Sequential)]
    internal struct GridColumn {
        [MarshalAs(UnmanagedType.LPUTF8Str)] public string Path;
        [MarshalAs(UnmanagedType.LPUTF8Str)] public string Header;
        public double Width;
        public uint Editable;
    }
    [DllImport(Library, EntryPoint="ui_data_grid_set_column_header", CallingConvention=CallingConvention.Cdecl)]
    internal static extern Result SetGridHeader(nint grid, uint column, [MarshalAs(UnmanagedType.LPUTF8Str)] string header);
    [DllImport(Library, EntryPoint="ui_data_grid_set_column_size", CallingConvention=CallingConvention.Cdecl)]
    internal static extern Result SetGridSize(nint grid, uint column, [MarshalAs(UnmanagedType.LPUTF8Str)] string width);
    [DllImport(Library, EntryPoint="ui_data_grid_column_width", CallingConvention=CallingConvention.Cdecl)]
    internal static extern Result GetGridWidth(nint grid, uint column, out double width);
    [DllImport(Library, EntryPoint="ui_data_grid_selected_items", CallingConvention=CallingConvention.Cdecl)]
    internal static extern Result GetGridSelection(nint grid, [Out] ulong[]? items, ref uint count);
    [DllImport(Library, EntryPoint="ui_data_grid_set_selected_items", CallingConvention=CallingConvention.Cdecl)]
    internal static extern Result SetGridSelection(nint grid, ulong[] items, uint count);
    [DllImport(Library, EntryPoint="ui_data_grid_set_row_expanded", CallingConvention=CallingConvention.Cdecl)]
    internal static extern Result SetGridExpanded(nint grid, ulong identity, uint expanded);
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)]
    internal delegate void GridCallback(nint context, nint grid, GridChange change, uint column, double width, uint descending);
    [DllImport(Library, EntryPoint="ui_data_grid_set_changed_handler", CallingConvention=CallingConvention.Cdecl)]
    internal static extern Result SetGridCallback(nint grid, GridCallback? handler, nint context);
    [DllImport(Library, EntryPoint="ui_data_grid_set_columns", CallingConvention=CallingConvention.Cdecl)]
    internal static extern Result GridColumns(nint grid,GridColumn[] columns,uint count);
    [DllImport(Library, EntryPoint = "ui_data_grid_set_frozen_column_count", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result SetFrozenColumnCount(nint grid, uint count);
    [DllImport(Library, EntryPoint = "ui_data_grid_get_frozen_column_count", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result GetFrozenColumnCount(nint grid, out uint count);
    [DllImport(Library, EntryPoint="ui_data_grid_set_column_width", CallingConvention=CallingConvention.Cdecl)]
    internal static extern Result GridWidth(nint grid,uint column,double width);
    [DllImport(Library, EntryPoint="ui_data_grid_sort_column", CallingConvention=CallingConvention.Cdecl)]
    internal static extern Result SortColumn(nint grid,uint column,uint descending);
    [DllImport(Library, EntryPoint = "ui_data_grid_begin_edit", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result BeginEdit(nint row, uint column, out nint input);
    [DllImport(Library, EntryPoint = "ui_data_grid_get_edit_input", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result GetCellEditInput(nint row, uint index, out nint input);
    [DllImport(Library, EntryPoint = "ui_data_grid_finish_edit", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result FinishEdit(nint cell,uint commit);
    [DllImport(Library, EntryPoint = "ui_data_grid_finish_row_edit", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result FinishRowEdit(nint row,uint commit);
    [DllImport(Library, EntryPoint="ui_node_set_items_source", CallingConvention=CallingConvention.Cdecl)]
    internal static extern Result SetItemsSource(nint node, nint source);
    [DllImport(Library, EntryPoint="ui_node_set_item_template", CallingConvention=CallingConvention.Cdecl)]
    internal static extern Result SetItemTemplate(nint node, [MarshalAs(UnmanagedType.LPUTF8Str)] string? label,
        [MarshalAs(UnmanagedType.LPUTF8Str)] string? xml, nuint size);
    [DllImport(Library, EntryPoint="ui_data_grid_is_selected", CallingConvention=CallingConvention.Cdecl)]
    internal static extern Result IsRowSelected(nint grid, ulong identity, out uint selected);
    [DllImport(Library, EntryPoint="ui_node_get_item_identity", CallingConvention=CallingConvention.Cdecl)]
    internal static extern Result GetItemIdentity(nint node, out ulong identity);
    [DllImport(Library, EntryPoint="ui_collection_set_view", CallingConvention=CallingConvention.Cdecl)]
    internal static extern Result SetCollectionView(nint view,nint source,CollectionSort sort,[MarshalAs(UnmanagedType.LPUTF8Str)] string filter);
    [DllImport(Library, EntryPoint="ui_collection_set_decimal_view", CallingConvention=CallingConvention.Cdecl)]
    internal static extern Result SetDecimalView(nint view, nint source, [MarshalAs(UnmanagedType.LPUTF8Str)] string path,
        CollectionSort sort, [MarshalAs(UnmanagedType.LPUTF8Str)] string filter);
    [DllImport(Library, EntryPoint="ui_collection_set_group_by_label", CallingConvention=CallingConvention.Cdecl)]
    internal static extern Result SetGroupByLabel(nint view, uint enabled);
    [DllImport(Library, EntryPoint="ui_collection_group_count", CallingConvention=CallingConvention.Cdecl)]
    internal static extern Result CollectionGroupCount(nint view, out uint count);
    [DllImport(Library, EntryPoint="ui_collection_group", CallingConvention=CallingConvention.Cdecl)]
    internal static extern Result CollectionGroup(nint view, uint index, out nint key, out uint first, out uint count);
    [DllImport(Library, EntryPoint="ui_model_enable_text_collection", CallingConvention=CallingConvention.Cdecl)]
    internal static extern Result EnableTextCollection(nint model);
    [DllImport(Library, EntryPoint="ui_collection_size", CallingConvention=CallingConvention.Cdecl)]
    internal static extern Result CollectionSize(nint model, out uint count);
    [DllImport(Library, EntryPoint="ui_collection_item", CallingConvention=CallingConvention.Cdecl)]
    internal static extern Result CollectionItem(nint model, uint index, out ulong identity, out nint text);
    [DllImport(Library, EntryPoint="ui_collection_splice", CallingConvention=CallingConvention.Cdecl)]
    internal static extern Result CollectionSplice(nint model, uint index, uint removed, nint[] inserted, uint count);
    [DllImport(Library, EntryPoint="ui_collection_splice_models", CallingConvention=CallingConvention.Cdecl)]
    internal static extern Result CollectionSpliceModels(nint model, uint index, uint removed, nint[] labels, nint[] contexts, uint count);
    [DllImport(Library, EntryPoint="ui_collection_item_model", CallingConvention=CallingConvention.Cdecl)]
    internal static extern Result CollectionItemModel(nint model, uint index, out nint context);
    [DllImport(Library, EntryPoint="ui_collection_move", CallingConvention=CallingConvention.Cdecl)]
    internal static extern Result CollectionMove(nint model, uint index, uint count, uint destination);
}

public sealed partial class App
{
    private readonly Dictionary<nint, Native.GridCallback> gridCallbacks = [];
    internal void SetGridCallback(nint grid, Action<GridChangedEvent>? handler)
    {
        Native.GridCallback? callback = null;
        if (handler is not null)
        {
            callback = (_, _, change, column, width, descending) =>
            {
                EnterBindingCallback();
                try { handler(new(change, column, width, descending != 0)); }
                catch (Exception error) { CaptureBindingError(error); }
                finally { ExitBindingCallback(); }
            };
            gridCallbacks.EnsureCapacity(gridCallbacks.Count + 1);
        }
        SunfleckException.Check(Native.SetGridCallback(grid, callback, 0));
        if (callback is null) { gridCallbacks.Remove(grid); }
        else { gridCallbacks[grid] = callback; }
    }
}

public sealed partial class Node
{
    public void OnGridChanged(Action<GridChangedEvent>? handler) => App.SetGridCallback(Handle, handler);
    public void SetColumnHeader(uint column, string header) => SunfleckException.Check(Native.SetGridHeader(Handle, column, Sunfleck.App.Utf8(header)));
    public void SetColumnSize(uint column, string size) => App.CheckBindingResult(Native.SetGridSize(Handle, column, Sunfleck.App.Utf8(size)));
    public double ColumnWidth(uint column)
    {
        SunfleckException.Check(Native.GetGridWidth(Handle, column, out var width));
        return width;
    }
    public ulong[] SelectedItems()
    {
        uint count = 0;
        SunfleckException.Check(Native.GetGridSelection(Handle, null, ref count));
        var result = new ulong[count];
        SunfleckException.Check(Native.GetGridSelection(Handle, result, ref count));
        return result;
    }
    public void SetSelectedItems(params ulong[] items) => App.CheckBindingResult(Native.SetGridSelection(Handle, items, (uint)items.Length));
    public void SetGridSelectionUnit(GridSelectionUnit unit) => App.CheckBindingResult(Native.SetGridSelectionUnit(Handle, unit));
    public GridSelectionUnit GridSelectionUnit
    {
        get
        {
            SunfleckException.Check(Native.GetGridSelectionUnit(Handle, out var unit));
            return unit;
        }
    }
    public void SelectCell(ulong identity, uint column, bool extend = false)
        => App.CheckBindingResult(Native.SelectCell(Handle, identity, column, extend ? 1u : 0u));
    public void ClearCellSelection() => App.CheckBindingResult(Native.ClearCellSelection(Handle));
    public GridCellSelection CellSelection
    {
        get
        {
            SunfleckException.Check(Native.GetCellSelection(Handle, out var selection));
            return selection;
        }
    }
    public bool IsCellSelected(ulong identity, uint column)
    {
        SunfleckException.Check(Native.IsCellSelected(Handle, identity, column, out var selected));
        return selected != 0;
    }
    public ulong[] SelectedCellRows()
    {
        uint count = 0;
        SunfleckException.Check(Native.SelectedCellRows(Handle, null, ref count));
        var rows = new ulong[count];
        SunfleckException.Check(Native.SelectedCellRows(Handle, rows, ref count));
        return rows;
    }
    public void SetRowExpanded(ulong identity, bool expanded) => SunfleckException.Check(Native.SetGridExpanded(Handle, identity, expanded ? 1u : 0u));
    public void SetItemTemplate(string? label, string? xml) {
        if (xml is not null) { xml = Sunfleck.App.Utf8(xml); }
        App.CheckBindingResult(Native.SetItemTemplate(Handle,label is null ? null : Sunfleck.App.Utf8(label),
            xml,xml is null ? 0 : (nuint)System.Text.Encoding.UTF8.GetByteCount(xml)));
    }
    public void SetGridColumns(params DataGridColumn[] columns) {
        var native=columns.Select(c=>new Native.GridColumn { Path=Sunfleck.App.Utf8(c.Path), Header=Sunfleck.App.Utf8(c.Header), Width=c.Width, Editable=c.Editable ? 1u : 0u }).ToArray();
        SunfleckException.Check(Native.GridColumns(Handle,native,(uint)native.Length));
    }
    public void SetColumnWidth(uint column,double width) => App.CheckBindingResult(Native.GridWidth(Handle,column,width));
    public uint FrozenColumnCount
    {
        get
        {
            SunfleckException.Check(Native.GetFrozenColumnCount(Handle, out var count));
            return count;
        }
        set => SunfleckException.Check(Native.SetFrozenColumnCount(Handle, value));
    }
    public void SortColumn(uint column,bool descending=false) => App.CheckBindingResult(Native.SortColumn(Handle,column,descending ? 1u : 0u));
    public bool IsRowSelected(ulong identity)
    {
        SunfleckException.Check(Native.IsRowSelected(Handle, identity, out var selected));
        return selected != 0;
    }
    /// <summary>Begin editing a realized row and return its first writable template input.</summary>
    public Node BeginCellEdit(uint column)
    {
        App.CheckBindingResult(Native.BeginEdit(Handle, column, out var input));
        return new Node(App, input);
    }
    /// <summary>Find a writable input in the active cell by zero-based template order.</summary>
    public Node GetCellEditInput(uint index)
    {
        SunfleckException.Check(Native.GetCellEditInput(Handle, index, out var input));
        return new Node(App, input);
    }
    /// <summary>Commit or cancel the entire cell from any of its writable inputs.</summary>
    public void FinishCellEdit(bool commit) => App.CheckBindingResult(Native.FinishEdit(Handle,commit ? 1u : 0u));
    /// <summary>Commit or discard the pending fields of this realized grid row.</summary>
    public void FinishRowEdit(bool commit) => App.CheckBindingResult(Native.FinishRowEdit(Handle,commit ? 1u : 0u));
    public void SetItemsSource(PropertyModel? source)
    {
        if (source is not null) { App.CheckOwner(source.App); }
        SunfleckException.Check(Native.SetItemsSource(Handle, source?.Handle ?? 0));
    }
}

public sealed partial class PropertyModel
{
    private IReadOnlyList<string>? textSource;
    private bool needsCollectionReset;

    public void EnableTextCollection() => SunfleckException.Check(Native.EnableTextCollection(Handle));

    public void SetCollectionView(PropertyModel source, CollectionSort sort = CollectionSort.SourceOrder, string filter = "") {
        if (textSource is not null || observedRows is not null) { throw new InvalidOperationException("The model already observes a collection."); }
        App.CheckOwner(source.App);
        App.CheckBindingResult(Native.SetCollectionView(Handle,source.Handle,sort,Sunfleck.App.Utf8(filter)));
    }

    public void SetDecimalView(PropertyModel source, string path, CollectionSort sort = CollectionSort.Ascending, string filter = "")
    {
        if (textSource is not null || observedRows is not null)
        {
            throw new InvalidOperationException("The model already observes a collection.");
        }
        App.CheckOwner(source.App);
        App.CheckBindingResult(Native.SetDecimalView(Handle, source.Handle, Sunfleck.App.Utf8(path), sort, Sunfleck.App.Utf8(filter)));
    }

    public uint ItemCount {
        get {
            SunfleckException.Check(Native.CollectionSize(Handle, out var count));
            return count;
        }
    }
    public void SetGroupByLabel(bool enabled) => App.CheckBindingResult(Native.SetGroupByLabel(Handle,enabled ? 1u : 0u));
    public uint GroupCount {
        get {
            SunfleckException.Check(Native.CollectionGroupCount(Handle,out var count));
            return count;
        }
    }
    public (string Key, uint First, uint Count) GetGroup(uint index) {
        SunfleckException.Check(Native.CollectionGroup(Handle,index,out var key,out var first,out var count));
        return (Marshal.PtrToStringUTF8(key)!,first,count);
    }

    public (ulong Identity, string Text) GetItem(uint index) {
        SunfleckException.Check(Native.CollectionItem(Handle, index, out var identity, out var text));
        return (identity, Marshal.PtrToStringUTF8(text)!);
    }

    public void SpliceItems(uint index, uint removed, params string[] inserted) {
        if (textSource is not null || observedRows is not null) { throw new InvalidOperationException("Edit the observed collection directly."); }
        WriteItems(index, removed, inserted);
    }

    public PropertyModel? GetItemModel(uint index) {
        SunfleckException.Check(Native.CollectionItemModel(Handle,index,out var context));
        return context == 0 ? null : App.ResolveComponentModel(context);
    }

    public void SpliceModels(uint index, uint removed, params (string Label, PropertyModel? Context)[] items) {
        if (textSource is not null || observedRows is not null) { throw new InvalidOperationException("Edit the observed collection directly."); }
        var contexts = new nint[items.Length];
        var labels = new string[items.Length];
        for (int i = 0; i < items.Length; ++i) {
            var item = items[i];
            if (item.Context is not null) { App.CheckOwner(item.Context.App); }
            labels[i] = item.Label;
            contexts[i] = item.Context?.Handle ?? 0;
        }
        WriteItems(index,removed,labels,contexts);
    }

    private void WriteItems(uint index, uint removed, IReadOnlyList<string> inserted, nint[]? contexts = null) {
        var strings = new nint[inserted.Count];
        try {
            for (int i = 0; i < strings.Length; ++i) {
                strings[i] = Marshal.StringToCoTaskMemUTF8(Sunfleck.App.Utf8(inserted[i]));
            }
            App.CheckBindingResult(contexts is null ? Native.CollectionSplice(Handle, index, removed, strings, (uint)strings.Length)
                : Native.CollectionSpliceModels(Handle,index,removed,strings,contexts,(uint)strings.Length));
        } finally {
            foreach (var ptr in strings) { Marshal.FreeCoTaskMem(ptr); }
        }
    }

    public void MoveItems(uint index, uint count, uint destination) {
        if (textSource is not null || observedRows is not null) { throw new InvalidOperationException("Edit the observed collection directly."); }
        App.CheckBindingResult(Native.CollectionMove(Handle, index, count, destination));
    }

    // Source mutations and notifications belong to the UI thread.
    public void ObserveTextCollection(IReadOnlyList<string> source) {
        if (observedRows is not null)
        {
            throw new InvalidOperationException("This adapter already observes an entity collection.");
        }
        if (source is not INotifyCollectionChanged observable) {
            throw new ArgumentException("Source must implement INotifyCollectionChanged.", nameof(source));
        }
        EnableTextCollection();
        if (ReferenceEquals(source, textSource) && !needsCollectionReset) { return; }
        BeginUpdate();
        try {
            WriteItems(0, ItemCount, source);
            DetachTextCollection();
            textSource = source;
            needsCollectionReset = false;
            observable.CollectionChanged += TextCollectionChanged;
        } finally {
            // Publish the new contents only after their source is connected.
            EndUpdate();
        }
    }

    private void DetachTextCollection() {
        if (textSource is INotifyCollectionChanged observable) { observable.CollectionChanged -= TextCollectionChanged; }
        textSource = null;
    }

    private void TextCollectionChanged(object? sender, NotifyCollectionChangedEventArgs change) {
        if (textSource is null) { return; }
        try {
            var added = change.NewItems;
            var removed = change.OldItems;
            if (!needsCollectionReset) {
                switch (change.Action) {
                    case NotifyCollectionChangedAction.Add when change.NewStartingIndex >= 0 && added is not null:
                        WriteItems((uint)change.NewStartingIndex, 0, added.Cast<string>().ToArray());
                        return;
                    case NotifyCollectionChangedAction.Remove when change.OldStartingIndex >= 0 && removed is not null:
                        WriteItems((uint)change.OldStartingIndex, (uint)removed.Count, Array.Empty<string>());
                        return;
                    case NotifyCollectionChangedAction.Replace when change.NewStartingIndex >= 0 && change.NewStartingIndex == change.OldStartingIndex && added is not null && removed is not null:
                        WriteItems((uint)change.NewStartingIndex, (uint)removed.Count, added.Cast<string>().ToArray());
                        return;
                    case NotifyCollectionChangedAction.Move when change.OldStartingIndex >= 0 && change.NewStartingIndex >= 0 && removed is not null:
                        App.CheckBindingResult(Native.CollectionMove(Handle, (uint)change.OldStartingIndex, (uint)removed.Count, (uint)change.NewStartingIndex));
                        return;
                }
            }
            WriteItems(0, ItemCount, textSource);
            needsCollectionReset = false;
        } catch {
            needsCollectionReset = true;
            throw;
        }
    }
}
