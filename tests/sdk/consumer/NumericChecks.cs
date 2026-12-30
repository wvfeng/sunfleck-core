using System.Globalization;
using Sunfleck;

internal static class NumericChecks
{
    private static void NumericOrder()
    {
        var first = 10m;
        using var app = new App(Renderer.Software, headless: true);
        using var ten = app.CreatePropertyModel().Add("Amount", () => first);
        using var two = app.CreatePropertyModel().Add("Amount", () => Decimal128.Parse("2"));
        using var rows = app.CreatePropertyModel();
        using var view = app.CreatePropertyModel();
        rows.EnableTextCollection();
        rows.SpliceModels(0, 0, ("10", ten), ("2", two));
        view.SetDecimalView(rows, "Amount");
        if (view.GetItem(0).Identity != rows.GetItem(1).Identity)
        {
            throw new Exception("Decimal rows were sorted as labels.");
        }
        first = 1m;
        ten.NotifyPropertyChanged("Amount");
        if (view.GetItem(0).Identity != rows.GetItem(0).Identity)
        {
            throw new Exception("Decimal key change did not reorder the view.");
        }
    }

    private static void ExactEdits()
    {
        const string initial = "0.1234567890123456789012345678901234";
        const string changed = "0.1234567890123456789012345678901235";
        var reading = Decimal128.Parse(initial);
        Decimal128? optional = reading;
        var writes = 0;
        using var app = new App(Renderer.Software, headless: true);
        using var model = app.CreatePropertyModel()
            .Add("Reading", () => reading, value =>
            {
                ++writes;
                reading = value;
            })
            .Add("Optional", () => optional, value => optional = value);
        app.LoadFleck("""
            <Window xmlns="urn:sunfleck:v1">
              <StackPanel>
                <TextBox Id="text" Text="{Binding Reading, Mode=TwoWay, UpdateSourceTrigger=Explicit}"/>
                <NumericBox Id="number" Nullable="true" Value="{Binding Reading, Mode=TwoWay, UpdateSourceTrigger=Explicit}"/>
                <NumericBox Id="optional" Nullable="true" Value="{Binding Optional, Mode=TwoWay, UpdateSourceTrigger=Explicit}"/>
              </StackPanel>
            </Window>
            """, model);
        app.OpenWindow();
        var host = new HostedSurface(app);
        host.Focus(true);
        app.Poll();
        var input = app.FindFleckNode("text");
        var number = new NumericBox(app.FindFleckNode("number"));
        var nullable = new NumericBox(app.FindFleckNode("optional"));
        if (input.Text != initial || number.ExactValue != reading || nullable.ExactValue != optional)
        {
            throw new Exception("Decimal128 source lost precision on first display.");
        }
        input.Focus();
        app.Poll();
        void Edit(string draft)
        {
            var state = host.ReadText() ?? throw new Exception("Missing Decimal128 editor.");
            if (host.UpdateText(state.Session, state.Revision, draft, (uint)draft.Length, (uint)draft.Length) != Result.Ok)
            {
                throw new Exception("Could not update Decimal128 draft.");
            }
            app.Poll();
        }
        foreach (var draft in new[] { "1.2.3", initial + "5", "1e-9999" })
        {
            Edit(draft);
            try
            {
                input.UpdateSource(PropertyTarget.Text);
                throw new Exception("Invalid Decimal128 draft was accepted.");
            }
            catch (SunfleckException error) when (error.Result == Result.InvalidArgument)
            {
                if (writes != 0 || input.Text != draft || reading.ToString() != initial)
                {
                    throw new Exception("Rejected Decimal128 edit changed the model or cleared its draft.");
                }
            }
        }
        Edit(changed);
        input.UpdateSource(PropertyTarget.Text);
        if (writes != 1 || reading.ToString() != changed || number.ExactValue != reading)
        {
            throw new Exception("Decimal128 retry lost the last significant digit.");
        }
        number.Edit("");
        if (number.TryCommit() || writes != 1 || number.Editor.Text != "" || reading.ToString() != changed)
        {
            throw new Exception("Non-nullable Decimal128 accepted an empty draft.");
        }
        number.Cancel();
        nullable.Edit("");
        if (!nullable.TryCommit() || optional.HasValue || nullable.ExactValue.HasValue)
        {
            throw new Exception("Nullable Decimal128 could not be cleared.");
        }
        nullable.Edit(changed);
        if (!nullable.TryCommit() || optional != reading || nullable.ExactValue != reading)
        {
            throw new Exception("Nullable Decimal128 could not be restored.");
        }
    }

    public static void Run()
    {
        NumericOrder();
        ExactEdits();
        if (PropertyValues.Parse<decimal>("1e-28") != 1e-28m ||
            PropertyValues.Parse<Decimal128>("1234567890123456789012345678901234").ToString() !=
                "1234567890123456789012345678901234" ||
            Decimal128.Parse("1.00").CompareTo(Decimal128.Parse("1")) != 0 ||
            Decimal128.Parse("2").CompareTo(Decimal128.Parse("10")) >= 0)
        {
            throw new Exception("Typed decimal literal or comparison failed.");
        }
        using var app = new App(Renderer.Software, headless: true);
        var control = new NumericBox(app, new NumericBoxOptions(-1, 1, 0.1m, true, 2,
            CultureInfo.GetCultureInfo("de-DE")));
        for (var i = 0; i < 10; ++i)
        {
            control.Step(1);
        }
        if (control.Value is not null || !control.TryCommit() || control.Value != 1m ||
            control.Editor.Text != "1,00")
        {
            throw new Exception("Numeric step, null value, or decimal separator failed.");
        }
        decimal? amount = 0.125m;
        var writes = 0;
        using var model = app.CreatePropertyModel().Add("Amount", () => amount, value =>
        {
            ++writes;
            amount = value;
        });
        app.LoadFleck("""
            <Window xmlns="urn:sunfleck:v1">
              <NumericBox Id="number" DecimalSeparator="," DisplayDigits="2" Nullable="true"
                          Value="{Binding Amount, Mode=TwoWay, UpdateSourceTrigger=Explicit}"/>
            </Window>
            """, model);
        var box = new NumericBox(app.FindFleckNode("number"));
        if (!model.Describe("Form").Contains("\"type\":\"decimal\"") ||
            box.Value != 0.125m || box.Editor.Text != "0,12")
        {
            throw new Exception("The property type or underlying precision was lost.");
        }
        box.Edit("1e-29");
        if (box.TryCommit() || amount != 0.125m || box.Editor.Text != "1e-29" || writes != 0)
        {
            throw new Exception("A nonrepresentable draft was silently rounded.");
        }
        box.Cancel();
        if (box.Editor.Text != "0,12" || box.Value != 0.125m)
        {
            throw new Exception("Cancel lost the committed decimal.");
        }
        box.Edit("12345678901234567890,12345");
        if (writes != 0 || !box.TryCommit() || writes != 1 || amount != 12345678901234567890.12345m ||
            box.Value != amount || box.Editor.Text != "12345678901234567890,12")
        {
            throw new Exception("Explicit numeric write-back failed.");
        }
        box.Edit("");
        if (!box.TryCommit() || amount.HasValue || box.Value.HasValue || writes != 2)
        {
            throw new Exception("Clearing a nullable numeric value failed.");
        }
    }
}
