using System.Globalization;
using System.Runtime.InteropServices;

namespace Sunfleck;

internal static unsafe partial class Native
{
    [DllImport(Library, EntryPoint = "ui_decimal_parse", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result DecimalParse([MarshalAs(UnmanagedType.LPUTF8Str)] string text, out Decimal128 value);

    [DllImport(Library, EntryPoint = "ui_decimal_compare", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result DecimalCompare(in Decimal128 left, in Decimal128 right, out int order);

    [DllImport(Library, EntryPoint = "ui_decimal_format", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result DecimalFormat(in Decimal128 value, byte* buffer, nuint capacity, nuint* required);
}

/// <summary>Native ui_decimal interchange bits in IEEE decimal128 BID format.
/// Equality compares bits. Use CompareTo for numeric equality. Text bindings
/// use invariant notation and preserve up to 34 significant digits.</summary>
[StructLayout(LayoutKind.Sequential)]
public readonly record struct Decimal128(ulong High, ulong Low) : IComparable<Decimal128>
{
    public int CompareTo(Decimal128 other)
    {
        SunfleckException.Check(Native.DecimalCompare(this, other, out var order));
        return order;
    }

    /// <summary>Parse invariant decimal text exactly using the native decimal128 runtime.</summary>
    public static Decimal128 Parse(string text)
    {
        SunfleckException.Check(Native.DecimalParse(App.Utf8(text), out var value));
        return value;
    }

    public static Decimal128 FromDecimal(decimal value) => Parse(value.ToString(CultureInfo.InvariantCulture));

    /// <summary>Return invariant decimal text independent of the current UI culture.</summary>
    public override unsafe string ToString()
    {
        const int capacity = 48; // UI_DECIMAL_TEXT_CAPACITY
        byte* buffer = stackalloc byte[capacity];
        SunfleckException.Check(Native.DecimalFormat(in this, buffer, capacity, null));
        return Marshal.PtrToStringUTF8((nint)buffer)!;
    }

    /// <summary>Convert exactly. Values outside the CLR range or precision cause OverflowException.</summary>
    public decimal ToDecimal() => BindingValueConversion.ParseDecimal(ToString(), CultureInfo.InvariantCulture);

    public bool TryToDecimal(out decimal value)
    {
        try
        {
            value = ToDecimal();
            return true;
        }
        catch (Exception error) when (error is OverflowException or FormatException or SunfleckException)
        {
            value = default;
            return false;
        }
    }
}
