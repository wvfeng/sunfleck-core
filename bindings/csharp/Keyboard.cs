using System.Runtime.InteropServices;

namespace Sunfleck;

/// <summary>Named keys. Letters and digits use their uppercase ASCII value.</summary>
public enum InputKey : uint
{
    Backspace = 8, Tab = 9, Enter = 13, Escape = 27, Space = 32,
    Left = 128, Right, Up, Down, Home, End, Delete, Insert, PageUp, PageDown
}

public enum FocusAction { Gained, Lost }

public readonly record struct KeyEvent(uint Key, KeyModifiers Modifiers, bool IsRepeat, EventPhase Phase)
{
    public bool Is(InputKey key) => Key == (uint)key;
    public bool Is(FunctionKey key) => Key == (uint)key;
    public bool Is(char key) => Key == char.ToUpperInvariant(key);
}

internal static unsafe partial class Native
{
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)]
    internal delegate int KeyHandler(nint sender, nint source, EventPhase phase, uint key,
                                     KeyModifiers modifiers, uint repeat, nint context);
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)]
    internal delegate int FocusHandler(nint sender, nint source, FocusAction action, EventPhase phase,
                                       nint other, nint context);
    [DllImport(Library, EntryPoint = "ui_node_set_key_handler", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result SetKeyHandler(nint node, EventPhase phase, KeyHandler? handler, nint context);
    [DllImport(Library, EntryPoint = "ui_node_set_focus_handler", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result SetFocusHandler(nint node, FocusAction action, EventPhase phase, FocusHandler? handler, nint context);
    [DllImport(Library, EntryPoint = "ui_node_has_focus", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result NodeHasFocus(nint node, out uint focused);
    [DllImport(Library, EntryPoint = "ui_host_key_down", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result HostKeyDown(nint app, uint key, KeyModifiers modifiers, uint repeat, out uint handled);
}

public sealed partial class Node
{
    public bool HasFocus
    {
        get
        {
            SunfleckException.Check(Native.NodeHasFocus(Handle, out var focused));
            return focused != 0;
        }
    }

    /// <summary>Return true to consume the key. Pass null to detach the handler.</summary>
    public void SetKeyHandler(EventPhase phase, Func<Node, Node, KeyEvent, bool>? handler)
        => App.SetKeyHandler(Handle, phase, handler);

    /// <summary>Arguments are sender, source and the other endpoint, which may be null.
    /// Returning true stops propagation of this notification.</summary>
    public void SetFocusHandler(FocusAction action, EventPhase phase, Func<Node, Node, Node?, bool>? handler)
        => App.SetFocusHandler(Handle, action, phase, handler);
}

public sealed partial class App
{
    private readonly Dictionary<(nint Node, EventPhase Phase), (ulong Id, Native.KeyHandler Callback)> keyHandlers = [];
    private readonly Dictionary<(nint Node, FocusAction Action, EventPhase Phase), (ulong Id, Native.FocusHandler Callback)> focusHandlers = [];

    internal void SetKeyHandler(nint node, EventPhase phase, Func<Node, Node, KeyEvent, bool>? handler)
    {
        Native.KeyHandler? callback = handler is null ? null : (sender, source, route, key, modifiers, repeat, _) =>
        {
            ++callbackDepth;
            try
            {
                return handler(new Node(this, sender), new Node(this, source),
                    new KeyEvent(key, modifiers, repeat != 0, route)) ? 1 : 0;
            }
            catch (Exception error) { CaptureBindingError(error); return 1; }
            finally { --callbackDepth; }
        };
        SunfleckException.Check(Native.DebugId(node, out var id));
        keyHandlers.EnsureCapacity(keyHandlers.Count + 1);
        SunfleckException.Check(Native.SetKeyHandler(node, phase, callback, 0));
        if (callback is null) { keyHandlers.Remove((node, phase)); }
        else { keyHandlers[(node, phase)] = (id, callback); }
    }

    internal void SetFocusHandler(nint node, FocusAction action, EventPhase phase, Func<Node, Node, Node?, bool>? handler)
    {
        Native.FocusHandler? callback = handler is null ? null : (sender, source, _, _, other, _) =>
        {
            ++callbackDepth;
            try
            {
                return handler(new Node(this, sender), new Node(this, source),
                    other == 0 ? null : new Node(this, other)) ? 1 : 0;
            }
            catch (Exception error) { CaptureBindingError(error); return 1; }
            finally { --callbackDepth; }
        };
        SunfleckException.Check(Native.DebugId(node, out var id));
        focusHandlers.EnsureCapacity(focusHandlers.Count + 1);
        SunfleckException.Check(Native.SetFocusHandler(node, action, phase, callback, 0));
        if (callback is null) { focusHandlers.Remove((node, action, phase)); }
        else { focusHandlers[(node, action, phase)] = (id, callback); }
    }
}
