using System.Runtime.InteropServices;

namespace Sunfleck;

/// <summary>Dates are inclusive Gregorian calendar days, without a time or time zone.</summary>
public sealed record DatePickerOptions(DateOnly? Value = null, DateOnly? Minimum = null,
    DateOnly? Maximum = null, bool Nullable = true, DayOfWeek FirstDayOfWeek = (DayOfWeek)(-1));

/// <summary>An editable civil date with a popup calendar. Attach Root to a panel or window.</summary>
public class DatePicker
{
    public DatePicker(App app, DatePickerOptions? options = null) : this(app, options, false) { }

    private protected DatePicker(App app, DatePickerOptions? options, bool inline)
    {
        ArgumentNullException.ThrowIfNull(app);
        options ??= new DatePickerOptions();
        var settings = new Native.DateOptions
        {
            Size = (uint)Marshal.SizeOf<Native.DateOptions>(),
            Version = 1,
            Nullable = options.Nullable ? 1u : 0u,
            FirstDayOfWeek = options.FirstDayOfWeek == (DayOfWeek)(-1) ? uint.MaxValue : (uint)options.FirstDayOfWeek,
            Minimum = new(options.Minimum),
            Maximum = new(options.Maximum),
            Value = new(options.Value)
        };
        nint root;
        var result = inline ? Native.CreateCalendar(app.Handle, in settings, out root)
                            : Native.CreateDatePicker(app.Handle, in settings, out root);
        SunfleckException.Check(result);
        Root = new Node(app, root);
        var state = State;
        Editor = new Node(app, state.Editor);
        Button = state.Button == 0 ? null : new Node(app, state.Button);
        Popup = state.Popup == 0 ? null : new Node(app, state.Popup);
        CalendarPanel = new Node(app, state.Calendar);
        Grid = new Node(app, state.Grid);
    }

    public Node Root { get; }
    public Node Editor { get; }
    public Node? Button { get; }
    public Node? Popup { get; }
    public Node CalendarPanel { get; }
    public Node Grid { get; }
    public DateOnly? Value
    {
        get => State.Value.ToDate();
        set => Root.App.CheckBindingResult(Native.SelectDate(Root.Handle, new(value)));
    }
    public DateOnly Cursor => State.Cursor.ToDate()!.Value;
    public bool IsOpen => State.Open != 0;
    public bool HasError => State.Invalid != 0;

    private Native.DateState State
    {
        get
        {
            SunfleckException.Check(Native.GetDateState(Root.Handle, out var state));
            return state;
        }
    }

    public void Edit(string draft) => Root.App.CheckBindingResult(Native.EditDate(Root.Handle, App.Utf8(draft)));
    public void Open() => Root.App.CheckBindingResult(Native.OpenDate(Root.Handle));
    public void Navigate(int months = 0, int days = 0)
        => Root.App.CheckBindingResult(Native.NavigateDate(Root.Handle, months, days));
    public void Cancel() => Root.App.CheckBindingResult(Native.FinishDate(Root.Handle, 0));

    public bool TryCommit()
    {
        var result = Native.FinishDate(Root.Handle, 1);
        if (result == Result.InvalidArgument)
        {
            return false;
        }
        Root.App.CheckBindingResult(result);
        return true;
    }
}

/// <summary>An inline calendar with an editable date. It has no toggle button or popup.</summary>
public sealed class Calendar : DatePicker
{
    public Calendar(App app, DatePickerOptions? options = null) : base(app, options, true) { }
}

internal static partial class Native
{
    [StructLayout(LayoutKind.Sequential)]
    internal readonly struct CalendarDate(DateOnly? value)
    {
        internal readonly uint Year = (uint)(value?.Year ?? 0);
        internal readonly uint Month = (uint)(value?.Month ?? 0);
        internal readonly uint Day = (uint)(value?.Day ?? 0);

        internal DateOnly? ToDate() => Year == 0 ? null : new DateOnly((int)Year, (int)Month, (int)Day);
    }

    [StructLayout(LayoutKind.Sequential)]
    internal struct DateOptions
    {
        internal uint Size, Version, Nullable, FirstDayOfWeek;
        internal CalendarDate Minimum, Maximum, Value;
    }

    [StructLayout(LayoutKind.Sequential)]
    internal struct DateState
    {
        internal nint Editor, Button, Popup, Calendar, Grid;
        internal CalendarDate Value, Cursor;
        internal uint Open, Invalid;
    }

    [DllImport(Library, EntryPoint = "ui_date_picker_create", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result CreateDatePicker(nint app, in DateOptions options, out nint root);
    [DllImport(Library, EntryPoint = "ui_calendar_create", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result CreateCalendar(nint app, in DateOptions options, out nint root);
    [DllImport(Library, EntryPoint = "ui_date_picker_get_state", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result GetDateState(nint root, out DateState state);
    [DllImport(Library, EntryPoint = "ui_date_picker_select", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result SelectDate(nint root, CalendarDate value);
    [DllImport(Library, EntryPoint = "ui_date_picker_edit", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result EditDate(nint root, [MarshalAs(UnmanagedType.LPUTF8Str)] string draft);
    [DllImport(Library, EntryPoint = "ui_date_picker_open", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result OpenDate(nint root);
    [DllImport(Library, EntryPoint = "ui_date_picker_navigate", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result NavigateDate(nint root, int months, int days);
    [DllImport(Library, EntryPoint = "ui_date_picker_finish", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result FinishDate(nint root, uint commit);
}
