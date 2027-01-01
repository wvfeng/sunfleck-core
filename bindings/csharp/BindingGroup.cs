using System.ComponentModel;
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;

namespace Sunfleck;

internal static partial class Native
{
    [DllImport(Library, EntryPoint = "ui_node_set_binding_group", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result SetBindingGroup(nint node, [MarshalAs(UnmanagedType.LPUTF8Str)] string? name);
    [DllImport(Library, EntryPoint = "ui_node_get_binding_group", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result GetBindingGroup(nint node, out nint name);
    [DllImport(Library, EntryPoint = "ui_node_group_member", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result GroupMember(nint root, uint index, out nint member, out PropertyTarget target,
        out nint source, out nint path, out int pending);
    internal enum GroupAction { Begin, Validate, Update, Commit, Cancel }
    internal enum GroupPhase { Beginning, Validating, Updated, Committing, Cancelling, Write, Rollback, Restore }
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)]
    internal delegate Result GroupHandler(nint context, nint root, GroupPhase phase, nint model, nint path);
    [DllImport(Library, EntryPoint = "ui_binding_group_execute", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result ExecuteGroup(nint root, GroupAction action, GroupHandler handler, nint context);
    [DllImport(Library, EntryPoint = "ui_app_set_grid_edit_adapter", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result SetGridEditAdapter(nint app, nint handler, nint context);
    [DllImport(Library, EntryPoint = "ui_binding_group_is_dirty", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result IsGroupDirty(nint root, out int dirty);
    [DllImport(Library, EntryPoint = "ui_binding_group_get_error", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result GetGroupError(nint root, out nint message);
    [DllImport(Library, EntryPoint = "ui_binding_group_set_error", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result SetGroupError(nint root, [MarshalAs(UnmanagedType.LPUTF8Str)] string message);
}

public sealed partial class App
{
    internal readonly Dictionary<ulong, BindingGroup> bindingGroups = [];
    internal PropertyModel? GroupModel(nint pointer) => propertyModels.GetValueOrDefault(pointer);

    // Command dispatch and keyboard editing can start a transaction entirely in
    // native code. Retain the actual CLR values until it commits or rolls back.
    private BindingGroup? gridEdit;
    private unsafe void InstallGridEditAdapter()
    {
        var handler = (nint)(delegate* unmanaged[Cdecl]<nint, nint, Native.GroupPhase, nint, nint, Result>)&GridEditPhase;
        SunfleckException.Check(Native.SetGridEditAdapter(Handle, handler, GCHandle.ToIntPtr(lifetime)));
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static Result GridEditPhase(nint context, nint root, Native.GroupPhase phase, nint model, nint path)
    {
        var app = (App)GCHandle.FromIntPtr(context).Target!;
        try
        {
            if (phase == Native.GroupPhase.Beginning)
            {
                if (app.CaptureProposal is not null) { return Result.InvalidState; }
                var group = new BindingGroup();
                app.CaptureProposal = group.Capture;
                app.gridEdit = group;
                return Result.Ok;
            }
            if (app.gridEdit is not { } edit) { return Result.InvalidState; }
            if (phase is Native.GroupPhase.Committing or Native.GroupPhase.Cancelling)
            {
                app.gridEdit = null;
                app.CaptureProposal = null;
                return Result.Ok;
            }
            return edit.HandlePhase(app, 0, phase, model, path);
        }
        catch (Exception error)
        {
            app.CaptureBindingError(error);
            return Result.InvalidState;
        }
    }
}

public sealed partial class Node
{
    public BindingGroup? BindingGroup
    {
        get
        {
            App.CheckBindingResult(Native.GetBindingGroup(Handle, out var ptr));
            var name = Marshal.PtrToStringUTF8(ptr);
            if (App.bindingGroups.TryGetValue(DebugId, out var group))
            {
                if (group.Name == name) { return group; }
                group.Detach();
                App.bindingGroups.Remove(DebugId);
            }
            if (name is null) { return null; }
            group = new BindingGroup { Name = name, Owner = this };
            App.bindingGroups.Add(DebugId, group);
            return group;
        }
        set
        {
            if (ReferenceEquals(value, BindingGroup)) { return; }
            if (value?.Owner is not null) { throw new InvalidOperationException("The binding group already has an owner."); }
            App.CheckBindingResult(Native.SetBindingGroup(Handle, value is null ? null : App.Utf8(value.Name)));
            if (App.bindingGroups.Remove(DebugId, out var previous)) { previous.Detach(); }
            if (value is not null)
            {
                value.Owner = this;
                App.bindingGroups.Add(DebugId, value);
            }
        }
    }
}

public abstract partial class FrameworkElement
{
    public BindingGroup? BindingGroup { get => Node.BindingGroup; set => Node.BindingGroup = value; }
}

public sealed partial class PropertyModel
{
    internal object GroupItem => sourceInstance ?? RowObject ?? this;
    internal object? ReadGroupValue(string path) => entries[path].Read();
    internal ulong GroupReceiverRevision(string path) => entries[path].Revision;

    internal void WriteGroupValue(string path, object? value)
    {
        var write = entries[path].Write ?? throw new InvalidOperationException($"'{path}' is read-only.");
        write(value!);
        ++App.BindingWrites;
    }
}

/// <summary>Validate typed proposals together before writing any default-trigger two-way binding in this scope.</summary>
public sealed class BindingGroup
{
    private readonly record struct Field(PropertyModel Model, string Path)
    {
        private readonly ulong revision = Model.GroupReceiverRevision(Path);
        internal object Item => Model.GroupItem;
        internal object? Read() => Model.ReadGroupValue(Path);
        internal void Write(object? value) => Model.WriteGroupValue(Path, value);
    }
    private readonly List<string> errors = [];
    // CLR objects (including nullable values and custom conversions) cannot
    // always be round-tripped via their formatted native text projection.
    private readonly Dictionary<Field, object?> originals = [];
    private readonly Dictionary<Field, object?> previous = [];
    private readonly Dictionary<Field, object?> proposals = [];
    private readonly List<IEditableObject> editing = [];
    private bool inEdit;
    private bool busy;
    internal Node? Owner { get; set; }
    public string Name { get; init; } = "";
    public bool IsDirty
    {
        get
        {
            if (Owner is not { } root) { return false; }
            root.App.CheckBindingResult(Native.IsGroupDirty(root.Handle, out var dirty));
            return dirty != 0;
        }
    }
    public bool HasValidationError => errors.Count != 0;
    public IReadOnlyList<string> ValidationErrors => errors;
    /// <summary>Return null for a valid group, or a message describing the rejected proposal.</summary>
    public IList<Func<BindingGroup, string?>> ValidationRules { get; } = new List<Func<BindingGroup, string?>>();
    public IReadOnlyList<object> Items => Fields().Select(f => f.Item).Distinct(ReferenceEqualityComparer.Instance).ToArray();

    private IEnumerable<Field> Fields()
    {
        if (Owner is not { } root) { yield break; }
        for (uint i = 0; ; ++i)
        {
            root.App.CheckBindingResult(Native.GroupMember(root.Handle, i, out var node, out _,
                out var model, out var path, out _));
            if (node == 0) { yield break; }
            if (root.App.GroupModel(model) is { } adapter)
            {
                yield return new Field(adapter, Marshal.PtrToStringUTF8(path)!);
            }
        }
    }

    public bool TryGetValue(object item, string propertyName, out object? value)
    {
        foreach (var field in Fields())
        {
            if (ReferenceEquals(field.Item, item) && field.Path == propertyName)
            {
                if (!proposals.TryGetValue(field, out value)) { value = field.Read(); }
                return true;
            }
        }
        value = null;
        return false;
    }

    public object? GetValue(object item, string propertyName) => TryGetValue(item, propertyName, out var value)
        ? value : throw new KeyNotFoundException($"'{propertyName}' is not a source in this binding group.");

    public void BeginEdit() => Run(Native.GroupAction.Begin);
    public bool ValidateWithoutUpdate() => Run(Native.GroupAction.Validate);
    public bool UpdateSources() => Run(Native.GroupAction.Update);
    public bool CommitEdit() => Run(Native.GroupAction.Commit);
    public void CancelEdit() => Run(Native.GroupAction.Cancel);

    private void Enlist()
    {
        foreach (var item in Items.OfType<IEditableObject>())
        {
            if (editing.Contains(item, ReferenceEqualityComparer.Instance)) { continue; }
            item.BeginEdit();
            editing.Add(item);
        }
    }

    internal void Capture(PropertyModel model, string path, object? value)
    {
        var field = new Field(model, path);
        if (proposals.TryGetValue(field, out var first) && !Equals(first, value))
        {
            errors.Add($"Conflicting values for '{path}'.");
        }
        proposals[field] = value;
    }

    private Result OnPhase(nint context, nint root, Native.GroupPhase phase, nint model, nint path)
        => HandlePhase(Owner!.App, root, phase, model, path);

    internal Result HandlePhase(App app, nint root, Native.GroupPhase phase, nint model, nint path)
    {
        app.EnterBindingCallback();
        try
        {
            switch (phase)
            {
                case Native.GroupPhase.Beginning:
                    Enlist();
                    break;
                case Native.GroupPhase.Validating:
                    // A setter may change later proposals, including when it
                    // throws. Snapshot every CLR value before the first write
                    // for explicit groups as well as implicit transactions.
                    foreach (var field in proposals.Keys) { previous.Add(field, field.Read()); }
                    foreach (var rule in ValidationRules)
                    {
                        if (rule(this) is { Length: > 0 } message) { errors.Add(message); }
                    }
                    break;
                case Native.GroupPhase.Updated:
                    foreach (var field in proposals.Keys)
                    {
                        if (field.Item is INotifyDataErrorInfo { HasErrors: true } source)
                        {
                            foreach (var error in source.GetErrors(field.Path)?.Cast<object?>() ?? [])
                            {
                                errors.Add(error?.ToString() ?? $"Invalid value for '{field.Path}'.");
                            }
                        }
                    }
                    break;
                case Native.GroupPhase.Committing:
                    foreach (var item in editing) { item.EndEdit(); }
                    break;
                case Native.GroupPhase.Cancelling:
                    foreach (var item in editing) { item.CancelEdit(); }
                    break;
                default:
                    var target = new Field(app.ResolveComponentModel(model), Marshal.PtrToStringUTF8(path)!);
                    if (phase == Native.GroupPhase.Write)
                    {
                        if (proposals.TryGetValue(target, out var value))
                        {
                            var old = target.Read();
                            if (!Equals(old, value))
                            {
                                target.Write(value);
                            }
                        }
                    }
                    else if (phase == Native.GroupPhase.Rollback && previous.TryGetValue(target, out var old))
                    {
                        if (!Equals(target.Read(), old)) { target.Write(old); }
                    }
                    else if (phase == Native.GroupPhase.Restore && target.Item is not IEditableObject &&
                        originals.TryGetValue(target, out var original))
                    {
                        target.Write(original);
                    }
                    return Result.Ok;
            }
            if (errors.Count == 0) { return Result.Ok; }
            if (root != 0) { Native.SetGroupError(root, string.Join(Environment.NewLine, errors)); }
            return Result.InvalidArgument;
        }
        catch (Exception error)
        {
            errors.Add(error.GetBaseException().Message);
            if (root != 0) { Native.SetGroupError(root, string.Join(Environment.NewLine, errors)); }
            else { app.CaptureBindingError(error); }
            return Result.InvalidState;
        }
        finally { app.ExitBindingCallback(); }
    }

    private bool Run(Native.GroupAction action)
    {
        var root = Owner ?? throw new InvalidOperationException("The binding group is not attached.");
        if (busy || root.App.CaptureProposal is not null)
        {
            throw new InvalidOperationException("A binding group operation is already in progress.");
        }
        busy = true;
        errors.Clear();
        try
        {
            if (inEdit && action is Native.GroupAction.Commit or Native.GroupAction.Update) { Enlist(); }
            root.App.CaptureProposal = Capture;
            var status = Native.ExecuteGroup(root.Handle, action, OnPhase, 0);
            root.App.CheckBindingResult(Result.Ok);
            if (status != Result.Ok)
            {
                SunfleckException.Check(Native.GetGroupError(root.Handle, out var message));
                var detail = Marshal.PtrToStringUTF8(message) ?? status.ToString();
                if (errors.Count == 0 || detail.Contains("rollback failed", StringComparison.Ordinal)) { errors.Add(detail); }
                if (action is Native.GroupAction.Begin or Native.GroupAction.Cancel)
                {
                    throw new SunfleckException(status, detail);
                }
                return false;
            }
            if (action == Native.GroupAction.Begin) { inEdit = true; }
            if (action == Native.GroupAction.Update && inEdit)
            {
                foreach (var (field, old) in previous)
                {
                    // Snapshotting a sibling for rollback does not, by itself,
                    // make that field part of a later CancelEdit.
                    if (!Equals(old, proposals[field])) { originals.TryAdd(field, old); }
                }
            }
            if (action is Native.GroupAction.Cancel or Native.GroupAction.Commit) { FinishEdit(); }
            return true;
        }
        catch (Exception error) when (action is not (Native.GroupAction.Begin or Native.GroupAction.Cancel))
        {
            errors.Add(error.GetBaseException().Message);
            return false;
        }
        finally
        {
            root.App.CaptureProposal = null;
            proposals.Clear();
            previous.Clear();
            busy = false;
        }
    }

    private void FinishEdit()
    {
        originals.Clear();
        editing.Clear();
        inEdit = false;
    }

    internal void Detach()
    {
        FinishEdit();
        Owner = null;
    }
}
