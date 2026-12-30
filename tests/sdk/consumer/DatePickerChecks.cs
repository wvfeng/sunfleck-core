using Sunfleck;

internal static class DatePickerChecks
{
    private static void CheckWeekdays(Node grid, string expected)
    {
        for (var column = 0; column < expected.Length; column++)
        {
            if (grid.GetChild(TreeKind.Visual, (uint)column).Text != expected[column].ToString())
            {
                throw new Exception($"Unexpected weekday in column {column}.");
            }
        }
    }

    public static void Run()
    {
        using var app = new App(Renderer.Software, headless: true);
        var first = new DateOnly(2000, 1, 1);
        var last = new DateOnly(2100, 12, 31);
        var leap = new DateOnly(2000, 2, 29);
        var date = new DatePicker(app, new DatePickerOptions(Minimum: first, Maximum: last));
        if (date.Value != null || date.Button == null || date.Popup == null || date.IsOpen)
        {
            throw new Exception("The nullable popup did not start empty and closed.");
        }
        CheckWeekdays(date.Grid, "一二三四五六日");
        app.SetRoot(date.Root);
        app.OpenWindow();
        var host = new HostedSurface(app);
        host.Resize(480, 420);
        host.Focus(true);
        app.Poll();
        date.Editor.Focus();
        date.Edit("2000-02-29");
        if (!date.TryCommit() || date.Value != leap)
        {
            throw new Exception("A leap century was rejected.");
        }
        foreach (var invalid in new[] { "2100-02-29", "2000-13-01", "1999-12-31", "2101-01-01" })
        {
            date.Edit(invalid);
            if (date.TryCommit() || !date.HasError || date.Editor.Text != invalid || date.Value != leap)
            {
                throw new Exception($"Invalid date changed the committed value: {invalid}");
            }
            date.Cancel();
            if (date.HasError || date.Editor.Text != "2000-02-29")
            {
                throw new Exception("Cancel did not discard the invalid draft.");
            }
        }
        if (!host.KeyDown(FunctionKey.F4) || !date.IsOpen ||
            !host.KeyDown(InputKey.PageDown, KeyModifiers.Ctrl) || date.Cursor != new DateOnly(2001, 2, 28) ||
            !host.KeyDown(InputKey.Escape) || date.IsOpen || date.Value != leap)
        {
            throw new Exception("Date keyboard navigation or cancellation failed.");
        }
        date.Open();
        date.Navigate(days: 1);
        if (date.Cursor != new DateOnly(2000, 3, 1) || date.Value != leap || !date.TryCommit() ||
            date.Value != new DateOnly(2000, 3, 1))
        {
            throw new Exception("The cursor and committed date were not independent.");
        }
        date.Value = last;
        date.Navigate(months: 1);
        if (date.Cursor != last)
        {
            throw new Exception("Navigation exceeded the date range.");
        }
        date.Cancel();
        date.Edit("");
        if (!date.TryCommit() || date.Value.HasValue)
        {
            throw new Exception("Could not clear a nullable date.");
        }

        using var embedded = new App(Renderer.Software, headless: true);
        var calendar = new Calendar(embedded, new DatePickerOptions(first, first, last, false, DayOfWeek.Sunday));
        CheckWeekdays(calendar.Grid, "日一二三四五六");
        embedded.SetRoot(calendar.Root);
        embedded.OpenWindow();
        embedded.Poll();
        calendar.Edit("");
        if (!calendar.IsOpen || calendar.Button != null || calendar.Popup != null ||
            calendar.TryCommit() || calendar.Value != first)
        {
            throw new Exception("The inline required calendar accepted an empty date.");
        }
        calendar.Cancel();
        calendar.Value = leap;
        if (calendar.Editor.Text != "2000-02-29")
        {
            throw new Exception("Calendar date did not reach the editor.");
        }
    }
}
