using System.ComponentModel;
using System.Globalization;
using System.Reflection;
using System.Runtime.InteropServices;
using System.Runtime.CompilerServices;
using System.Diagnostics.CodeAnalysis;

namespace Sunfleck;

/// <summary>A UI-thread model adapter. Dispose before releasing business state.</summary>
public sealed partial class PropertyModel : IDisposable
{
    private sealed class Entry : IDisposable
    {
        internal required Type SourceType;
        internal object? RawValue;
        internal required Func<object> Read;
        internal Action<object>? Write;
        internal PropertyModel? Parameter;
        internal ManagedPath? Path;
        internal uint State;
        internal ulong Revision;
        internal required Native.PropertyGet Get;
        internal Native.PropertySet? Set;
        internal nint Text;
        internal ComponentValues? TypedValue;
        internal CommandAdapter? Adapter;
        internal object? ChildObject;
        internal PropertyModel? ChildModel;
        internal GCHandle BrowserState;
        public void Dispose()
        {
            TypedValue?.Dispose(); TypedValue = null;
            Adapter?.Dispose();
            Parameter?.ReleaseOwned();
            Path?.Dispose();
            ReleaseChild(ChildModel);
            ChildModel = null;
            ChildObject = null;
            Marshal.FreeCoTaskMem(Text);
            Text = 0;
            if (BrowserState.IsAllocated) { BrowserState.Free(); }
        }
    }
    private static void ReleaseChild(PropertyModel? child)
    {
        if (child is { RowReferences: > 0 }) { child.App.ReleaseRow(child); }
        else { child?.ReleaseOwned(); }
    }

    private PropertyModel AcquireChild(object value, Type type)
    {
        var shared = App.AcquireRow(value, type);
        if (shared.RowReferences == 1 || !shared.Reaches(this, [])) { return shared; }

        // A back-reference cannot own its ancestor through the row cache.
        // Give just that segment its own adapter, released with its parent.
        App.ReleaseRow(shared);
        return App.CreateChild(value, declaredType: type);
    }

    private bool Reaches(PropertyModel target, HashSet<PropertyModel> visited)
    {
        if (this == target) { return true; }
        if (!visited.Add(this)) { return false; }
        foreach (var entry in entries.Values)
        {
            if (entry.ChildModel?.Reaches(target, visited) == true) { return true; }
        }
        return false;
    }
    private readonly Dictionary<string, Entry> entries = new(StringComparer.Ordinal);
    private sealed class ConverterEntry
    {
        internal required Native.BindingConvert Convert;
        internal PropertyModel? BackValue;
        internal Func<object?, IReadOnlyList<object?>>? ConvertBack;
        internal PropertyModel? Owner;
        internal List<PropertyModel>? BackValues;
        internal GCHandle BackState;
        internal ComponentValues? Output;
        internal GCHandle BrowserState;
    }
    private readonly List<ConverterEntry> converters = new();
    private bool hasTextFormatter;
    private bool hasSelectionResolver;
    private readonly object? sourceInstance;
    private object? parameterValue;
    private bool parameterCarrier;
    internal object? UnwrapParameter() => parameterCarrier ? parameterValue : this;

    // SelectedItem travels through the native selector as a row handle.
    // Use the CLR value of the preceding read, before any lossy text conversion.
    private void RegisterSelectionResolver()
    {
        if (hasSelectionResolver) { return; }
        AddConverter<PropertyModel?>("__SunfleckSelectedItem", inputs =>
        {
            var entry = entries[(string)inputs[0]!];
            var items = (PropertyModel?)inputs[1];
            if (entry.RawValue is PropertyModel model) { return model; }
            if (items?.observedRows is not { } rows) { return entry.ChildModel; }
            if (inputs[3] is string key && key.Length > 0 && key != ".")
            {
                return rows.FindKey(key, entry.SourceType, entry.RawValue, (PropertyModel?)inputs[2]);
            }
            return rows.FindScalar(entry.SourceType, entry.RawValue, (PropertyModel?)inputs[2]);
        });
        hasSelectionResolver = true;
    }

    // Keep the model handle or typed value for templates, selection and native
    // properties. Text targets can ask the originating adapter for its display string.
    private void RegisterTextFormatter()
    {
        if (hasTextFormatter) { return; }
        AddConverter<string>("__SunfleckDisplayText", inputs =>
        {
            var entry = entries[(string)inputs[0]!];
            var format = (string)inputs[1]!;
            return format.Length == 0 ? BindingValueConversion.Format(entry.RawValue, entry.SourceType)
                : string.Format(CultureInfo.CurrentCulture, format, entry.RawValue);
        });
        AddConverter<PropertyModel?>("__SunfleckRawValue", inputs =>
        {
            var entry = entries[(string)inputs[0]!];
            if (entry.RawValue is null) { return null; }
            // A model handle gives opaque parameters the same lifetime as their
            // binding. The command and converter adapters unwrap it at the edge.
            var carrier = entry.Parameter ??= App.CreatePropertyModel();
            carrier.parameterCarrier = true;
            carrier.parameterValue = entry.RawValue;
            return carrier;
        });
        AddConverter<double>("__SunfleckNumber", inputs =>
        {
            var raw = entries[(string)inputs[0]!].RawValue;
            if (raw is decimal amount && !Equals(inputs[1], "Slider") && decimal.Truncate(amount) != amount)
            {
                return double.NaN;
            }
            return raw is byte or sbyte or short or ushort or int or uint or long or ulong or decimal or float or double
                ? Convert.ToDouble(raw, CultureInfo.InvariantCulture) : double.NaN;
        });
        hasTextFormatter = true;
    }

    private TTarget ConverterTarget<TTarget>(object? value)
    {
        var type = typeof(TTarget);
        if (value is string text && type != typeof(string))
        {
            value = App.BindingTextConverters.GetValueOrDefault(type)?.Parse is { } parse
                ? parse(text) : BindingValueConversion.Parse(text, type);
        }
        else if (value is not null && value is not TTarget)
        {
            var target = Nullable.GetUnderlyingType(type) ?? type;
            value = target.IsEnum ? Enum.ToObject(target, value) : Convert.ChangeType(value, target, CultureInfo.CurrentCulture);
        }
        return (TTarget)value!;
    }

    /// <summary>Return one CLR value per input path, in declaration order. Throw FormatException to reject a draft.</summary>
    public unsafe PropertyModel AddMultiConverter<TTarget>(string name, Func<IReadOnlyList<object?>, TTarget> convert,
        Func<TTarget, IReadOnlyList<object?>> convertBack)
    {
        ArgumentNullException.ThrowIfNull(convertBack);
        AddConverter(name, convert);
        var entry = converters[^1];
        entry.Owner = this;
        entry.ConvertBack = value => convertBack(ConverterTarget<TTarget>(value));
        entry.BackValues = new();
        entry.BackState = GCHandle.Alloc(entry);
        var callback = (nint)(delegate* unmanaged[Cdecl]<nint, Native.PropertyValue*, uint, Native.PropertyValue*, Result>)&ConvertMultiBack;
        SunfleckException.Check(Native.SetMultiConvertBack(Handle, name, callback, GCHandle.ToIntPtr(entry.BackState)));
        return this;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static unsafe Result ConvertMultiBack(nint context, Native.PropertyValue* input, uint count, Native.PropertyValue* outputs)
    {
        var entry = (ConverterEntry)GCHandle.FromIntPtr(context).Target!;
        var app = entry.Owner!.App;
        app.EnterBindingCallback();
        try
        {
            var result = entry.ConvertBack!(ComponentValues.Decode(*input, null, app));
            if (result is null || result.Count != count) { return Result.InvalidArgument; }
            var carriers = entry.BackValues!;
            for (var i = 0; i < count; ++i)
            {
                // Keep CLR types (and typed nulls) intact through validation.
                // Each slot must outlive the callback without aliasing its peers.
                if (i == carriers.Count) { carriers.Add(app.CreatePropertyModel()); }
                var carrier = carriers[i];
                carrier.parameterCarrier = true;
                carrier.parameterValue = result[i];
                outputs[i] = new Native.PropertyValue { Kind = Native.ValueKind.Model, Command = carrier.Handle };
            }
            return Result.Ok;
        }
        catch (Exception error) when (error is FormatException or OverflowException or InvalidCastException or ArgumentException)
        {
            return Result.InvalidArgument;
        }
        catch (Exception error)
        {
            app.CaptureBindingError(error);
            return Result.InvalidState;
        }
        finally { app.ExitBindingCallback(); }
    }

    /// <summary>Register a reversible, single-input converter. Select TwoWay on bindings that write back.</summary>
    public PropertyModel AddConverter<TSource, TTarget>(string name, Func<TSource, TTarget> convert,
        Func<TTarget, TSource> convertBack)
    {
        ArgumentNullException.ThrowIfNull(convert);
        ArgumentNullException.ThrowIfNull(convertBack);
        AddConverter<TTarget>(name, values => convert((TSource)values.Single()!));
        var forward = converters[^1];
        AddConverter<PropertyModel?>("__SunfleckBack_" + name, values =>
        {
            var raw = convertBack(ConverterTarget<TTarget>(values.Single()));
            if (raw is null) { return null; }
            var carrier = forward.BackValue ??= App.CreatePropertyModel();
            carrier.parameterCarrier = true;
            carrier.parameterValue = raw;
            return carrier;
        });
        return this;
    }

    public unsafe PropertyModel AddConverter<T>(string name, Func<IReadOnlyList<object?>, T> convert)
    {
        ArgumentNullException.ThrowIfNull(convert);
        var type = typeof(T);
        var custom = App.BindingTextConverters.GetValueOrDefault(type);
        // Existing CLR display converters preserve the culture, null marker
        // and trailing zeros of decimal results. Decimal128 is the explicit
        // typed result for converters feeding a native decimal property.
        var kind = custom is null && type != typeof(decimal) && type != typeof(decimal?)
            ? SourceKind(type, null) : Native.ValueKind.String;
        if ((kind == Native.ValueKind.Model && type != typeof(PropertyModel)) ||
            (kind == Native.ValueKind.Command && type != typeof(Command)))
        {
            throw new ArgumentException("Return a PropertyModel or Command handle for a non-scalar converter result.", nameof(convert));
        }
        ConverterEntry? entry = null;
        entry = new ConverterEntry
        {
            Convert = (nint _, Native.PropertyValue* inputs, uint count, out Native.PropertyValue value) =>
            {
                value = default;
                App.EnterBindingCallback();
                try
                {
                    var values = new object?[count];
                    for (int i = 0; i < values.Length; ++i)
                        { values[i] = ComponentValues.Decode(inputs[i], null, App); }
                    var result = convert(values);
                    if (result is PropertyModel model) { App.CheckOwner(model.App); }
                    if (result is Command command) { App.CheckOwner(command.App); }
                    var output = kind switch
                    {
                        Native.ValueKind.String => new ComponentValues(Sunfleck.App.Utf8(custom is null
                            ? BindingValueConversion.Format(result, type) : custom.Format(result)), typeof(string)),
                        Native.ValueKind.Int when type == typeof(bool?) =>
                            new ComponentValues(result switch { false => 0, true => 1, _ => 2 }, typeof(int)),
                        Native.ValueKind.Int => new ComponentValues(Convert.ToInt64(result, CultureInfo.InvariantCulture), typeof(long)),
                        _ => new ComponentValues(result, type)
                    };
                    entry!.Output?.Dispose();
                    entry.Output = output;
                    value = output.Value;
                    return Result.Ok;
                }
                catch (Exception error) when (name.StartsWith("__SunfleckBack_", StringComparison.Ordinal) &&
                    error is FormatException or OverflowException or InvalidCastException or ArgumentException)
                {
                    return Result.InvalidArgument;
                }
                catch (Exception error)
                {
                    if (Native.ReadingCandidate() == 0) { App.CaptureBindingError(error); }
                    return Result.InvalidState;
                }
                finally { App.ExitBindingCallback(); }
            }
        };
        converters.EnsureCapacity(converters.Count + 1);
        name = Sunfleck.App.Utf8(name);
        if (OperatingSystem.IsBrowser()) { AddBrowserConverter(name, kind, entry); }
        else { SunfleckException.Check(Native.AddConverter(Handle, name, kind, entry.Convert, 0)); }
        converters.Add(entry);
        return this;
    }

    public PropertyModel AddMultiBinding(string path, string converter, params string[] inputs)
    {
        ArgumentNullException.ThrowIfNull(inputs);
        var pointers = new nint[inputs.Length];
        try
        {
            for (int i = 0; i < pointers.Length; ++i)
                { pointers[i] = Marshal.StringToCoTaskMemUTF8(Sunfleck.App.Utf8(inputs[i])); }
            App.CheckBindingResult(Native.AddMultiBinding(Handle, Sunfleck.App.Utf8(path),
                Sunfleck.App.Utf8(converter), pointers, (uint)pointers.Length));
        }
        finally { foreach (var pointer in pointers) { Marshal.FreeCoTaskMem(pointer); } }
        return this;
    }
    private readonly INotifyPropertyChanged? observable;
    private nint handle;
    internal App App { get; }
    internal nint Handle
    {
        get
        {
            _ = App.Handle;
            ObjectDisposedException.ThrowIf(handle == 0, this);
            return handle;
        }
    }

    internal PropertyModel(App app, object? model, [DynamicallyAccessedMembers(DynamicallyAccessedMemberTypes.PublicProperties)] Type? modelType,
        Type? itemType, Type? declaredType)
    {
        App = app;
        sourceInstance = model;
        SunfleckException.Check(Native.CreateModel(app.Handle, out handle));
        try
        {
            AddConverter<bool>("__SunfleckPath", inputs => ResolvePath((string)inputs[0]!));
            if (model is not null)
            {
                var actual = modelType ?? model.GetType();
                if (model is System.Collections.IEnumerable source &&
                    (itemType ?? (source as ICurrentItemSource)?.ElementType ??
                        app.CollectionItems.GetValueOrDefault(actual) ?? ItemType(actual)) is { } element)
                {
                    ObserveRows(source, element, null);
                    return;
                }
                if (!app.TryBindCompiled(this, model, actual, declaredType))
                {
                    if (!App.BindingReflectionEnabled || modelType is null)
                    {
                        throw new InvalidOperationException($"Missing compiled Fleck bindings for {actual}. Call RegisterFleckBindings before loading the model.");
                    }
                    ++app.ReflectedModels;
                    AddReflectedProperties(model, modelType, declaredType);
                }
                AttachValidation(model as INotifyDataErrorInfo);
                observable = model as INotifyPropertyChanged;
                if (observable is not null)
                {
                    observable.PropertyChanged += Changed;
                }
            }
        }
        catch
        {
            Dispose();
            throw;
        }
    }

    private void AddReflectedProperties(object model,
        [DynamicallyAccessedMembers(DynamicallyAccessedMemberTypes.PublicProperties)] Type modelType, Type? declaredType)
    {
        reflected = true;
        var properties = BindableProperties(modelType);
        if (App.BindingReflectionEnabled && declaredType is { IsInterface: true } && declaredType != modelType)
        {
            (reflectedInterfaces ??= []).Add(declaredType);
            var contract = BindableProperties(declaredType);
            properties = (App.Projection(modelType, declaredType) is null
                ? properties.Concat(contract) : contract.Concat(properties)).DistinctBy(p => p.Name);
        }
        foreach (var property in properties)
        {
            AddReflectedMember(model, property);
        }
    }

    public PropertyModel Add<T>(string path, Func<T> read, Action<T>? write = null,
        [CallerFilePath] string sourceUri = "", [CallerLineNumber] int sourceLine = 0)
    {
        ArgumentNullException.ThrowIfNull(read);
        AddCore(path, typeof(T), () => read()!, write is null ? null : value => write((T)value));
        SunfleckException.Check(Native.PropertySource(Handle, path, sourceUri, checked((uint)sourceLine), 1));
        return this;
    }

    public PropertyModel AddCommand(string path, Command command,
        [CallerFilePath] string sourceUri = "", [CallerLineNumber] int sourceLine = 0)
    {
        ArgumentNullException.ThrowIfNull(command);
        App.CheckOwner(command.App);
        Add(path, () => command, sourceUri: sourceUri, sourceLine: sourceLine);
        return SetCommandModes(path, command.ExecutionModes);
    }

    public void NotifyPropertyChanged(string? path = null)
    {
        var result = Native.NotifyProperty(Handle, Sunfleck.App.Utf8(path ?? ""));
        App.CheckBindingResult(result);
    }

    public void BeginUpdate() => SunfleckException.Check(Native.BeginModelUpdate(Handle));
    public void EndUpdate() => App.CheckBindingResult(Native.EndModelUpdate(Handle));

    public void Bind(Node node, PropertyTarget property, string path, PropertyBindingMode mode = PropertyBindingMode.Default,
        UpdateSourceTrigger trigger = UpdateSourceTrigger.Default, string stringFormat = "")
    {
        ArgumentNullException.ThrowIfNull(node);
        node.AttachModel(property, this, new Binding(path)
        {
            UpdateSourceTrigger = trigger, StringFormat = stringFormat
        }, mode);
        App.ReplaceBindingSource(node.DebugId, property);
    }

    private void Changed(object? sender, PropertyChangedEventArgs args)
    {
        if (!App.IsUiThread)
        {
            App.Post(() => Changed(sender, args));
            return;
        }
        // INotifyPropertyChanged may announce properties not exported by this adapter.
        if (handle != 0 && !pendingRelease && (string.IsNullOrEmpty(args.PropertyName) || entries.ContainsKey(args.PropertyName)))
        {
            NotifyPropertyChanged(args.PropertyName);
        }
    }

    private static bool IsWritable(PropertyInfo property) => property.SetMethod is { IsPublic: true } setter &&
        !setter.ReturnParameter.GetRequiredCustomModifiers().Contains(typeof(IsExternalInit));

    private static IEnumerable<PropertyInfo> BindableProperties(
        [DynamicallyAccessedMembers(DynamicallyAccessedMemberTypes.PublicProperties)] Type type)
    {
        var properties = type.GetProperties(BindingFlags.Public | BindingFlags.Instance).AsEnumerable();
        if (App.BindingReflectionEnabled && type.IsInterface)
        {
            properties = properties.Concat(type.GetInterfaces().SelectMany(parent => parent.GetProperties()));
        }
        return properties.Where(property => property.GetMethod is { IsPublic: true, IsStatic: false } &&
            property.GetIndexParameters().Length == 0 && !property.PropertyType.IsByRefLike &&
            !property.PropertyType.IsPointer && !property.PropertyType.IsFunctionPointer && !property.PropertyType.IsByRef)
            .DistinctBy(property => property.Name);
    }

    // The declared type determines the stable ABI kind, not whether the
    // property is discoverable. Change notification is optional for models.
    private static Native.ValueKind SourceKind(Type type, Type? itemType)
    {
        if (ComponentValues.TypedKind(type) is { } typed) { return typed; }
        if (type == typeof(bool)) { return Native.ValueKind.Bool; }
        if (type == typeof(Command) || StandardCommand(type)) { return Native.ValueKind.Command; }
        if (itemType is not null) { return Native.ValueKind.Model; }
        if (type == typeof(float) || type == typeof(double)) { return Native.ValueKind.Double; }
        if (type == typeof(bool?) || type == typeof(byte) || type == typeof(short) || type == typeof(int) ||
            type == typeof(long) || type == typeof(ushort) || type == typeof(uint) || type == typeof(sbyte))
        {
            return Native.ValueKind.Int;
        }
        return BindingValueConversion.IsText(type) ? Native.ValueKind.String : Native.ValueKind.Model;
    }

    private void AddCore(string path, Type type, Func<object> read, Action<object>? write)
    {
        var model = Handle;
        path = Sunfleck.App.Utf8(path);
        var converter = App.BindingTextConverters.GetValueOrDefault(type);
        var itemType = converter is null ? App.CollectionItems.GetValueOrDefault(type) ?? ItemType(type) : null;
        if (entries.ContainsKey(path))
        {
            throw new ArgumentException($"Duplicate binding path '{path}'.", nameof(path));
        }
        var kind = converter is null && (!App.CompiledScalars.Contains(type) || ComponentValues.TypedKind(type) == Native.ValueKind.Decimal)
            ? SourceKind(type, itemType) : Native.ValueKind.String;
        var typed = converter is null && ComponentValues.TypedKind(type) is not null;
        RegisterTextFormatter();
        RegisterSelectionResolver();
        Entry? entry = null;
        entry = new Entry
        {
            SourceType = type,
            Read = read,
            Write = write,
            Get = (nint _, out Native.PropertyValue value) =>
            {
                value = new Native.PropertyValue { Kind = kind };
                App.EnterBindingCallback();
                try
                {
                    ++App.BindingReads;
                    var result = read();
                    entry!.RawValue = result;
                    uint state = (result is null ? 1u : 0u) | (entry.Path?.Unavailable == true ? 2u : 0u);
                    var revision = entry.Path?.Revision ?? 0;
                    if (entry.State != state || entry.Revision != revision)
                    {
                        SunfleckException.Check(Native.PropertyContract(model, path, null, null, null, state, revision));
                        entry.State = state;
                        entry.Revision = revision;
                    }
                    if (entry.Path?.Unavailable == true)
                    {
                        if (kind == Native.ValueKind.String)
                        {
                            Marshal.FreeCoTaskMem(entry.Text);
                            entry.Text = Marshal.StringToCoTaskMemUTF8("");
                            value.Text = entry.Text;
                        }
                        return Result.Ok;
                    }
                    if (typed) {
                        var next = new ComponentValues(result, type);
                        entry!.TypedValue?.Dispose(); entry.TypedValue = next; value = next.Value;
                        return Result.Ok;
                    }
                    switch (kind)
                    {
                        case Native.ValueKind.String:
                            var formatted = result is null && observedRows is not null && path == "CurrentItem"
                                ? "" : converter is null ? BindingValueConversion.Format(result, type) : converter.Format(result);
                            var text = Marshal.StringToCoTaskMemUTF8(Sunfleck.App.Utf8(formatted));
                            Marshal.FreeCoTaskMem(entry!.Text);
                            entry.Text = text;
                            value.Text = text;
                            break;
                        case Native.ValueKind.Bool:
                            value.Integer = result is true ? 1 : 0;
                            break;
                        case Native.ValueKind.Int when type == typeof(bool?):
                            // The checkbox uses the integer Value slot for all three states.
                            value.Integer = result switch { false => 0, true => 1, _ => 2 };
                            break;
                        case Native.ValueKind.Command:
                            if (StandardCommand(type))
                            {
                                entry!.Adapter ??= new CommandAdapter(App);
                                value.Command = entry.Adapter.Bind((System.Windows.Input.ICommand?)result);
                                break;
                            }
                            if (result is not Command command) { return Result.InvalidArgument; }
                            App.CheckOwner(command.App);
                            value.Command = command.BindingHandle;
                            break;
                        case Native.ValueKind.Model:
                            if (result is PropertyModel explicitModel) { App.CheckOwner(explicitModel.App); value.Command = explicitModel.Handle; }
                            else {
                                var self = result is not null && ReferenceEquals(result, RowObject) &&
                                    RowKey.Projection == App.Projection(result.GetType(), type);
                                if (!ReferenceEquals(entry!.ChildObject, result)) {
                                    var previous = entry.ChildModel;
                                    var next = result is null || self ? null : itemType is null
                                        ? AcquireChild(result, type) : App.CreateChild(result, itemType);
                                    entry.ChildObject = result;
                                    entry.ChildModel = next;
                                    ReleaseChild(previous);
                                }
                                value.Command = self ? Handle : entry!.ChildModel?.Handle ?? 0;
                            }
                            break;
                        case Native.ValueKind.Double:
                            value.Number = Convert.ToDouble(result, CultureInfo.InvariantCulture);
                            break;
                        default:
                            value.Integer = Convert.ToInt64(result, CultureInfo.InvariantCulture);
                            break;
                    }
                    return Result.Ok;
                }
                catch (Exception error)
                {
                    if (Native.ReadingCandidate() == 0) { App.CaptureBindingError(error); }
                    return Result.InvalidState;
                }
                finally
                {
                    App.ExitBindingCallback();
                }
            },
            Set = write is null || kind == Native.ValueKind.Command || itemType is not null
                ? null : (nint _, in Native.PropertyValue value) =>
            {
                App.EnterBindingCallback();
                try
                {
                    object? converted;
                    try
                    {
                        if (value.Kind == Native.ValueKind.Model)
                        {
                            var row = value.Command == 0 ? null : App.ResolveComponentModel(value.Command);
                            converted = row is { parameterCarrier: true } ? row.parameterValue :
                                type == typeof(PropertyModel) ? row : row?.RowObject;
                            if (converted is null && type.IsValueType && Nullable.GetUnderlyingType(type) is null)
                            {
                                return row is { parameterCarrier: true } ? Result.InvalidArgument : Result.Ok;
                            }
                            if (converted is not null && !(Nullable.GetUnderlyingType(type) ?? type).IsInstanceOfType(converted))
                            {
                                return Result.InvalidArgument;
                            }
                            if (converted is null && entry!.RawValue is null && App.CaptureProposal is null) { return Result.Ok; }
                        }
                        else if (value.Kind == Native.ValueKind.String)
                        {
                            var text = Marshal.PtrToStringUTF8(value.Text)!;
                            if (converter is { Parse: null }) { return Result.InvalidArgument; }
                            var target = type == typeof(object) ? entry!.RawValue?.GetType() ?? type : type;
                            converted = converter is null ? BindingValueConversion.Parse(text, target) : converter.Parse!(text);
                            if (Equals(converted, entry!.RawValue) && App.CaptureProposal is null) { return Result.Ok; }
                        }
                        else if (kind is Native.ValueKind.String or Native.ValueKind.Decimal && value.Kind is Native.ValueKind.Int or Native.ValueKind.Double)
                        {
                            var target = Nullable.GetUnderlyingType(type) ?? (type == typeof(object) ? entry!.RawValue?.GetType() : null) ?? type;
                            converted = value.Kind == Native.ValueKind.Double
                                ? Convert.ChangeType(value.Number, target, CultureInfo.InvariantCulture)
                                : Convert.ChangeType(value.Integer, target, CultureInfo.InvariantCulture);
                            if (Equals(converted, entry!.RawValue) && App.CaptureProposal is null) { return Result.Ok; }
                        }
                        else
                        {
                            converted = typed ? ComponentValues.Decode(value, type, App) : kind switch
                            {
                                Native.ValueKind.Model => value.Command == 0 ? null : type == typeof(PropertyModel)
                                    ? App.ResolveComponentModel(value.Command) : App.ResolveComponentModel(value.Command).RowObject,
                                Native.ValueKind.Bool => value.Integer != 0,
                                Native.ValueKind.Int when type == typeof(bool?) => value.Integer switch
                                {
                                    0 => false,
                                    1 => true,
                                    2 => null,
                                    _ => throw new ArgumentOutOfRangeException(nameof(value))
                                },
                                Native.ValueKind.Double => Convert.ChangeType(value.Number, type, CultureInfo.InvariantCulture),
                                _ => Convert.ChangeType(value.Integer, type, CultureInfo.InvariantCulture)
                            };
                        }
                    }
                    catch (Exception error) when (error is FormatException or OverflowException or ArgumentException or NotSupportedException or InvalidCastException)
                    {
                        // A rejected edit is a validation failure, not an exception from the user's setter.
                        return Result.InvalidArgument;
                    }
                    if (converted is double number && !double.IsFinite(number)) { return Result.InvalidArgument; }
                    if (converted is float single && (!float.IsFinite(single) ||
                        (value.Kind == Native.ValueKind.Double && value.Number != 0 && single == 0)))
                    {
                        return Result.InvalidArgument;
                    }
                    if (Native.ReadingCandidate() == 2)
                    {
                        if (App.CaptureProposal is not { } capture) { return Result.InvalidState; }
                        capture(this, path, converted);
                        return Result.Ok;
                    }
                    write(converted!);
                    ++App.BindingWrites;
                    return Result.Ok;
                }
                catch (Exception error)
                {
                    App.CaptureBindingError(error);
                    return Result.InvalidState;
                }
                finally
                {
                    App.ExitBindingCallback();
                }
            }
        };
        var descriptor = new Native.ModelProperty
        {
            Size = (uint)Marshal.SizeOf<Native.ModelProperty>(), Version = 1,
            Path = path, Kind = kind, Get = entry.Get, Set = entry.Set
        };
        try
        {
            entries.EnsureCapacity(entries.Count + 1);
            if (OperatingSystem.IsBrowser()) { AddBrowserProperty(model, path, kind, entry); }
            else { SunfleckException.Check(Native.AddProperty(model, in descriptor)); }
            entries.Add(path, entry);
            SunfleckException.Check(Native.PropertyContract(model, path, DescribeClrType(type) ?? type.Name,
                itemType is null ? null : DescribeClrType(itemType), DescribeItemKind(itemType, App),
                (converter is null ? kind == Native.ValueKind.String && !BindingValueConversion.CanParse(type)
                    : converter.Parse is null) ? 4u : 0u, 0));
        }
        catch
        {
            entry.Dispose();
            throw;
        }
    }

    public void Dispose()
    {
        if (handle == 0 || pendingRelease || RowReferences != 0)
        {
            return;
        }
        using var cleanup = new App.ReferenceCleanup(App);
        App.RemovePropertyModel(cleanup.Destroy(ref handle, Native.DestroyModel));
        DetachValidation();
        DetachTextCollection();
        observedRows?.Dispose();
        observedRows = null;
        RowKey = default;
        if (observable is not null)
        {
            observable.PropertyChanged -= Changed;
        }
        foreach (var entry in entries.Values)
        {
            entry.Dispose();
        }
        entries.Clear();
        foreach (var converter in converters)
        {
            converter.BackValue?.ReleaseOwned();
            if (converter.BackValues is { } carriers)
            {
                foreach (var carrier in carriers) { carrier.ReleaseOwned(); }
            }
            if (converter.BackState.IsAllocated) { converter.BackState.Free(); }
            converter.Output?.Dispose();
            if (converter.BrowserState.IsAllocated) { converter.BrowserState.Free(); }
        }
        converters.Clear();
    }
}
