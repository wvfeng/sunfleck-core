using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;

namespace Sunfleck;

/// <summary>App-local event identity. Repeated registration of the same name returns the same event.</summary>
public readonly record struct RoutedEvent(ulong Id);

/// <summary>The sender is the current listener. Source remains the node that raised the event.</summary>
public sealed class RoutedEventArgs : EventArgs
{
    internal RoutedEventArgs(RoutedEvent routedEvent, Node source, EventPhase phase, object? value, bool handled)
    {
        RoutedEvent = routedEvent;
        Source = source;
        Phase = phase;
        Value = value;
        Handled = handled;
    }

    public RoutedEvent RoutedEvent { get; }
    public Node Source { get; }
    public EventPhase Phase { get; }
    public object? Value { get; }
    /// <summary>Once handled, only listeners registered with handledEventsToo are notified.</summary>
    public bool Handled { get; set; }
}

public sealed partial class Node
{
    public IDisposable AddHandler(RoutedEvent routedEvent, EventPhase phase, Action<Node, RoutedEventArgs> handler,
        bool handledEventsToo = false) => App.SubscribeRouted(this, default, routedEvent, phase, handler, handledEventsToo);

    public IDisposable AddHandler(RoutedEvent routedEvent, Action<Node, RoutedEventArgs> handler,
        bool handledEventsToo = false) => AddHandler(routedEvent, EventPhase.Bubble, handler, handledEventsToo);

    /// <summary>Route a component-compatible value synchronously. Returns the final handled state.</summary>
    public unsafe bool RaiseEvent(RoutedEvent routedEvent, object? value = null)
    {
        var source = Handle;
        if (value is Command command) { App.CheckOwner(command.App); }
        if (value is PropertyModel model) { App.CheckOwner(model.App); }
        using (var encoded = value is null ? null : new ComponentValues(value, value.GetType()))
        {
            var payload = encoded?.Value ?? default;
            App.CheckBindingResult(Native.RaiseRoutedEvent(source, routedEvent.Id,
                encoded is null ? null : &payload, out var handled));
            return handled != 0;
        }
    }
}

public abstract partial class FrameworkElement
{
    /// <summary>Enable routing after normal local subscriptions for this declared component event.</summary>
    public RoutedEvent GetRoutedEvent(string name)
    {
        SunfleckException.Check(Native.ComponentRoutedEvent(Handle, App.Utf8(name), out var id));
        return new(id);
    }

    public IDisposable AddHandler(RoutedEvent routedEvent, EventPhase phase, Action<Node, RoutedEventArgs> handler,
        bool handledEventsToo = false) => Node.AddHandler(routedEvent, phase, handler, handledEventsToo);

    public IDisposable AddHandler(RoutedEvent routedEvent, Action<Node, RoutedEventArgs> handler,
        bool handledEventsToo = false) => Node.AddHandler(routedEvent, handler, handledEventsToo);

    public bool RaiseEvent(RoutedEvent routedEvent, object? value = null) => Node.RaiseEvent(routedEvent, value);
}

public sealed partial class App
{
    private readonly HashSet<RoutedSubscription> routedSubscriptions = [];

    public RoutedEvent RegisterRoutedEvent(string name)
    {
        SunfleckException.Check(Native.RegisterRoutedEvent(Handle, Utf8(name), out var id));
        return new(id);
    }

    /// <summary>Runs before instance handlers on each node of the specified built-in kind.</summary>
    public IDisposable RegisterClassHandler(NodeKind kind, RoutedEvent routedEvent, EventPhase phase,
        Action<Node, RoutedEventArgs> handler, bool handledEventsToo = false)
        => SubscribeRouted(null, kind, routedEvent, phase, handler, handledEventsToo);

    internal unsafe IDisposable SubscribeRouted(Node? node, NodeKind kind, RoutedEvent routedEvent,
        EventPhase phase, Action<Node, RoutedEventArgs> handler, bool handledEventsToo)
    {
        ArgumentNullException.ThrowIfNull(handler);
        var app = Handle;
        var target = node?.Handle ?? 0;
        var subscription = new RoutedSubscription(this, target, node?.DebugId ?? 0, handler);
        var callback = (nint)(delegate* unmanaged[Cdecl]<nint, Native.RoutedArgs*, nint, int>)&DispatchRoutedEvent;
        var include = handledEventsToo ? 1u : 0u;
        routedSubscriptions.Add(subscription);
        try
        {
            subscription.Context = GCHandle.Alloc(subscription);
            var context = GCHandle.ToIntPtr(subscription.Context);
            var result = node is null
                ? Native.RegisterClassHandler(app, kind, routedEvent.Id, phase, include, callback, context, out subscription.Token)
                : Native.NodeAddHandler(target, routedEvent.Id, phase, include, callback, context, out subscription.Token);
            SunfleckException.Check(result);
            return subscription;
        }
        catch
        {
            subscription.Dispose();
            throw;
        }
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static unsafe int DispatchRoutedEvent(nint sender, Native.RoutedArgs* args, nint context)
        => ((RoutedSubscription)GCHandle.FromIntPtr(context).Target!).Invoke(sender, *args);

    private sealed class RoutedSubscription(App app, nint target, ulong id, Action<Node, RoutedEventArgs> handler)
        : IDisposable
    {
        private App? owner = app;
        private Action<Node, RoutedEventArgs>? callback = handler;
        internal GCHandle Context;
        internal nint Token;

        internal unsafe int Invoke(nint sender, Native.RoutedArgs args)
        {
            // Keep this invocation alive even if the listener disposes itself.
            var current = owner;
            var invoke = callback;
            if (current is null || invoke is null) { return 0; }
            current.EnterBindingCallback();
            try
            {
                var value = args.Value is null ? null : ComponentValues.Decode(*args.Value, null, current);
                var e = new RoutedEventArgs(new(args.Event), new Node(current, args.Source), args.Phase, value, args.Handled != 0);
                invoke(new Node(current, sender), e);
                return e.Handled ? 1 : 0;
            }
            catch (Exception error)
            {
                current.CaptureBindingError(error);
                return 1;
            }
            finally { current.ExitBindingCallback(); }
        }

        internal bool IsRetired(nint nativeApp) => target != 0 &&
            (Native.FindDebugNode(nativeApp, id, out var current) != Result.Ok || target != current);

        public void Dispose()
        {
            var current = owner;
            if (current is null) { return; }
            if (Token != 0)
            {
                current.CheckThread();
                SunfleckException.Check(Native.DestroyRoutedSubscription(Token));
                Token = 0;
            }
            if (Context.IsAllocated) { Context.Free(); }
            current.routedSubscriptions.Remove(this);
            callback = null;
            owner = null;
        }
    }
}

internal static unsafe partial class Native
{
    [StructLayout(LayoutKind.Sequential)]
    internal struct RoutedArgs
    {
        internal nint Source;
        internal ulong Event;
        internal EventPhase Phase;
        internal uint Handled;
        internal PropertyValue* Value;
    }

    [DllImport(Library, EntryPoint = "ui_app_register_routed_event", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result RegisterRoutedEvent(nint app, [MarshalAs(UnmanagedType.LPUTF8Str)] string name, out ulong id);
    [DllImport(Library, EntryPoint = "ui_component_get_routed_event", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result ComponentRoutedEvent(nint component, [MarshalAs(UnmanagedType.LPUTF8Str)] string name, out ulong id);
    [DllImport(Library, EntryPoint = "ui_node_add_handler", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result NodeAddHandler(nint node, ulong id, EventPhase phase, uint handledEventsToo,
        nint handler, nint context, out nint token);
    [DllImport(Library, EntryPoint = "ui_app_register_class_handler", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result RegisterClassHandler(nint app, NodeKind kind, ulong id, EventPhase phase, uint handledEventsToo,
        nint handler, nint context, out nint token);
    [DllImport(Library, EntryPoint = "ui_routed_subscription_destroy", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result DestroyRoutedSubscription(nint token);
    [DllImport(Library, EntryPoint = "ui_node_raise_event", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result RaiseRoutedEvent(nint node, ulong id, PropertyValue* value, out uint handled);
}
