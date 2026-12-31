using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;

namespace Sunfleck;

/// <summary>App-scoped extension property. An additional owner reuses this identity.</summary>
public readonly record struct RegisteredProperty<T>
{
    internal RegisteredProperty(ulong id) => Id = id;
    public ulong Id { get; }
    public static implicit operator RegisteredProperty(RegisteredProperty<T> property) => new(property.Id);
}

/// <summary>Coercion runs before validation. Changed receives the old and new effective values.</summary>
public sealed record PropertyMetadata<T>(T DefaultValue,
    PropertyEffects Effects = PropertyEffects.Bindable | PropertyEffects.TwoWay,
    PropertyBindingMode DefaultMode = PropertyBindingMode.OneWay,
    Func<Node, T, bool>? Validate = null,
    Func<Node, T, T>? Coerce = null,
    Action<Node, T, T>? Changed = null);

public abstract partial class FrameworkElement
{
    public T GetValue<T>(RegisteredProperty<T> property) => Node.GetProperty(property);
    public void SetValue<T>(RegisteredProperty<T> property, T value) => Node.SetProperty(property, value);
    public void ClearValue<T>(RegisteredProperty<T> property) => Node.ClearProperty(property);
}

public sealed partial class Node
{
    public T GetProperty<T>(RegisteredProperty<T> property)
    {
        App.CheckBindingResult(Native.GetRegisteredProperty(Handle, property.Id, out var value));
        return (T)ComponentValues.Decode(value, typeof(T), App)!;
    }

    public T GetBaseProperty<T>(RegisteredProperty<T> property)
    {
        App.CheckBindingResult(Native.GetRegisteredBaseProperty(Handle, property.Id, out var value));
        return (T)ComponentValues.Decode(value, typeof(T), App)!;
    }

    public void SetProperty<T>(RegisteredProperty<T> property, T value)
        => SetProperty((RegisteredProperty)property, value);
}

public sealed partial class App
{
    private const string BuiltinPropertyNamespace = "urn:sunfleck:v1";
    private readonly List<GCHandle> propertyCallbacks = [];

    public RegisteredProperty<T> RegisterProperty<T>(NodeKind owner, string name, PropertyMetadata<T> metadata)
        => RegisterProperty(owner.ToString(), name, metadata);

    public RegisteredProperty<T> RegisterProperty<T>(string owner, string name, PropertyMetadata<T> metadata,
        string ownerNamespace = BuiltinPropertyNamespace)
        => ConfigureProperty(default, ownerNamespace, owner, name, metadata, PropertyOperation.Register);

    public RegisteredProperty<T> RegisterAttachedProperty<T>(string owner, string name, PropertyMetadata<T> metadata,
        string ownerNamespace = BuiltinPropertyNamespace)
        => ConfigureProperty(default, ownerNamespace, owner, name, metadata, PropertyOperation.Attached);

    public void AddPropertyOwner<T>(RegisteredProperty<T> property, NodeKind owner, PropertyMetadata<T>? metadata = null)
        => AddPropertyOwner(property, owner.ToString(), metadata);

    public void AddPropertyOwner<T>(RegisteredProperty<T> property, string owner, PropertyMetadata<T>? metadata = null,
        string ownerNamespace = BuiltinPropertyNamespace)
        => ConfigureProperty(property, ownerNamespace, owner, null, metadata, PropertyOperation.AddOwner);

    public void OverridePropertyMetadata<T>(RegisteredProperty<T> property, NodeKind owner, PropertyMetadata<T> metadata)
        => OverridePropertyMetadata(property, owner.ToString(), metadata);

    public void OverridePropertyMetadata<T>(RegisteredProperty<T> property, string owner, PropertyMetadata<T> metadata,
        string ownerNamespace = BuiltinPropertyNamespace)
        => ConfigureProperty(property, ownerNamespace, owner, null, metadata, PropertyOperation.Override);

    private enum PropertyOperation { Register, Attached, AddOwner, Override }

    private unsafe RegisteredProperty<T> ConfigureProperty<T>(RegisteredProperty<T> property, string ns, string owner,
        string? name, PropertyMetadata<T>? metadata, PropertyOperation operation)
    {
        ns = Utf8(ns);
        owner = Utf8(owner);
        if (metadata is null && operation == PropertyOperation.AddOwner)
        {
            SunfleckException.Check(Native.AddPropertyOwner(Handle, property.Id, ns, owner, null));
            return property;
        }
        ArgumentNullException.ThrowIfNull(metadata);
        using (var encoded = new ComponentValues(metadata.DefaultValue, typeof(T)))
        {
            var native = new Native.ExtendedPropertyMetadata
            {
                Size = (uint)sizeof(Native.ExtendedPropertyMetadata),
                Version = 1,
                Effects = metadata.Effects,
                DefaultMode = metadata.DefaultMode,
                DefaultValue = encoded.Value
            };
            GCHandle handle = default;
            if (metadata.Validate is not null || metadata.Coerce is not null || metadata.Changed is not null)
            {
                var state = new PropertyCallbacks(this, typeof(T));
                if (metadata.Validate is { } validate)
                {
                    state.Validate = (node, value) => validate(node, (T)value!);
                    native.Validate = &ValidateExtension;
                }
                if (metadata.Coerce is { } coerce)
                {
                    state.Coerce = (node, value) => coerce(node, (T)value!);
                    native.Coerce = &CoerceExtension;
                }
                if (metadata.Changed is { } changed)
                {
                    state.Changed = (node, before, after) => changed(node, (T)before!, (T)after!);
                    native.Changed = &ExtensionChanged;
                }
                propertyCallbacks.EnsureCapacity(propertyCallbacks.Count + 1);
                handle = GCHandle.Alloc(state);
                native.Context = GCHandle.ToIntPtr(handle);
            }
            try
            {
                ulong id = property.Id;
                var result = operation switch
                {
                    PropertyOperation.Register => Native.RegisterProperty(Handle, ns, owner, Utf8(name!), &native, out id),
                    PropertyOperation.Attached => Native.RegisterAttachedProperty(Handle, ns, owner, Utf8(name!), &native, out id),
                    PropertyOperation.AddOwner => Native.AddPropertyOwner(Handle, id, ns, owner, &native),
                    _ => Native.OverridePropertyMetadata(Handle, id, ns, owner, &native)
                };
                SunfleckException.Check(result);
                if (handle.IsAllocated)
                {
                    propertyCallbacks.Add(handle);
                }
                return new(id);
            }
            catch
            {
                if (handle.IsAllocated)
                {
                    handle.Free();
                }
                throw;
            }
        }
    }

    private sealed class PropertyCallbacks(App app, Type type)
    {
        internal App Owner => app;
        internal Type ValueType => type;
        internal Func<Node, object?, bool>? Validate;
        internal Func<Node, object?, object?>? Coerce;
        internal Action<Node, object?, object?>? Changed;
        internal ComponentValues? Coerced;
        internal object? Decode(Native.PropertyValue value) => ComponentValues.Decode(value, type, app);
        internal static PropertyCallbacks From(nint context) => (PropertyCallbacks)GCHandle.FromIntPtr(context).Target!;
    }

    private void ReleasePropertyCallbacks()
    {
        foreach (var handle in propertyCallbacks)
        {
            ((PropertyCallbacks)handle.Target!).Coerced?.Dispose();
            handle.Free();
        }
        propertyCallbacks.Clear();
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static unsafe Result ValidateExtension(nint node, Native.PropertyValue* value, nint context)
    {
        var state = PropertyCallbacks.From(context);
        state.Owner.EnterBindingCallback();
        try
        {
            return state.Validate!(new Node(state.Owner, node), state.Decode(*value)) ? Result.Ok : Result.InvalidArgument;
        }
        catch (Exception error)
        {
            state.Owner.CaptureBindingError(error);
            return Result.InvalidState;
        }
        finally { state.Owner.ExitBindingCallback(); }
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static unsafe Result CoerceExtension(nint node, Native.PropertyValue* value, Native.PropertyValue* output, nint context)
    {
        var state = PropertyCallbacks.From(context);
        state.Owner.EnterBindingCallback();
        try
        {
            var result = state.Coerce!(new Node(state.Owner, node), state.Decode(*value));
            var encoded = new ComponentValues(result, state.ValueType);
            state.Coerced?.Dispose();
            state.Coerced = encoded;
            *output = encoded.Value;
            return Result.Ok;
        }
        catch (Exception error)
        {
            state.Owner.CaptureBindingError(error);
            return Result.InvalidState;
        }
        finally { state.Owner.ExitBindingCallback(); }
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static unsafe void ExtensionChanged(nint node, ulong id, Native.PropertyValue* before,
        Native.PropertyValue* after, nint context)
    {
        var state = PropertyCallbacks.From(context);
        if (state.Owner.disposing)
        {
            return;
        }
        state.Owner.EnterBindingCallback();
        try
        {
            state.Changed!(new Node(state.Owner, node), state.Decode(*before), state.Decode(*after));
        }
        catch (Exception error) { state.Owner.CaptureBindingError(error); }
        finally { state.Owner.ExitBindingCallback(); }
    }
}

internal static unsafe partial class Native
{
    [StructLayout(LayoutKind.Sequential)]
    internal struct ExtendedPropertyMetadata
    {
        internal uint Size, Version;
        internal PropertyEffects Effects;
        internal PropertyBindingMode DefaultMode;
        internal PropertyValue DefaultValue;
        internal delegate* unmanaged[Cdecl]<nint, PropertyValue*, nint, Result> Validate;
        internal delegate* unmanaged[Cdecl]<nint, PropertyValue*, PropertyValue*, nint, Result> Coerce;
        internal delegate* unmanaged[Cdecl]<nint, ulong, PropertyValue*, PropertyValue*, nint, void> Changed;
        internal nint Context;
    }

    [DllImport(Library, EntryPoint = "ui_app_register_property", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result RegisterProperty(nint app, [MarshalAs(UnmanagedType.LPUTF8Str)] string ns,
        [MarshalAs(UnmanagedType.LPUTF8Str)] string owner, [MarshalAs(UnmanagedType.LPUTF8Str)] string name,
        ExtendedPropertyMetadata* metadata, out ulong id);

    [DllImport(Library, EntryPoint = "ui_app_register_attached_property", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result RegisterAttachedProperty(nint app, [MarshalAs(UnmanagedType.LPUTF8Str)] string ns,
        [MarshalAs(UnmanagedType.LPUTF8Str)] string owner, [MarshalAs(UnmanagedType.LPUTF8Str)] string name,
        ExtendedPropertyMetadata* metadata, out ulong id);

    [DllImport(Library, EntryPoint = "ui_app_add_property_owner", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result AddPropertyOwner(nint app, ulong id, [MarshalAs(UnmanagedType.LPUTF8Str)] string ns,
        [MarshalAs(UnmanagedType.LPUTF8Str)] string owner, ExtendedPropertyMetadata* metadata);

    [DllImport(Library, EntryPoint = "ui_app_override_property_metadata", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result OverridePropertyMetadata(nint app, ulong id, [MarshalAs(UnmanagedType.LPUTF8Str)] string ns,
        [MarshalAs(UnmanagedType.LPUTF8Str)] string owner, ExtendedPropertyMetadata* metadata);
}
