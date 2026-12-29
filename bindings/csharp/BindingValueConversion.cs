using System.ComponentModel;
using System.Globalization;

namespace Sunfleck;

public sealed partial class App
{
    internal sealed record TextConverter(Func<object?, string> Format, Func<string, object?>? Parse);
    internal readonly Dictionary<Type, TextConverter> BindingTextConverters = [];

    /// <summary>Override the text representation of a CLR type for this App before creating models.
    /// Omit parse for a read-only representation. Delegates also work without reflection.</summary>
    public void RegisterBindingTextConverter<T>(Func<T, string> format, Func<string, T>? parse = null)
    {
        ArgumentNullException.ThrowIfNull(format);
        _ = Handle;
        if (propertyModels.Count != 0)
        {
            throw new InvalidOperationException("Register text converters before loading models.");
        }
        BindingTextConverters[typeof(T)] = new(value => format((T)value!),
            parse is null ? null : text => parse(text));
    }
}

// Keep the CLR value on the managed side. Only the formatted text crosses the ABI.
internal static class BindingValueConversion
{
    internal static bool IsText(Type type) => type.IsValueType || type == typeof(string) || type == typeof(object) ||
        type == typeof(Uri) || type == typeof(Version) ||
        (App.BindingReflectionEnabled && type.IsDefined(typeof(TypeConverterAttribute), true));

    internal static string Format(object? value, Type type)
    {
        if (value is null) { return ""; }
        var culture = CultureInfo.CurrentCulture;
        switch (value)
        {
            case string text: return text;
            case DateTime date: return date.ToString("O", CultureInfo.InvariantCulture);
            case DateTimeOffset offset: return offset.ToString("O", CultureInfo.InvariantCulture);
            case DateOnly date: return date.ToString("O", CultureInfo.InvariantCulture);
            case TimeOnly time: return time.ToString("O", CultureInfo.InvariantCulture);
            case TimeSpan span: return span.ToString("c", CultureInfo.InvariantCulture);
            case Guid id: return id.ToString("D");
            case IConvertible: return Convert.ToString(value, culture) ?? "";
        }
        if (App.BindingReflectionEnabled)
        {
            var converter = TypeDescriptor.GetConverter(Nullable.GetUnderlyingType(type) ?? value.GetType());
            if (converter.CanConvertTo(typeof(string)))
            {
                return converter.ConvertToString(null, culture, value) ?? "";
            }
        }
        return Convert.ToString(value, culture) ?? "";
    }

    internal static bool CanParse(Type type)
    {
        type = Nullable.GetUnderlyingType(type) ?? type;
        if (type.IsEnum || type.IsPrimitive ||
            type == typeof(string) || type == typeof(object) || type == typeof(decimal) ||
            type == typeof(Guid) || type == typeof(DateTime) || type == typeof(DateTimeOffset) ||
            type == typeof(DateOnly) || type == typeof(TimeOnly) || type == typeof(TimeSpan) ||
            type == typeof(Uri) || type == typeof(Version))
        {
            return true;
        }
        return App.BindingReflectionEnabled && TypeDescriptor.GetConverter(type).CanConvertFrom(typeof(string));
    }

    internal static object? Parse(string text, Type type)
    {
        if (type == typeof(string) || type == typeof(object)) { return text; }
        if (Nullable.GetUnderlyingType(type) is { } underlying)
        {
            if (text.Length == 0) { return null; }
            type = underlying;
        }
        var culture = CultureInfo.CurrentCulture;
        if (type == typeof(decimal)) { return decimal.Parse(text, NumberStyles.Number | NumberStyles.AllowExponent, culture); }
        if (type == typeof(double) || type == typeof(float))
        {
            // Preserve legacy invariant decimal input without interpreting a
            // culture's group separator as part of a different number.
            if (!double.TryParse(text, NumberStyles.Float, culture, out var value))
            {
                value = double.Parse(text, NumberStyles.Float, CultureInfo.InvariantCulture);
            }
            if (type == typeof(double)) { return value; }
            if (value != 0 && (float)value == 0) { throw new OverflowException(); }
            return (float)value;
        }
        if (type == typeof(Guid)) { return Guid.Parse(text); }
        if (type == typeof(DateTime)) { return DateTime.Parse(text, culture, DateTimeStyles.RoundtripKind); }
        if (type == typeof(DateTimeOffset)) { return DateTimeOffset.Parse(text, culture); }
        if (type == typeof(DateOnly)) { return DateOnly.Parse(text, culture); }
        if (type == typeof(TimeOnly)) { return TimeOnly.Parse(text, culture); }
        if (type == typeof(TimeSpan)) { return TimeSpan.Parse(text, culture); }
        if (type == typeof(Uri)) { return new Uri(text, UriKind.RelativeOrAbsolute); }
        if (type == typeof(Version)) { return Version.Parse(text); }
        if (type == typeof(nint)) { return nint.Parse(text, culture); }
        if (type == typeof(nuint)) { return nuint.Parse(text, culture); }
        if (type.IsEnum) { return Enum.Parse(type, text, true); }
        if (type.IsPrimitive) { return Convert.ChangeType(text, type, culture); }
        if (App.BindingReflectionEnabled)
        {
            var converter = TypeDescriptor.GetConverter(type);
            if (converter.CanConvertFrom(typeof(string)))
            {
                return converter.ConvertFromString(null, culture, text);
            }
        }
        throw new NotSupportedException($"Register a text converter for {type} to enable editing.");
    }
}
