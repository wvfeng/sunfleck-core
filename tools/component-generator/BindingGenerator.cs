using System.Collections.Immutable;
using System.Text;
using System.Text.Json;
using Microsoft.CodeAnalysis;
using Microsoft.CodeAnalysis.CSharp;
using Microsoft.CodeAnalysis.CSharp.Syntax;
using Microsoft.CodeAnalysis.Diagnostics;
using Microsoft.CodeAnalysis.Text;

namespace Sunfleck.Generators;

// The same fleckc that compiles the page resolves row scopes, inherited paths and binding modes.
internal sealed record BindingPath(string Model, string[] ItemSources, string Path, bool Writable, bool Command,
    string Target, string? ItemsSource, string? SelectedValuePath,
    string File, int Line, int Column, int Offset, int Length)
{
    private static string[] Sources(JsonElement item) =>
        item.TryGetProperty("itemSources", out var sources)
            ? sources.EnumerateArray().Select(s => s.GetString()!).ToArray() : [];

    internal static IEnumerable<ITypeSymbol> MemberTypes(ITypeSymbol? type)
    {
        for (var current = type; current is not null; current = current.BaseType)
        {
            yield return current;
        }
        // Roslyn orders derived interfaces before the contracts they inherit.
        if (type?.TypeKind == TypeKind.Interface)
        {
            foreach (var parent in type.AllInterfaces)
            {
                yield return parent;
            }
        }
    }

    internal static IEnumerable<BindingPath> Read(ImmutableArray<AdditionalText> files, CancellationToken token)
    {
        foreach (var file in files.Where(f => f.Path.EndsWith(".bindings.fleckmap", StringComparison.OrdinalIgnoreCase)))
        {
            using (var map = JsonDocument.Parse(file.GetText(token)!.ToString()))
            {
                if (map.RootElement.TryGetProperty("bindingModels", out var models))
                {
                    foreach (var model in models.EnumerateArray())
                    {
                        yield return new(model.GetProperty("model").GetString()!, Sources(model), "", false, false,
                            "", null, null, file.Path, 1, 1, 0, 0);
                    }
                }
                foreach (var item in map.RootElement.GetProperty("bindings").EnumerateArray())
                {
                    token.ThrowIfCancellationRequested();
                    var model = item.GetProperty("model").GetString()!;
                    var path = item.GetProperty("path").GetString()!;
                    if (string.IsNullOrEmpty(model) || string.IsNullOrEmpty(path)) { continue; }
                    foreach (var reference in item.GetProperty("references").EnumerateArray())
                    {
                        var range = reference.GetProperty("location");
                        yield return new(model, Sources(item), path, reference.GetProperty("writable").GetInt32() != 0,
                            item.GetProperty("commandMode").ValueKind != JsonValueKind.Null,
                            reference.TryGetProperty("target", out var target) ? target.GetString()! : "",
                            reference.TryGetProperty("itemsSource", out var items) ? items.GetString() : null,
                            reference.TryGetProperty("selectedValuePath", out var selectedPath) ? selectedPath.GetString() : null,
                            reference.GetProperty("uri").GetString()!, range.GetProperty("line").GetInt32(),
                            range.GetProperty("column").GetInt32(), range.GetProperty("offset").GetInt32(),
                            range.GetProperty("length").GetInt32());
                    }
                }
            }
        }
    }

    internal Location Location()
    {
        var start = new LinePosition(Line - 1, Column - 1);
        return Microsoft.CodeAnalysis.Location.Create(File, new TextSpan(Offset, Length),
            new LinePositionSpan(start, new LinePosition(Line - 1, Column - 1 + Length)));
    }
}

// The generator runs before Toolkit's generated properties join the compilation.
// Both passes use the same rules for CLR contracts and collection element types.
internal sealed class BindingTypes(Compilation compilation, CancellationToken token)
{
    private HashSet<ITypeSymbol>? converters;

    private HashSet<ITypeSymbol> TextConverters()
    {
        var types = new HashSet<ITypeSymbol>(SymbolEqualityComparer.Default);
        foreach (var tree in compilation.SyntaxTrees)
        {
            token.ThrowIfCancellationRequested();
            if (!tree.GetText(token).ToString().Contains("RegisterBindingTextConverter", StringComparison.Ordinal)) { continue; }
            foreach (var call in tree.GetRoot(token).DescendantNodes().OfType<InvocationExpressionSyntax>())
            {
                if (call.Expression is MemberAccessExpressionSyntax { Name.Identifier.ValueText: "RegisterBindingTextConverter" } &&
                    compilation.GetSemanticModel(tree).GetSymbolInfo(call, token).Symbol is IMethodSymbol { TypeArguments.Length: 1 } method &&
                    method.ContainingType.ToDisplayString() == "Sunfleck.App")
                {
                    types.Add(method.TypeArguments[0]);
                }
            }
        }
        return types;
    }

    internal static ITypeSymbol Unwrap(ITypeSymbol type) =>
        type is INamedTypeSymbol { OriginalDefinition.SpecialType: SpecialType.System_Nullable_T } nullable
            ? nullable.TypeArguments[0] : type.WithNullableAnnotation(NullableAnnotation.NotAnnotated);

    internal static bool Command(ITypeSymbol type) =>
        Unwrap(type).ToDisplayString() is "Sunfleck.Command" or "System.Windows.Input.ICommand" ||
        type.AllInterfaces.Any(i => i.ToDisplayString() == "System.Windows.Input.ICommand");

    // ICommand also carries TypeConverterAttribute. Its command adapter takes
    // precedence over the implicit text projection, just as in PropertyModel.
    internal bool Converted(ITypeSymbol type) =>
        !Command(type) && (BindingPath.MemberTypes(type).Any(t => t.GetAttributes().Any(a =>
            a.AttributeClass?.ToDisplayString() == "System.ComponentModel.TypeConverterAttribute")) ||
            (converters ??= TextConverters()).Contains(type));

    internal bool Scalar(ITypeSymbol type) =>
        type.IsValueType || type.SpecialType is SpecialType.System_String or SpecialType.System_Object ||
        Unwrap(type).ToDisplayString() is "System.Uri" or "System.Version" || Converted(type);

    internal static bool Pair(ITypeSymbol type) =>
        type.OriginalDefinition.ToDisplayString() is "System.Collections.Generic.KeyValuePair<TKey, TValue>" or "System.Collections.DictionaryEntry";

    internal static ITypeSymbol? Element(ITypeSymbol? type)
    {
        if (type is null || type.SpecialType == SpecialType.System_String) { return null; }
        if (type is IArrayTypeSymbol array) { return array.ElementType; }
        if (type is INamedTypeSymbol { OriginalDefinition.SpecialType: SpecialType.System_Collections_Generic_IEnumerable_T } enumerable)
        {
            return enumerable.TypeArguments[0];
        }
        return type.AllInterfaces.FirstOrDefault(i =>
            i.OriginalDefinition.SpecialType == SpecialType.System_Collections_Generic_IEnumerable_T)?.TypeArguments[0];
    }

    internal static bool IsCollection(ITypeSymbol? type) =>
        type is not null && type.SpecialType != SpecialType.System_String &&
        (type.SpecialType == SpecialType.System_Collections_IEnumerable ||
            type.AllInterfaces.Any(i => i.SpecialType == SpecialType.System_Collections_IEnumerable));

    internal static IPropertySymbol? Property(ITypeSymbol? type, string name)
    {
        if (type is INamedTypeSymbol { OriginalDefinition.SpecialType: SpecialType.System_Nullable_T } nullable &&
            name is not ("Value" or "HasValue"))
        {
            type = nullable.TypeArguments[0];
        }
        IPropertySymbol? result = null;
        foreach (var current in BindingPath.MemberTypes(type))
        {
            var members = current.GetMembers(name);
            if (members.IsEmpty) { continue; }
            if (result is not null)
            {
                // A more specific declaration hides its ancestors, but two
                // unrelated base interfaces would produce CS0229 in a getter.
                if (result.ContainingType.AllInterfaces.Contains(current, SymbolEqualityComparer.Default)) { continue; }
                return null;
            }
            result = members.OfType<IPropertySymbol>().FirstOrDefault(p =>
                !p.IsStatic && !p.IsIndexer && p.GetMethod?.DeclaredAccessibility == Accessibility.Public);
            if (result is null || current.TypeKind != TypeKind.Interface) { break; }
        }
        return result;
    }

    internal static ITypeSymbol? MemberType(ITypeSymbol type, string name)
    {
        if (name == "CurrentItem" && IsCollection(type)) { return Element(type); }
        if (Property(type, name) is { } property) { return property.Type; }
        foreach (var current in BindingPath.MemberTypes(type))
        {
            foreach (var field in current.GetMembers().OfType<IFieldSymbol>())
            {
                var bare = field.Name.StartsWith("m_", StringComparison.Ordinal) ? field.Name[2..] : field.Name.TrimStart('_');
                if (bare.Length > 0 && char.ToUpperInvariant(bare[0]) + bare[1..] == name &&
                    field.GetAttributes().Any(a => a.AttributeClass?.ToDisplayString() == "CommunityToolkit.Mvvm.ComponentModel.ObservablePropertyAttribute"))
                {
                    return field.Type;
                }
            }
        }
        return null;
    }

    internal static ITypeSymbol? Follow(ITypeSymbol? type, string path)
    {
        if (path == ".") { return type; }
        foreach (var segment in path.Split('.'))
        {
            if (type is null) { break; }
            type = MemberType(type, segment);
        }
        return type;
    }

    internal static bool IsToolkitCommand(ITypeSymbol type, string name)
    {
        if (!name.EndsWith("Command", StringComparison.Ordinal)) { return false; }
        foreach (var method in BindingPath.MemberTypes(type).SelectMany(t => t.GetMembers().OfType<IMethodSymbol>()))
        {
            var attribute = method.GetAttributes().FirstOrDefault(a =>
                a.AttributeClass?.ToDisplayString() == "CommunityToolkit.Mvvm.Input.RelayCommandAttribute");
            if (attribute is null) { continue; }
            var stem = method.Name;
            if (stem.Length > 2 && stem.StartsWith("On", StringComparison.Ordinal) && !char.IsLower(stem[2]))
            {
                stem = stem[2..];
            }
            if (!method.ReturnsVoid && stem.EndsWith("Async", StringComparison.Ordinal))
            {
                stem = stem[..^5];
            }
            if (name == stem + "Command" || name == stem + "CancelCommand" &&
                attribute.NamedArguments.Any(a => a.Key == "IncludeCancelCommand" && a.Value.Value is true))
            {
                return true;
            }
        }
        return false;
    }

    internal ITypeSymbol? Model(BindingPath path)
    {
        // Fleck uses dotted CLR names, including nested classes. Metadata uses '+'.
        var name = path.Model;
        ITypeSymbol? type = compilation.GetTypeByMetadataName(name);
        while (type is null)
        {
            int dot = name.LastIndexOf('.');
            if (dot < 0) { break; }
            name = name[..dot] + "+" + name[(dot + 1)..];
            type = compilation.GetTypeByMetadataName(name);
        }
        foreach (var source in path.ItemSources)
        {
            var collection = Follow(type, source);
            type = Element(collection) ?? (IsCollection(collection) ? compilation.GetSpecialType(SpecialType.System_Object) : null);
        }
        return type;
    }
}

[Generator]
public sealed class BindingGenerator : ISourceGenerator
{
    public void Initialize(GeneratorInitializationContext context) { }

    public void Execute(GeneratorExecutionContext context)
    {
        if (!context.AdditionalFiles.Any(f => f.Path.EndsWith(".bindings.fleckmap", StringComparison.OrdinalIgnoreCase))) { return; }
        var code = new StringBuilder("""
            // <auto-generated/>
            #nullable enable
            namespace Sunfleck.Generated;
            internal static class FleckBindings
            {
                internal static void RegisterFleckBindings(this global::Sunfleck.App app)
                {
            """);
        code.AppendLine();
        var types = new BindingTypes(context.Compilation, context.CancellationToken);
        var contracts = new HashSet<string>(StringComparer.Ordinal);
        static string TypeName(ITypeSymbol type) =>
            type.WithNullableAnnotation(NullableAnnotation.NotAnnotated).ToDisplayString(SymbolDisplayFormat.FullyQualifiedFormat);
        void Register(ITypeSymbol type)
        {
            var name = TypeName(type);
            if (!contracts.Add(name)) { return; }
            if (BindingTypes.Pair(type) && type is INamedTypeSymbol { TypeArguments.Length: 2 } pair)
            {
                code.Append("        app.RegisterDictionaryItems<").Append(TypeName(pair.TypeArguments[0]))
                    .Append(", ").Append(TypeName(pair.TypeArguments[1])).AppendLine(">();");
            }
            else if (type.IsReferenceType && type.SpecialType is not (SpecialType.System_String or SpecialType.System_Object))
            {
                code.Append("        app.BindingMembers<").Append(name).Append(">()")
                    .AppendLine(types.Converted(type) ? ".RegisterScalar();" : ".Register();");
            }
        }
        var seen = new HashSet<(string, string, bool)>();
        void Emit(BindingPath binding, string owner, string name, string read, bool write)
        {
            if (!seen.Add((owner, name, write))) { return; }
            string setter = write ? "static (m, value) => " + read + " = value" : "null";
            code.Append("        app.BindingMembers<").Append(owner).Append(">().Member(")
                .Append(SymbolDisplay.FormatLiteral(name, true)).Append(", static m => ").Append(read).Append(", ")
                .Append(setter).Append(", ").Append(SymbolDisplay.FormatLiteral(binding.File, true))
                .Append(", ").Append(binding.Line).AppendLine(");");
        }
        foreach (var binding in BindingPath.Read(context.AdditionalFiles, context.CancellationToken))
        {
            var model = types.Model(binding);
            if (model is null) { continue; }
            Register(model);
            if (binding.Path is "" or "." || (binding.Path == "Value" && types.Scalar(model))) { continue; }
            string[] names = binding.Path.Split('.');
            if (!names.All(SyntaxFacts.IsValidIdentifier)) { continue; }
            for (int i = 0; i < names.Length; ++i)
            {
                var name = names[i];
                var property = BindingTypes.Property(model, name);
                var type = BindingTypes.MemberType(model, name);
                if (type is null && !BindingTypes.IsToolkitCommand(model, name)) { break; }
                if (BindingTypes.Pair(model) || BindingTypes.IsCollection(model))
                {
                    // Dictionary rows and view currency are provided by their adapters.
                    if (type is null) { break; }
                    model = type;
                    continue;
                }
                if (!model.IsReferenceType || type is { IsRefLikeType: true } or { TypeKind: TypeKind.Pointer or TypeKind.FunctionPointer }) { break; }
                if (BindingTypes.Element(type) is { } element) { Register(element); }
                if (type is { IsReferenceType: true } && types.Converted(type)) { Register(type); }
                var owner = TypeName(model);
                var read = "m.@" + name;
                var first = i;
                // A struct is a snapshot. Project its remaining path in a single
                // typed getter, without instantiating BindingMembers<TStruct>.
                if (i + 1 < names.Length && type is not null && types.Scalar(type))
                {
                    if (type.SpecialType == SpecialType.System_Object || type.TypeKind == TypeKind.Dynamic) { break; }
                    // Keep the named property for notifications and metadata.
                    Emit(binding, owner, name, read, false);
                    var conditional = false;
                    while (++i < names.Length)
                    {
                        var next = BindingTypes.MemberType(type, names[i]);
                        if (next is null) { type = null; break; }
                        if (type.OriginalDefinition.SpecialType == SpecialType.System_Nullable_T && names[i] == "Value")
                        {
                            conditional = true;
                        }
                        else
                        {
                            bool lifted = type.OriginalDefinition.SpecialType == SpecialType.System_Nullable_T && names[i] != "HasValue";
                            read += conditional || type.IsReferenceType || lifted ? "?.@" + names[i] : ".@" + names[i];
                            conditional = false;
                        }
                        type = next;
                    }
                    if (type is null) { break; }
                    --i;
                    name = string.Join(".", names, first, i - first + 1);
                }
                bool write = first == i && i == names.Length - 1 && binding.Writable &&
                    (property is null || property.SetMethod is { DeclaredAccessibility: Accessibility.Public, IsInitOnly: false });
                Emit(binding, owner, name, read, write);
                if (type is null) { break; }
                model = type;
            }
        }
        code.AppendLine("    }").AppendLine("}");
        context.AddSource("FleckBindings.g.cs", SourceText.From(code.ToString(), Encoding.UTF8));
    }
}

// Analyzers see the final compilation, including properties and commands emitted by Toolkit.
[DiagnosticAnalyzer(LanguageNames.CSharp)]
public sealed class BindingAnalyzer : DiagnosticAnalyzer
{
    private static DiagnosticDescriptor Rule(string id, string reason) =>
        new(id, "Fleck binding", "{0}.{1}: " + reason, "Fleck", DiagnosticSeverity.Error, true);
    private static readonly DiagnosticDescriptor Missing = Rule("FLK101", "model or readable public property not found");
    private static readonly DiagnosticDescriptor ReadOnly = Rule("FLK102", "two-way binding requires a public setter");
    private static readonly DiagnosticDescriptor Command = Rule("FLK103", "command binding requires ICommand or Sunfleck.Command");
    private static readonly DiagnosticDescriptor Mismatch = Rule("FLK104", "source type {2} is incompatible with {3}");
    private static readonly DiagnosticDescriptor Dynamic = Rule("FLK105", "cannot infer a static binding path. Declare the model or item type explicitly");
    public override ImmutableArray<DiagnosticDescriptor> SupportedDiagnostics => [Missing, ReadOnly, Command, Mismatch, Dynamic];

    public override void Initialize(AnalysisContext context)
    {
        context.ConfigureGeneratedCodeAnalysis(GeneratedCodeAnalysisFlags.None);
        context.EnableConcurrentExecution();
        context.RegisterCompilationAction(Analyze);
    }

    private static void Analyze(CompilationAnalysisContext context)
    {
        var types = new BindingTypes(context.Compilation, context.CancellationToken);
        foreach (var binding in BindingPath.Read(context.Options.AdditionalFiles, context.CancellationToken))
        {
            if (binding.Path.Length == 0) { continue; }
            var model = types.Model(binding);
            if (model is not null && (binding.Path == "." || binding.Path == "Value" && types.Scalar(model)))
            {
                if (binding.Writable || binding.Command)
                {
                    context.ReportDiagnostic(Diagnostic.Create(binding.Writable ? ReadOnly : Command,
                        binding.Location(), binding.Model, binding.Path));
                }
                continue;
            }
            ITypeSymbol? type = model;
            IPropertySymbol? property = null;
            bool projected = false;
            bool dynamicPath = model is null && binding.ItemSources.Length != 0;
            var names = binding.Path.Split('.');
            bool collectionProperty = false;
            for (var index = 0; index < names.Length; ++index)
            {
                var name = names[index];
                if (BindingTypes.IsCollection(type))
                {
                    property = null;
                    type = name switch
                    {
                        "CurrentItem" => BindingTypes.Element(type) ?? context.Compilation.GetSpecialType(SpecialType.System_Object),
                        "Count" or "Revision" => context.Compilation.GetSpecialType(SpecialType.System_Int64),
                        "CurrentPosition" => context.Compilation.GetSpecialType(SpecialType.System_Int32),
                        "IsCurrentBeforeFirst" or "IsCurrentAfterLast" => context.Compilation.GetSpecialType(SpecialType.System_Boolean),
                        _ => null
                    };
                    if (type is null) { break; }
                    if (index == names.Length - 1)
                    {
                        collectionProperty = true;
                        break;
                    }
                    if (name != "CurrentItem" || types.Scalar(type))
                    {
                        dynamicPath = true;
                        break;
                    }
                    continue;
                }
                if (type is { SpecialType: SpecialType.System_Object } or { TypeKind: TypeKind.Dynamic } ||
                    !SyntaxFacts.IsValidIdentifier(name))
                {
                    dynamicPath = true;
                    break;
                }
                if (type is not null && property is not null && types.Scalar(type)) { projected = true; }
                property = BindingTypes.Property(type, name);
                if (property is null) { break; }
                type = property.Type;
                if (type.IsRefLikeType || type.TypeKind is TypeKind.Pointer or TypeKind.FunctionPointer)
                {
                    dynamicPath = true;
                    break;
                }
            }
            DiagnosticDescriptor? error = null;
            if (dynamicPath) { error = Dynamic; }
            else if (!collectionProperty && property is null) { error = Missing; }
            else if (binding.Writable && (collectionProperty || projected ||
                property?.SetMethod is not { DeclaredAccessibility: Accessibility.Public, IsInitOnly: false }))
            {
                error = ReadOnly;
            }
            else if (binding.Command && !BindingTypes.Command(type!))
            {
                error = Command;
            }
            if (error is not null)
            {
                context.ReportDiagnostic(Diagnostic.Create(error, binding.Location(), binding.Model, binding.Path));
                continue;
            }
            var target = binding.Target;
            bool mismatch = target is "IsEnabled" or "IsExpanded" or "IsHitTestVisible" or "IsTabStop" &&
                type!.SpecialType != SpecialType.System_Boolean;
            if (target is "SelectedItem" or "SelectedValue" && binding.ItemsSource is not null &&
                BindingTypes.Element(BindingTypes.Follow(model, binding.ItemsSource)) is { } item &&
                item.SpecialType != SpecialType.System_Object &&
                type!.SpecialType != SpecialType.System_Object && type.ToDisplayString().TrimEnd('?') != "Sunfleck.PropertyModel")
            {
                if (binding.SelectedValuePath is { Length: > 0 } valuePath && valuePath != ".")
                {
                    // The row path has its own diagnostic at SelectedValuePath.
                    if (BindingTypes.Follow(item, valuePath) is not { } valueType) { continue; }
                    item = valueType;
                }
                var from = BindingTypes.Unwrap(item);
                var to = BindingTypes.Unwrap(type);
                bool Assignable(ITypeSymbol left, ITypeSymbol right)
                {
                    var conversion = context.Compilation.ClassifyConversion(left, right);
                    return conversion.IsIdentity || conversion.IsBoxing || conversion.IsImplicit && conversion.IsReference;
                }
                mismatch = !Assignable(from, to) && !Assignable(to, from);
                target += " (" + item.ToDisplayString() + ")";
            }
            if (mismatch)
            {
                context.ReportDiagnostic(Diagnostic.Create(Mismatch, binding.Location(), binding.Model, binding.Path,
                    type!.ToDisplayString(), target));
            }
        }
    }
}
