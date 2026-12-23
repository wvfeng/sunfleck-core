using System.Diagnostics.CodeAnalysis;

namespace Sunfleck;

/// <summary>UI-thread counters for the lifetime of one application. Reading does not reset them.</summary>
public readonly record struct BindingStatistics(
    int ActiveModels, int ActiveRows, long CompiledModels, long ReflectedModels,
    long RowCreations, long RowReuses, long RowReleases, long Reads, long Writes, long Reconciliations);

public sealed partial class App
{
    [FeatureSwitchDefinition("Sunfleck.BindingReflectionEnabled")]
    internal static bool BindingReflectionEnabled =>
        !AppContext.TryGetSwitch("Sunfleck.BindingReflectionEnabled", out bool enabled) || enabled;

    internal readonly Dictionary<Type, Type> CollectionItems = [];
    private readonly Dictionary<Type, Dictionary<string, (bool Writable, Action<PropertyModel, object> Add)>> compiled = [];
    internal long CompiledModels, ReflectedModels, RowCreations, RowReuses, RowReleases, BindingReads, BindingWrites, Reconciliations;

    public BindingStatistics GetBindingStatistics()
    {
        _ = Handle;
        return new(propertyModels.Count, rowModels.Count, CompiledModels, ReflectedModels,
            RowCreations, RowReuses, RowReleases, BindingReads, BindingWrites, Reconciliations);
    }

    /// <summary>Called by the generated registration method before the first page is loaded.</summary>
    public BindingMembers<T> BindingMembers<T>() where T : class
    {
        _ = Handle;
        if (propertyModels.Count != 0)
        {
            throw new InvalidOperationException("Register compiled bindings before loading models.");
        }
        return new(this);
    }

    internal void RegisterMember<T, [DynamicallyAccessedMembers(DynamicallyAccessedMemberTypes.Interfaces)] TValue>(string name, Func<T, TValue> get, Action<T, TValue>? set,
        string file, int line) where T : class
    {
        if (!BindingReflectionEnabled && PropertyModel.ListItemType(typeof(TValue)) is { } item)
        {
            CollectionItems[typeof(TValue)] = item;
        }
        if (!compiled.TryGetValue(typeof(T), out var members))
        {
            compiled.Add(typeof(T), members = new(StringComparer.Ordinal));
        }
        // Different pages may use the same member with different binding modes.
        if (members.TryGetValue(name, out var old) && (old.Writable || set is null))
        {
            return;
        }
        members[name] = (set is not null, (adapter, model) =>
        {
            var target = (T)model;
            adapter.Add(name, () => get(target), set is null ? null : value => set(target, value), file, line);
        });
    }

    internal bool TryBindCompiled(PropertyModel adapter, object model, Type type)
    {
        if (!compiled.TryGetValue(type, out var members))
        {
            return false;
        }
        foreach (var member in members.Values)
        {
            member.Add(adapter, model);
        }
        ++CompiledModels;
        return true;
    }
}

/// <summary>Strongly typed registrations. Child infers the next model without evaluating a getter.</summary>
public readonly struct BindingMembers<T> where T : class
{
    private readonly App app;
    internal BindingMembers(App app) { this.app = app; }

    public void Member<[DynamicallyAccessedMembers(DynamicallyAccessedMemberTypes.Interfaces)] TValue>(string name, Func<T, TValue> get, Action<T, TValue>? set, string file, int line)
        => app.RegisterMember(name, get, set, file, line);

    public BindingMembers<TChild> Child<TChild>(Func<T, TChild?> selector) where TChild : class
        => app.BindingMembers<TChild>();
}
