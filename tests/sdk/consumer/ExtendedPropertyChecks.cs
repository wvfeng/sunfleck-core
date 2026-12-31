using Sunfleck;
using Sunfleck.Elements;

internal static class ExtendedPropertyChecks
{
    public static void Run()
    {
        using (var app = new App(Renderer.Software, headless: true))
        {
            const PropertyEffects flags = PropertyEffects.Bindable | PropertyEffects.Inherits;
            var accent = app.RegisterAttachedProperty("Layout", "Accent", new PropertyMetadata<string>("gray", flags));
            app.OverridePropertyMetadata(accent, NodeKind.Button, new PropertyMetadata<string>("blue", flags));
            var panel = new StackPanel(app);
            var button = new Button(app);
            panel.Children.Add(button);
            if (button.GetValue(accent) != "blue" || button.Node.ResolveProperty("Layout.Accent").Id != accent.Id)
            {
                throw new Exception("Attached property resolution or per-type metadata failed.");
            }
            panel.SetValue(accent, "red");
            button.SetValue(accent, "purple");
            button.ClearValue(accent);
            if (button.GetValue(accent) != "red" || button.Node.GetPropertySource(accent) != PropertyValueSource.Inherited)
            {
                throw new Exception("Clearing a local override did not restore inheritance.");
            }
            button.Node.Detach();
            if (button.GetValue(accent) != "blue")
            {
                throw new Exception("Detached control retained the old inherited value.");
            }

            var calls = new List<(int Before, int After)>();
            var units = app.RegisterProperty(NodeKind.Button, "Units", new PropertyMetadata<int>(0,
                Validate: (_, value) => value >= 0, Coerce: (_, value) => Math.Min(10, value),
                Changed: (_, before, after) => calls.Add((before, after))));
            app.AddPropertyOwner(units, NodeKind.TextBox, new PropertyMetadata<int>(2));
            var editor = app.CreateNode(NodeKind.TextBox);
            GC.Collect();
            button.SetValue(units, 18);
            if (button.GetValue(units) != 10 || calls.Count != 1 || calls[0] != (0, 10) ||
                editor.GetProperty(units) != 2 || editor.ResolveProperty("Units").Id != units.Id)
            {
                throw new Exception("Property metadata callbacks or shared ownership failed.");
            }
            try
            {
                button.SetValue(units, -1);
                throw new Exception("Validation did not reject an invalid property value.");
            }
            catch (SunfleckException error) when (error.Result == Result.InvalidArgument)
            {
                if (button.GetValue(units) != 10 || calls.Count != 1)
                {
                    throw new Exception("A rejected value was published.");
                }
            }

            var count = 4;
            using (var model = app.CreatePropertyModel().Add("Count", () => count, value => count = value))
            {
                editor.BindProperty(units, model, "Count", PropertyBindingMode.TwoWay);
                if (editor.GetProperty(units) != 4)
                {
                    throw new Exception("Model binding failed.");
                }
                editor.SetProperty(units, 6);
                if (count != 6)
                {
                    throw new Exception("Two-way writeback failed.");
                }
            }
        }
    }
}
