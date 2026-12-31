using System.Globalization;
using Sunfleck;

internal static class RegionalSettingsChecks
{
    public static void Run()
    {
        using var app = new App(Renderer.Software, headless: true);
        app.Culture = CultureInfo.GetCultureInfo("en-US");
        var day = new DatePicker(app, new(Value: new DateOnly(2024, 2, 29)));
        var amount = new NumericBox(app);
        if (day.Editor.Text != "02/29/2024" || day.Grid.GetChild(TreeKind.Visual, 0).Text != "Su")
        {
            throw new InvalidOperationException("Default date region");
        }
        amount.Edit("1.75");
        try
        {
            app.Culture = CultureInfo.GetCultureInfo("fr-FR");
            throw new InvalidOperationException("Changed culture during a pending draft");
        }
        catch (SunfleckException e) when (e.Result == Result.InvalidState)
        {
        }
        if (!amount.TryCommit() || amount.Value != 1.75m)
        {
            throw new InvalidOperationException("Lost numeric draft");
        }
        day.Root.Culture = CultureInfo.GetCultureInfo("en-GB");
        app.Culture = CultureInfo.GetCultureInfo("de-DE");
        if (day.Editor.Text != "29/02/2024" || amount.Editor.Text != "1,75" || amount.Editor.Culture?.Name != "de-DE")
        {
            throw new InvalidOperationException("Region precedence");
        }
        day.Root.Culture = null;
        day.Edit("31.12.2024");
        if (!day.TryCommit() || day.Value != new DateOnly(2024, 12, 31))
        {
            throw new InvalidOperationException("Localized date parsing");
        }
    }
}
