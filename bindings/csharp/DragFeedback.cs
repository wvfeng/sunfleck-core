using System.Runtime.InteropServices;

namespace Sunfleck;

public enum DragAction { Enter, Move, Leave, Drop }

[Flags]
public enum DropEffect : uint { None = 0, Copy = 1, Move = 2, Link = 4 }

/// <summary>Positions use client device pixels. Only Drop contains the payload.</summary>
public readonly record struct DragEvent(DragAction Action, DropKind Kind, int X, int Y,
    DropEffect AllowedEffects, DropData? Data);

public sealed partial class Node
{
    /// <summary>Return one allowed effect, or None to reject. Pass null to unsubscribe.</summary>
    public void SetDragFeedbackHandler(DropKind kinds, Func<Node, DragEvent, DropEffect>? handler)
        => App.SetDragFeedbackHandler(this, kinds, handler);
}

public sealed partial class App
{
    private readonly Dictionary<nint, (ulong Id, Native.DragFeedbackCallback Callback)> dragFeedbackHandlers = [];

    internal unsafe void SetDragFeedbackHandler(Node node, DropKind kinds, Func<Node, DragEvent, DropEffect>? handler)
    {
        var handle = node.Handle;
        var id = node.DebugId;
        Native.DragFeedbackCallback? callback = null;
        if (handler is not null)
        {
            callback = (_, action, kind, x, y, allowed, data, _) =>
            {
                EnterBindingCallback();
                try
                {
                    var value = new DragEvent(action, kind, x, y, allowed, data == null ? null : data->Copy());
                    // Leave can be raised while a virtualized row is being
                    // retired. No native lookup is needed for this subscription.
                    return handler(node, value);
                }
                catch (Exception error)
                {
                    CaptureBindingError(error);
                    return DropEffect.None;
                }
                finally
                {
                    ExitBindingCallback();
                }
            };
            dragFeedbackHandlers.EnsureCapacity(dragFeedbackHandlers.Count + 1);
        }
        SunfleckException.Check(Native.SetDragFeedbackHandler(handle, kinds, callback, 0));
        if (callback is null)
        {
            dragFeedbackHandlers.Remove(handle);
        }
        else
        {
            dragFeedbackHandlers[handle] = (id, callback);
        }
        // Unsubscribing can dispatch Leave to the previous handler. Keep the
        // new callback rooted before propagating an exception from that event.
        CheckBindingResult(Result.Ok);
    }
}

public sealed partial class HostedSurface
{
    /// <summary>Send Enter, zero or more Move events, then Drop with data or Leave.</summary>
    public unsafe DropEffect Drag(DragAction action, int x, int y, DropKind kind = 0,
        DropEffect allowedEffects = DropEffect.Copy, DropData? data = null)
    {
        if (data is not null && kind == 0)
        {
            kind = data.Kind;
        }
        var effect = DropEffect.None;
        Result Send(Native.DropPayload* payload) =>
            Native.HostDrag(app.Handle, action, x, y, kind, allowedEffects, payload, out effect);
        app.CheckBindingResult(data is null ? Send(null) : Native.DropPayload.Send(app, data, Send));
        return effect;
    }
}

internal static unsafe partial class Native
{
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)]
    internal delegate DropEffect DragFeedbackCallback(nint target, DragAction action, DropKind kind, int x, int y,
        DropEffect allowedEffects, DropPayload* payload, nint context);

    [DllImport(Library, EntryPoint = "ui_node_set_drag_feedback_handler", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result SetDragFeedbackHandler(nint node, DropKind kinds, DragFeedbackCallback? callback, nint context);
    [DllImport(Library, EntryPoint = "ui_host_drag", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result HostDrag(nint app, DragAction action, int x, int y, DropKind kind,
        DropEffect allowedEffects, DropPayload* data, out DropEffect effect);
}
