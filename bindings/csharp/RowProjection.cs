using System.Reflection;

namespace Sunfleck;

public sealed partial class PropertyModel
{
    private bool reflected;
    private HashSet<Type>? reflectedInterfaces;

    private void AddReflectedMember(object model, PropertyInfo property)
    {
        AddCore(property.Name, property.PropertyType, () => property.GetValue(model)!,
            IsWritable(property) ? value => property.SetValue(model, value) : null);
        if (property.PropertyType == typeof(Command) &&
            property.GetCustomAttribute<CommandModesAttribute>() is { } commandModes)
        {
            SetCommandModes(property.Name, commandModes.Modes);
        }
    }

    // A concrete access may have created this row before a later access
    // through an interface with otherwise invisible explicit members.
    internal void IncludeInterface(Type? contract)
    {
        if (!App.BindingReflectionEnabled || !reflected || contract is not { IsInterface: true } ||
            reflectedInterfaces?.Contains(contract) == true || RowObject is not { } value)
        {
            return;
        }
        foreach (var property in BindableProperties(contract))
        {
            if (!entries.ContainsKey(property.Name)) { AddReflectedMember(value, property); }
        }
        (reflectedInterfaces ??= []).Add(contract);
    }

    internal static bool ConflictingInterface(Type runtime, Type contract)
    {
        if (!contract.IsAssignableFrom(runtime) || runtime.IsArray) { return false; }
        var surfaces = runtime.GetInterfaces();
        // Covariance can make a closed generic interface assignable without
        // giving that exact interface a table on the implementation.
        if (!surfaces.Contains(contract)) { return true; }
        MethodInfo? Implementation(MethodInfo? method)
        {
            if (method?.DeclaringType is not { IsInterface: true } owner) { return method; }
            var map = runtime.GetInterfaceMap(owner);
            var index = Array.IndexOf(map.InterfaceMethods, method);
            return index >= 0 ? map.TargetMethods[index] : method;
        }

        var names = BindableProperties(contract).ToDictionary(p => p.Name, StringComparer.Ordinal);
        foreach (var surface in surfaces.Prepend(runtime))
        {
            if (surface == contract) { continue; }
            foreach (var property in BindableProperties(surface))
            {
                if (!names.TryGetValue(property.Name, out var member) || member == property) { continue; }
                if (Implementation(member.GetMethod) != Implementation(property.GetMethod) ||
                    (member.SetMethod is not null && property.SetMethod is not null &&
                        Implementation(member.SetMethod) != Implementation(property.SetMethod)))
                {
                    return true;
                }
            }
        }
        return false;
    }
}
