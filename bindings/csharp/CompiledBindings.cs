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
    internal readonly HashSet<Type> CompiledScalars = [];
    internal readonly Dictionary<Type, Action<PropertyModel, object>> DictionaryItems = [];
    private readonly Dictionary<Type, Dictionary<string, (bool Writable, Action<PropertyModel, object> Add)>> compiled = [];
    private readonly Dictionary<(Type Runtime, Type? Contract), Action<PropertyModel, object>[]> resolvedMembers = [];
    private readonly Dictionary<(Type Runtime, Type Contract), Type?> projections = [];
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

    internal void RegisterContract(Type type)
    {
        if (compiled.TryAdd(type, new(StringComparer.Ordinal)))
        {
            resolvedMembers.Clear();
            projections.Clear();
        }
    }

    /// <summary>Register the read-only Key and Value of dictionary rows without runtime reflection.</summary>
    public void RegisterDictionaryItems<TKey, TValue>()
    {
        _ = Handle;
        if (propertyModels.Count != 0)
        {
            throw new InvalidOperationException("Register dictionary items before loading models.");
        }
        DictionaryItems[typeof(KeyValuePair<TKey, TValue>)] = static (adapter, row) =>
        {
            var pair = (KeyValuePair<TKey, TValue>)row;
            adapter.Add("Key", () => pair.Key).Add("Value", () => pair.Value);
        };
    }

    internal void RegisterMember<T, [DynamicallyAccessedMembers(DynamicallyAccessedMemberTypes.Interfaces)] TValue>(string name, Func<T, TValue> get, Action<T, TValue>? set,
        string file, int line) where T : class
    {
        if (!BindingReflectionEnabled && PropertyModel.ListItemType(typeof(TValue)) is { } item)
        {
            CollectionItems[typeof(TValue)] = item;
        }
        else if (!BindingReflectionEnabled && !typeof(TValue).IsValueType && typeof(TValue) != typeof(string))
        {
            // A leaf object used only for display or as a command parameter
            // needs an identity but has no generated child member accesses.
            RegisterContract(typeof(TValue));
        }
        resolvedMembers.Clear();
        projections.Clear();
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

    // Distinct declarations usually describe the same row. Only distinct
    // implementations of a common name require separate native descriptors.
    internal Type? Projection(Type runtime, Type? declared)
    {
        if (declared is null || declared == runtime || !declared.IsInterface) { return null; }
        var key = (runtime, declared);
        if (projections.TryGetValue(key, out var contract)) { return contract; }
        if (BindingReflectionEnabled)
        {
            if (PropertyModel.ConflictingInterface(runtime, declared)) { contract = declared; }
        }
        else if (compiled.TryGetValue(declared, out var members))
        {
            // A trimmed build cannot inspect the interface map. Keep the
            // original dispatch delegate for overlapped generated contracts.
            foreach (var (other, paths) in compiled)
            {
                if (other != declared && other.IsAssignableFrom(runtime) && paths.Keys.Any(members.ContainsKey))
                {
                    contract = declared;
                    break;
                }
            }
        }
        projections.Add(key, contract);
        return contract;
    }

    internal bool TryBindCompiled(PropertyModel adapter, object model, Type type, Type? declaredType)
    {
        if (!compiled.ContainsKey(type) && (declaredType is null || !compiled.ContainsKey(declaredType)))
        {
            return false;
        }
        var runtime = model.GetType();
        var preferred = Projection(runtime, declaredType ?? type);
        var key = (runtime, preferred);
        if (!resolvedMembers.TryGetValue(key, out var registrations))
        {
            // The same instance may be reached through a list, a concrete
            // property and an interface. Its shared row needs all three paths.
            var members = new Dictionary<string, (bool Writable, Action<PropertyModel, object> Add)>(StringComparer.Ordinal);
            foreach (var (contract, paths) in compiled)
            {
                if (!contract.IsAssignableFrom(runtime)) { continue; }
                foreach (var (path, member) in paths)
                {
                    if (!members.TryGetValue(path, out var old) || (member.Writable && !old.Writable) ||
                        (contract == runtime && member.Writable == old.Writable))
                    {
                        members[path] = member;
                    }
                }
            }
            if (compiled.TryGetValue(preferred ?? runtime, out var projected))
            {
                foreach (var (path, member) in projected) { members[path] = member; }
            }
            registrations = members.Values.Select(member => member.Add).ToArray();
            resolvedMembers.Add(key, registrations);
        }
        foreach (var register in registrations)
        {
            register(adapter, model);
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

    /// <summary>Register a model used for identity or a template without bound members.</summary>
    public void Register() => app.RegisterContract(typeof(T));

    /// <summary>Mark a reference type as a scalar in a reflection-free build.</summary>
    public void RegisterScalar() => app.CompiledScalars.Add(typeof(T));

    public void Member<[DynamicallyAccessedMembers(DynamicallyAccessedMemberTypes.Interfaces)] TValue>(string name, Func<T, TValue> get, Action<T, TValue>? set, string file, int line)
        => app.RegisterMember(name, get, set, file, line);

    public BindingMembers<TChild> Child<TChild>(Func<T, TChild?> selector) where TChild : class
        => app.BindingMembers<TChild>();
}
