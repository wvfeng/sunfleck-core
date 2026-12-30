using System.Runtime.InteropServices;

namespace Sunfleck;

public enum ChoiceMode { FreeText, Restricted }

/// <summary>A text editor with an independently filtered view of a collection.
/// Keep the source model alive while the control is in use.</summary>
public sealed class EditableChoice
{
    public EditableChoice(App app, PropertyModel source, ChoiceMode mode = ChoiceMode.Restricted)
    {
        ArgumentNullException.ThrowIfNull(app);
        ArgumentNullException.ThrowIfNull(source);
        app.CheckOwner(source.App);
        SunfleckException.Check(Native.CreateChoice(app.Handle, source.Handle, mode, out var root));
        Root = new Node(app, root);
        var state = State;
        Editor = new Node(app, state.Editor);
        Popup = new Node(app, state.Popup);
        List = new Node(app, state.List);
    }

    public Node Root { get; }
    public Node Editor { get; }
    public Node Popup { get; }
    public Node List { get; }
    public string Text => Marshal.PtrToStringUTF8(State.Text)!;
    public ulong SelectedIdentity => State.SelectedIdentity;
    public PropertyModel? SelectedModel => Root.App.GroupModel(State.SelectedModel);
    public ulong HighlightedIdentity => State.HighlightedIdentity;
    public uint CandidateCount => State.CandidateCount;
    public bool IsOpen => State.Open != 0;
    public bool HasError => State.Invalid != 0;

    private Native.ChoiceState State
    {
        get
        {
            SunfleckException.Check(Native.GetChoiceState(Root.Handle, out var state));
            return state;
        }
    }

    public void Query(string draft) => SunfleckException.Check(Native.QueryChoice(Root.Handle, App.Utf8(draft)));
    public void Select(ulong identity) => SunfleckException.Check(Native.SelectChoice(Root.Handle, identity));
    public void Cancel() => SunfleckException.Check(Native.FinishChoice(Root.Handle, 0));
    public bool TryCommit()
    {
        var result = Native.FinishChoice(Root.Handle, 1);
        if (result == Result.InvalidArgument)
        {
            return false;
        }
        SunfleckException.Check(result);
        return true;
    }
}

internal static unsafe partial class Native
{
    [StructLayout(LayoutKind.Sequential)]
    internal struct ChoiceState
    {
        public nint Editor, Popup, List, SelectedModel, Text;
        public ulong SelectedIdentity, HighlightedIdentity;
        public uint CandidateCount, Open, Invalid;
    }

    [DllImport(Library, EntryPoint = "ui_editable_choice_create", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result CreateChoice(nint app, nint source, ChoiceMode mode, out nint root);
    [DllImport(Library, EntryPoint = "ui_editable_choice_get_state", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result GetChoiceState(nint root, out ChoiceState state);
    [DllImport(Library, EntryPoint = "ui_editable_choice_query", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result QueryChoice(nint root, [MarshalAs(UnmanagedType.LPUTF8Str)] string draft);
    [DllImport(Library, EntryPoint = "ui_editable_choice_select", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result SelectChoice(nint root, ulong identity);
    [DllImport(Library, EntryPoint = "ui_editable_choice_finish", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result FinishChoice(nint root, uint commit);
}
