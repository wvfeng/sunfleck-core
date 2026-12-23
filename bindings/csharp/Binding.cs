using System.Diagnostics.CodeAnalysis;
using System.Linq.Expressions;
using System.Reflection;
using System.Runtime.InteropServices;

namespace Sunfleck;

/// <summary>Resolve a source in the target's current visual or template scope.</summary>
public enum RelativeSource
{
    Self = 1,
    TemplatedParent = 2,
    FindAncestor = 3
}

/// <summary>Reusable binding description. Omitting all sources inherits the target's DataContext.</summary>
public sealed class Binding(string path)
{
    /// <summary>Build a checked public property path without evaluating the selector or its getters.</summary>
    public static Binding From<T, TValue>(T source, Expression<Func<T, TValue>> selector,
        PropertyBindingMode mode = PropertyBindingMode.Default,
        UpdateSourceTrigger trigger = UpdateSourceTrigger.PropertyChanged, string format = "") where T : class
    {
        ArgumentNullException.ThrowIfNull(source);
        ArgumentNullException.ThrowIfNull(selector);
        var segments = new Stack<string>();
        Expression? current = selector.Body;
        while (current is MemberExpression { Member: PropertyInfo { GetMethod.IsPublic: true } property } member)
        {
            segments.Push(property.Name);
            current = member.Expression;
        }
        if (segments.Count == 0 || current != selector.Parameters[0])
        {
            throw new ArgumentException("Select a public instance property path on the source.", nameof(selector));
        }
        return new Binding(string.Join(".", segments))
        {
            Source = source, Mode = mode, UpdateSourceTrigger = trigger, StringFormat = format
        };
    }

    public string Path { get; } = path;
    public object? Source { get; init; }
    public string? ElementName { get; init; }
    public RelativeSource? RelativeSource { get; init; }
    public string? AncestorType { get; init; }
    public string? Converter { get; init; }
    public PropertyBindingMode Mode { get; init; } = PropertyBindingMode.Default;
    public UpdateSourceTrigger UpdateSourceTrigger { get; init; } = UpdateSourceTrigger.PropertyChanged;
    public string StringFormat { get; init; } = "";
}

/// <summary>A view of a target's binding. The target retains its subscription.</summary>
public sealed class BindingExpression
{
    private readonly Node node;
    private readonly PropertyTarget property;

    private readonly ulong id;
    internal BindingExpression(Node node, PropertyTarget property, string? path = null)
    {
        this.node = node;
        this.property = property;
        var state = Current();
        id = state.Id;
        Path = path ?? Marshal.PtrToStringUTF8(state.Path) ?? "";
    }

    private Native.BindingState Current()
    {
        SunfleckException.Check(Native.GetBindingState(node.Handle, property, out var state));
        return state;
    }

    private Native.BindingState State()
    {
        var state = Current();
        if (id == 0 || id != state.Id)
        {
            throw new InvalidOperationException("The binding has been removed or replaced.");
        }
        return state;
    }

    public string Path { get; }
    public bool IsAttached => id != 0 && Current().Id == id;
    public bool HasError => State().Invalid != 0;
    public bool IsPending => State().Pending != 0;
    public ulong SourceId => State().ModelId;
    public PropertyBindingMode Mode => State().Mode;

    public void UpdateSource()
    {
        State();
        node.UpdateSource(property);
    }

    public void UpdateTarget()
    {
        State();
        node.App.CheckBindingResult(Native.UpdateTarget(node.Handle, property));
    }

    public void Clear()
    {
        if (IsAttached)
        {
            node.ClearBinding(property);
        }
    }
}

public static class BindingOperations
{
    public static BindingExpression? GetBindingExpression(Node node, PropertyTarget property)
    {
        var expression = new BindingExpression(node, property);
        return expression.IsAttached ? expression : null;
    }

    [RequiresUnreferencedCode("Preserve public properties of Binding.Source when trimming.")]
    public static BindingExpression SetBinding(Node node, PropertyTarget property, Binding binding)
        => node.SetBinding(property, binding);

    public static void ClearBinding(Node node, PropertyTarget property) => node.ClearBinding(property);
}

internal static partial class Native
{
    [StructLayout(LayoutKind.Sequential)]
    internal struct BindingState
    {
        internal ulong Id, ModelId;
        internal nint Path;
        internal PropertyBindingMode Mode;
        internal int Pending, Invalid;
    }

    [DllImport(Library, EntryPoint = "ui_node_binding_state", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result GetBindingState(nint node, PropertyTarget property, out BindingState state);
    [DllImport(Library, EntryPoint = "ui_node_update_target", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result UpdateTarget(nint node, PropertyTarget property);
    [DllImport(Library, EntryPoint = "ui_node_bind_reference", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result BindReference(nint node, in PropertyBinding binding,
        [MarshalAs(UnmanagedType.LPUTF8Str)] string? name, [MarshalAs(UnmanagedType.LPUTF8Str)] string? ancestor);
    [DllImport(Library, EntryPoint = "ui_node_bind_relative_source", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result BindRelativeSource(nint node, in PropertyBinding binding, RelativeSource source,
        [MarshalAs(UnmanagedType.LPUTF8Str)] string? ancestor);
    [DllImport(Library, EntryPoint = "ui_node_bind_converter", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result BindConverter(nint node, nint model, in PropertyBinding binding,
        [MarshalAs(UnmanagedType.LPUTF8Str)] string converter);
}

public sealed partial class App
{
    // Different managed wrappers may refer to the same native target.
    private readonly Dictionary<(ulong, PropertyTarget), PropertyModel> bindingSources = [];

    internal void ReplaceBindingSource(ulong node, PropertyTarget property, PropertyModel? source = null)
    {
        if (property == PropertyTarget.Content)
        {
            property = PropertyTarget.Text;
        }
        if (bindingSources.Remove((node, property), out var previous))
        {
            previous.Dispose();
        }
        if (source is not null)
        {
            bindingSources.Add((node, property), source);
        }
    }
}

public sealed partial class Node
{
    [RequiresUnreferencedCode("Preserve public properties of Binding.Source when trimming.")]
    public BindingExpression SetBinding(PropertyTarget property, Binding binding)
        => SetBinding(property, binding, PropertyBindingMode.Default);

    [RequiresUnreferencedCode("Preserve public properties of Binding.Source when trimming.")]
    internal BindingExpression SetBinding(PropertyTarget property, Binding binding, PropertyBindingMode fallback)
    {
        ArgumentNullException.ThrowIfNull(binding);
        var mode = binding.Mode == PropertyBindingMode.Default ? fallback : binding.Mode;
        var relative = binding.RelativeSource;
        if (binding.AncestorType is not null)
        {
            relative ??= RelativeSource.FindAncestor;
        }
        if (binding.ElementName is not null || relative is not null || binding.Converter is not null)
        {
            var options = new Native.PropertyBinding
            {
                Size = (uint)Marshal.SizeOf<Native.PropertyBinding>(), Version = 1, Property = property,
                Path = App.Utf8(binding.Path), Mode = binding.Converter is null ? mode : binding.Mode,
                Trigger = binding.UpdateSourceTrigger, Format = App.Utf8(binding.StringFormat)
            };
            if (binding.ElementName is not null || relative is not null)
            {
                if (binding.Source is not null || binding.Converter is not null ||
                    (binding.ElementName is not null && relative is not null))
                {
                    throw new ArgumentException("Element references require a single source and no model converter.", nameof(binding));
                }
                if (relative is { } source)
                {
                    if ((source == RelativeSource.FindAncestor) != (binding.AncestorType is not null) ||
                        (source == RelativeSource.FindAncestor && string.IsNullOrWhiteSpace(binding.AncestorType)))
                    {
                        throw new ArgumentException("Only FindAncestor requires an AncestorType.", nameof(binding));
                    }
                    App.CheckBindingResult(Native.BindRelativeSource(Handle, in options, source, binding.AncestorType));
                }
                else
                {
                    App.CheckBindingResult(Native.BindReference(Handle, in options, binding.ElementName, null));
                }
            }
            else
            {
                if (binding.Source is not null and not PropertyModel)
                {
                    throw new ArgumentException("Use a PropertyModel with a registered converter or the inherited context.");
                }
                var model = (PropertyModel?)binding.Source;
                if (model is not null)
                {
                    App.CheckOwner(model.App);
                }
                App.CheckBindingResult(Native.BindConverter(Handle, model?.Handle ?? 0, in options, App.Utf8(binding.Converter!)));
            }
            App.ReplaceBindingSource(DebugId, property);
        }
        else if (binding.Source is null)
        {
            BindContext(property, binding.Path, mode, binding.UpdateSourceTrigger, binding.StringFormat);
        }
        else
        {
            var owned = binding.Source is PropertyModel ? null : App.CreatePropertyModel(binding.Source);
            var source = owned ?? (PropertyModel)binding.Source;
            try
            {
                source.Bind(this, property, binding.Path, mode, binding.UpdateSourceTrigger, binding.StringFormat);
            }
            catch
            {
                owned?.Dispose();
                throw;
            }
            if (owned is not null)
            {
                App.ReplaceBindingSource(DebugId, property, owned);
            }
        }
        return new BindingExpression(this, property, binding.Path);
    }
}

public abstract partial class FrameworkElement
{
    [RequiresUnreferencedCode("Preserve public properties of Binding.Source when trimming.")]
    public BindingExpression SetBinding<T>(ElementProperty<T> property, Binding binding)
        => Node.SetBinding(BindingTarget(property), binding, property.Mode);

    public void ClearBinding<T>(ElementProperty<T> property) => Node.ClearBinding(BindingTarget(property));

    private static PropertyTarget BindingTarget<T>(ElementProperty<T> property)
        => property.Target ?? throw new ArgumentException("This property is not bindable.", nameof(property));
}
