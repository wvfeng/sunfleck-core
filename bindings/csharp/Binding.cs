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
public sealed class Binding(string path = ".")
{
    // Retain the original signature for consumers compiled against earlier SDKs.
    public static Binding From<T, TValue>(T source, Expression<Func<T, TValue>> selector,
        PropertyBindingMode mode, UpdateSourceTrigger trigger, string format = "") where T : class
        => From(source, selector, mode, (UpdateSourceTrigger?)trigger, format);

    /// <summary>Build a checked public property path without evaluating the selector or its getters.</summary>
    public static Binding From<T, TValue>(T source, Expression<Func<T, TValue>> selector,
        PropertyBindingMode mode = PropertyBindingMode.Default,
        UpdateSourceTrigger? trigger = null, string format = "") where T : class
    {
        ArgumentNullException.ThrowIfNull(source);
        ArgumentNullException.ThrowIfNull(selector);
        var segments = new Stack<string>();
        Expression? current = selector.Body;
        while (current != selector.Parameters[0])
        {
            if (current is MemberExpression { Member: PropertyInfo { GetMethod.IsPublic: true } property } member)
            {
                segments.Push(property.Name);
                current = member.Expression;
            }
            else if (current is BinaryExpression { NodeType: ExpressionType.ArrayIndex, Right: ConstantExpression { Value: int index } } array)
            {
                segments.Push($"[{index}]");
                current = array.Left;
            }
            else if (current is MethodCallExpression { Method: { IsSpecialName: true, Name: "get_Item" },
                Arguments: [ConstantExpression { Value: { } key }] } getter &&
                (key is int || key is string literal && literal.Length > 0 && literal.IndexOfAny(['[', ']']) < 0))
            {
                segments.Push($"[{key}]");
                current = getter.Object;
            }
            else { break; }
        }
        if (segments.Count == 0 || current != selector.Parameters[0])
        {
            throw new ArgumentException("Select a public instance property path on the source.", nameof(selector));
        }
        return new Binding(string.Join(".", segments).Replace(".[", "[", StringComparison.Ordinal))
        {
            Source = source, Mode = mode, RequestedTrigger = trigger, StringFormat = format
        };
    }

    public string Path { get; } = path == "" ? "." : path;
    public object? Source { get; init; }
    public string? ElementName { get; init; }
    public RelativeSource? RelativeSource { get; init; }
    public string? AncestorType { get; init; }
    public string? Converter { get; init; }
    public PropertyBindingMode Mode { get; init; } = PropertyBindingMode.Default;
    private UpdateSourceTrigger? RequestedTrigger { get; init; }
    internal bool HasRequestedTrigger => RequestedTrigger is not (null or UpdateSourceTrigger.Default);
    public UpdateSourceTrigger UpdateSourceTrigger
    {
        get => HasRequestedTrigger ? RequestedTrigger!.Value : UpdateSourceTrigger.PropertyChanged;
        init => RequestedTrigger = value;
    }
    public string? BindingGroupName { get; init; }
    public string StringFormat { get; init; } = "";
    public string? FallbackValue { get; init; }
    public string? TargetNullValue { get; init; }
    /// <summary>Read and write this row key when binding a selector's SelectedValueProperty.</summary>
    public string? SelectedValuePath { get; init; }
    internal Native.BindingCandidate Describe(Native.BindingStrings strings, PropertyBindingMode mode, nint source = 0)
    {
        return new Native.BindingCandidate
        {
            Path = strings.Utf8(Path), Mode = mode, Trigger = UpdateSourceTrigger, Source = source,
            Flags = HasRequestedTrigger ? 1u : 0u,
            Converter = strings.Utf8(Converter), Format = strings.Utf8(StringFormat),
            Fallback = strings.Utf8(FallbackValue), TargetNull = strings.Utf8(TargetNullValue),
            Group = strings.Utf8(BindingGroupName), SelectedValuePath = strings.Utf8(SelectedValuePath)
        };
    }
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
    public string? ActivePath => Marshal.PtrToStringUTF8(State().Path);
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

public static partial class BindingOperations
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
    [DllImport(Library, EntryPoint = "ui_node_bind_model_options", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result BindModelOptions(nint node, nint model, PropertyTarget target, in BindingCandidate binding);

    [DllImport(Library, EntryPoint = "ui_binding_candidate_format", CallingConvention = CallingConvention.Cdecl)]
    private static extern unsafe Result CandidateFormat(in BindingCandidate binding, byte* buffer, ref nuint size);

    internal static unsafe string Presentation(in BindingCandidate binding)
    {
        nuint size = 0;
        SunfleckException.Check(CandidateFormat(in binding, null, ref size));
        var buffer = new byte[checked((int)size)];
        fixed (byte* data = buffer)
        {
            SunfleckException.Check(CandidateFormat(in binding, data, ref size));
            return Marshal.PtrToStringUTF8((nint)data)!;
        }
    }

    // The native ABI borrows strings only during the call, including arrays of priority candidates.
    internal sealed class BindingStrings : IDisposable
    {
        private readonly List<nint> strings = [];
        internal nint Utf8(string? text)
        {
            if (text is null) { return 0; }
            var pointer = Marshal.StringToCoTaskMemUTF8(App.Utf8(text));
            strings.Add(pointer);
            return pointer;
        }
        public void Dispose()
        {
            foreach (var pointer in strings) { Marshal.FreeCoTaskMem(pointer); }
            strings.Clear();
        }
    }
}

public sealed partial class App
{
    // Different managed wrappers may refer to the same native target.
    private readonly Dictionary<(ulong, PropertyTarget), IDisposable> bindingSources = [];

    internal void ReplaceBindingSource(ulong node, PropertyTarget property, IDisposable? source = null)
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
        if (binding.ElementName is not null || relative is not null)
        {
            if (binding.Source is not null || binding.Converter is not null ||
                (binding.ElementName is not null && relative is not null))
            {
                throw new ArgumentException("Element references require a single source and no model converter.", nameof(binding));
            }
            using var strings = new Native.BindingStrings();
            var candidate = binding.Describe(strings, mode);
            var options = new Native.PropertyBinding
            {
                Size = (uint)Marshal.SizeOf<Native.PropertyBinding>(), Version = 1, Property = property,
                Path = App.Utf8(binding.Path), Mode = mode, Trigger = binding.UpdateSourceTrigger,
                Format = Native.Presentation(in candidate)
            };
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
            App.ReplaceBindingSource(DebugId, property);
        }
        else
        {
            if (binding.Converter is not null && binding.Source is not null and not PropertyModel)
            {
                throw new ArgumentException("Use a PropertyModel with a registered converter or the inherited context.");
            }
            var owned = binding.Source is null or PropertyModel ? null : App.CreatePropertyModel(binding.Source);
            try
            {
                AttachModel(property, owned ?? (PropertyModel?)binding.Source, binding, binding.Converter is null ? mode : binding.Mode);
            }
            catch
            {
                owned?.Dispose();
                throw;
            }
            App.ReplaceBindingSource(DebugId, property, owned);
        }
        return new BindingExpression(this, property, binding.Path);
    }

    internal void AttachModel(PropertyTarget property, PropertyModel? model, Binding binding, PropertyBindingMode mode)
    {
        if (model is not null) { App.CheckOwner(model.App); }
        using var strings = new Native.BindingStrings();
        var candidate = binding.Describe(strings, mode);
        App.CheckBindingResult(Native.BindModelOptions(Handle, model?.Handle ?? 0, property, in candidate));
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
