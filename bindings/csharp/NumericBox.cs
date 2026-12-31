using System.Globalization;
using System.Runtime.InteropServices;

namespace Sunfleck;

public sealed record NumericBoxOptions(decimal? Minimum = null, decimal? Maximum = null, decimal Step = 1m,
    bool Nullable = false, int DisplayDigits = -1, CultureInfo? Culture = null);

/// <summary>A decimal editor with a separate draft and committed value.</summary>
public sealed class NumericBox
{
    public Node Editor { get; }

    public NumericBox(App app, NumericBoxOptions? options = null)
    {
        Editor = app.CreateNode(NodeKind.TextBox);
        Configure(options ?? new());
    }

    public NumericBox(Node editor)
    {
        Editor = editor;
        _ = ExactValue;
    }

    public void Configure(NumericBoxOptions options)
    {
        var separator = (options.Culture ?? CultureInfo.CurrentCulture).NumberFormat.NumberDecimalSeparator;
        if (separator is not ("." or ","))
        {
            throw new ArgumentException("NumericBox supports dot and comma decimal separators.", nameof(options));
        }
        var native = new Native.NumericOptions
        {
            Size = (uint)Marshal.SizeOf<Native.NumericOptions>(), Version = 1,
            Minimum = Decimal128.FromDecimal(options.Minimum ?? 0m), Maximum = Decimal128.FromDecimal(options.Maximum ?? 0m),
            HasMinimum = options.Minimum.HasValue ? 1u : 0u, HasMaximum = options.Maximum.HasValue ? 1u : 0u,
            Step = Decimal128.FromDecimal(options.Step), Nullable = options.Nullable ? 1u : 0u,
            Digits = options.DisplayDigits, Separator = options.Culture != null
                ? (byte)separator[0] : (byte)(separator == "," ? 1 : 0)
        };
        SunfleckException.Check(Native.NumericConfigure(Editor.Handle, in native));
    }

    public Decimal128? ExactValue
    {
        get
        {
            SunfleckException.Check(Native.NumericValue(Editor.Handle, out var number, out var present));
            return present == 0 ? null : number;
        }
    }
    public decimal? Value => ExactValue?.ToDecimal();
    public void Edit(string draft) => SunfleckException.Check(Native.NumericEdit(Editor.Handle, App.Utf8(draft)));
    public void Step(int direction) => SunfleckException.Check(Native.NumericStep(Editor.Handle, direction));
    public bool TryCommit()
    {
        var status = Native.NumericFinish(Editor.Handle, 1);
        if (status == Result.InvalidArgument)
        {
            return false;
        }
        SunfleckException.Check(status);
        return true;
    }
    public void Cancel() => SunfleckException.Check(Native.NumericFinish(Editor.Handle, 0));
}

internal static unsafe partial class Native
{
    [StructLayout(LayoutKind.Sequential)]
    internal struct NumericOptions
    {
        internal uint Size, Version;
        internal Decimal128 Minimum, Maximum, Step;
        internal uint HasMinimum, HasMaximum, Nullable;
        internal int Digits;
        internal byte Separator;
    }
    [DllImport(Library, EntryPoint = "ui_numeric_box_configure", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result NumericConfigure(nint node, in NumericOptions options);
    [DllImport(Library, EntryPoint = "ui_numeric_box_value", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result NumericValue(nint node, out Decimal128 value, out uint present);
    [DllImport(Library, EntryPoint = "ui_numeric_box_edit", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result NumericEdit(nint node, [MarshalAs(UnmanagedType.LPUTF8Str)] string text);
    [DllImport(Library, EntryPoint = "ui_numeric_box_step", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result NumericStep(nint node, int direction);
    [DllImport(Library, EntryPoint = "ui_numeric_box_finish", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result NumericFinish(nint node, uint commit);
}
