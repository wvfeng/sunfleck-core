using System.Diagnostics.CodeAnalysis;
using System.Runtime.InteropServices;

namespace Sunfleck;

/// <summary>Use the first successful binding and follow higher-priority paths as they recover.</summary>
public sealed class PriorityBinding
{
    public IList<Binding> Bindings { get; } = new List<Binding>();
    public object? Source { get; init; }
    public string? FallbackValue { get; init; }
    public string? TargetNullValue { get; init; }
    public string StringFormat { get; init; } = "";
    public string? BindingGroupName { get; init; }

    internal unsafe void Attach(Node node, PropertyTarget property, IReadOnlyList<PropertyModel?> sources)
    {
        // All fields are borrowed during one synchronous call. Use a blittable
        // array so the exact same descriptor also works under Native AOT.
        using var strings = new Native.BindingStrings();
        var candidates = stackalloc Native.BindingCandidate[sources.Count];
        for (var i = 0; i < sources.Count; i++)
        {
            var child = Bindings[i];
            if (child.RelativeSource is not null || child.ElementName is not null || child.AncestorType is not null ||
                child.BindingGroupName is not null || child.SelectedValuePath is not null)
            {
                throw new ArgumentException("A priority child requires a model path. Set the group on the priority binding.");
            }
            candidates[i] = child.Describe(strings, child.Mode, sources[i]?.Handle ?? 0);
        }
        var options = new Native.PriorityOptions
        {
            Size = (uint)sizeof(Native.PriorityOptions), Version = 1, Property = property,
            Count = (uint)sources.Count, Bindings = (nint)candidates, Format = strings.Utf8(StringFormat),
            Fallback = strings.Utf8(FallbackValue), TargetNull = strings.Utf8(TargetNullValue), Group = strings.Utf8(BindingGroupName)
        };
        node.App.CheckBindingResult(Native.BindPriority(node.Handle, 0, in options));
    }
}

internal static partial class Native
{
    [StructLayout(LayoutKind.Sequential)]
    internal struct BindingCandidate
    {
        internal nint Path;
        internal PropertyBindingMode Mode;
        internal UpdateSourceTrigger Trigger;
        internal uint Flags;
        internal nint Converter, Format, Fallback, TargetNull, Group, Source, SelectedValuePath;
    }

    [StructLayout(LayoutKind.Sequential)]
    internal struct PriorityOptions
    {
        internal uint Size, Version;
        internal PropertyTarget Property;
        internal uint Count;
        internal nint Bindings, Format, Fallback, TargetNull, Group;
    }

    [DllImport(Library, EntryPoint = "ui_node_bind_priority_options", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result BindPriority(nint node, nint model, in PriorityOptions options);

    [DllImport(Library, EntryPoint = "ui_binding_reading_candidate", CallingConvention = CallingConvention.Cdecl)]
    internal static extern int ReadingCandidate();
}

public sealed partial class Node
{
    // PropertyModel inputs are borrowed. A CLR object is adapted only once
    // across all candidates and disposed when the binding is replaced.
    private sealed class PrioritySources : IDisposable
    {
        internal readonly Dictionary<object, PropertyModel> Models = new(ReferenceEqualityComparer.Instance);
        public void Dispose()
        {
            foreach (var model in Models.Values) { model.Dispose(); }
            Models.Clear();
        }
    }

    [RequiresUnreferencedCode("Preserve public properties of object sources when trimming.")]
    public BindingExpression SetBinding(PropertyTarget property, PriorityBinding binding)
    {
        ArgumentNullException.ThrowIfNull(binding);
        if (binding.Bindings.Count is 0 or > 128) { throw new ArgumentException("Specify 1 to 128 bindings.", nameof(binding)); }
        PrioritySources? owned = null;
        try
        {
            var sources = new List<PropertyModel?>(binding.Bindings.Count);
            foreach (var entry in binding.Bindings)
            {
                ArgumentNullException.ThrowIfNull(entry);
                var source = entry.Source ?? binding.Source;
                var adapter = source as PropertyModel;
                if (source is not null && adapter is null)
                {
                    owned ??= new PrioritySources();
                    if (!owned.Models.TryGetValue(source, out adapter))
                    {
                        adapter = App.CreatePropertyModel(source);
                        owned.Models.Add(source, adapter);
                    }
                }
                if (adapter is not null) { App.CheckOwner(adapter.App); }
                sources.Add(adapter);
            }
            binding.Attach(this, property, sources);
        }
        catch
        {
            owned?.Dispose();
            throw;
        }
        App.ReplaceBindingSource(DebugId, property, owned);
        return new BindingExpression(this, property);
    }
}

public abstract partial class FrameworkElement
{
    [RequiresUnreferencedCode("Preserve public properties of object sources when trimming.")]
    public BindingExpression SetBinding<T>(ElementProperty<T> property, PriorityBinding binding)
        => Node.SetBinding(BindingTarget(property), binding);
}

public static partial class BindingOperations
{
    [RequiresUnreferencedCode("Preserve public properties of object sources when trimming.")]
    public static BindingExpression SetBinding(Node node, PropertyTarget property, PriorityBinding binding)
        => node.SetBinding(property, binding);
}
