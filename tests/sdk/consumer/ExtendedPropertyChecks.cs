using System.ComponentModel;
using Sunfleck;
using Sunfleck.Elements;

internal static class ExtendedPropertyChecks
{
    private sealed class ObservedSource : INotifyPropertyChanged
    {
        public string Caption => "from source";
        internal int Listeners;
        public event PropertyChangedEventHandler? PropertyChanged
        {
            add { ++Listeners; }
            remove { --Listeners; }
        }
    }

    private static void CheckBindingLifetime(App app)
    {
        var button = app.CreateNode(NodeKind.Button);
        var content = button.ResolveProperty("Content");
        var source = new ObservedSource();
        using var model = app.CreatePropertyModel().Add("Caption", () => "replacement");
        button.DataContext = model;
        foreach (Action replace in new Action[]
        {
            () => button.SetProperty(content, "local"),
            () => button.ClearProperty(content),
            () => button.BindProperty(content, model, "Caption"),
            () => button.BindContext(content, "Caption")
        })
        {
            button.SetBinding(PropertyTarget.Content, new Binding("Caption") { Source = source });
            if (source.Listeners != 1 || button.Text != source.Caption)
            {
                throw new Exception("The managed binding did not attach exactly once.");
            }
            replace();
            if (source.Listeners != 0)
            {
                throw new Exception("A registered property replacement retained its previous binding source.");
            }
        }

        var calls = 0;
        var caption = app.RegisterProperty(NodeKind.Button, "Caption", new PropertyMetadata<string>("",
            Coerce: (_, value) =>
            {
                ++calls;
                return value;
            }));
        try
        {
            button.BindProperty(caption, model, "Caption", trigger: UpdateSourceTrigger.LostFocus);
            throw new Exception("An extension accepted an unsupported update trigger.");
        }
        catch (SunfleckException error) when (error.Result == Result.InvalidArgument)
        {
            app.OverridePropertyMetadata(caption, NodeKind.Button, new PropertyMetadata<string>("unused"));
        }
        if (calls != 0 || button.GetProperty(caption) != "unused")
        {
            throw new Exception("A rejected binding initialized the extension or sealed its metadata.");
        }
    }

    public static void Run()
    {
        int shutdownChanges = 0;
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

            CheckChangedWrites(app, button.Node);
            CheckBindingLifetime(app);
            CheckDisposal(app, app.CreateCommand(_ => { }));
            CheckDisposal(app, app.CreatePropertyModel());
            CheckPostedChange(app);

            var pending = app.RegisterProperty(NodeKind.Button, "Pending", new PropertyMetadata<PropertyModel?>(null,
                Changed: (_, _, after) =>
                {
                    if (after is null)
                    {
                        ++shutdownChanges;
                    }
                }));
            button.SetValue(pending, app.CreatePropertyModel());
        }
        if (shutdownChanges != 0)
        {
            throw new Exception("App shutdown published a property change.");
        }
        CheckInheritedBatch();
    }

    private static void CheckChangedWrites(App app, Node button)
    {
        RegisteredProperty<int> first = default;
        int blocked = 0;
        var second = app.RegisterProperty(NodeKind.Button, "Second", new PropertyMetadata<int>(0,
            Changed: (node, _, _) =>
            {
                try
                {
                    node.SetProperty(first, 5);
                    throw new Exception("A circular property write was accepted.");
                }
                catch (SunfleckException error) when (error.Result == Result.InvalidState)
                {
                    ++blocked;
                }
            }));
        first = app.RegisterProperty(NodeKind.Button, "First", new PropertyMetadata<int>(0, PropertyEffects.Animatable,
            Validate: (_, value) => value >= 0, Changed: (node, _, value) => node.SetProperty(second, value + 1)));
        button.SetProperty(first, 3);
        button.SetPropertyLayer(first, ValuePrecedence.Animation, 7);
        try
        {
            button.SetProperty(first, -1);
            throw new Exception("Animation masked an invalid local write.");
        }
        catch (SunfleckException error) when (error.Result == Result.InvalidArgument)
        {
            if (button.GetProperty(first) != 7 || button.GetBaseProperty(first) != 3 ||
                button.GetProperty(second) != 8 || blocked != 2)
            {
                throw new Exception("A rejected write changed the animation, base value or dependent property.");
            }
        }
        button.ClearPropertyLayer(first, ValuePrecedence.Animation);
        if (button.GetProperty(first) != 3 || button.GetProperty(second) != 4 || blocked != 3)
        {
            throw new Exception("A Changed callback could not update another property on the same node.");
        }
    }

    private static void CheckInheritedBatch()
    {
        using var app = new App(Renderer.Software, headless: true);
        var root = new StackPanel(app);
        var children = Enumerable.Range(0, 64).Select(_ => new Button(app)).ToArray();
        foreach (var child in children) { root.Children.Add(child); }
        var last = children[^1].Node.DebugId;
        var changes = new List<ulong>();
        var property = app.RegisterAttachedProperty("Scope", "Level", new PropertyMetadata<int>(0,
            PropertyEffects.Inherits, Validate: (node, value) => value != 99 || node.DebugId != last,
            Changed: (node, _, _) => changes.Add(node.DebugId)));
        root.SetValue(property, 7);
        if (!changes.SequenceEqual(children.Select(child => child.Node.DebugId).Prepend(root.Node.DebugId)))
        {
            throw new Exception("Inherited changes were duplicated or delivered out of tree order.");
        }
        changes.Clear();
        try
        {
            root.SetValue(property, 99);
            throw new Exception("An inherited value rejected by the last child was accepted.");
        }
        catch (SunfleckException ex) when (ex.Result == Result.InvalidArgument) { }
        if (changes.Count != 0 || root.GetValue(property) != 7 || children.Any(child => child.GetValue(property) != 7))
        {
            throw new Exception("An invalid inherited value was partially published.");
        }
        children[15].SetValue(property, 4);
        changes.Clear();
        root.SetValue(property, 8);
        if (changes.Count != children.Length || children[15].GetValue(property) != 4 || changes.Contains(children[15].Node.DebugId))
        {
            throw new Exception("An inherited change escaped a local override.");
        }
    }

    private static void CheckPostedChange(App app)
    {
        var child = new Button(app);
        var panel = new StackPanel(app) { Children = { child } };
        using var original = app.CreatePropertyModel();
        using var replacement = app.CreatePropertyModel();
        var failure = new ApplicationException("posted release");
        bool blocked = false, inherited = false, caught = false;
        var property = app.RegisterAttachedProperty("Section", "Posted",
            new PropertyMetadata<PropertyModel?>(null, PropertyEffects.Inherits, Changed: (node, before, after) =>
            {
                if (ReferenceEquals(before, original) && ReferenceEquals(after, replacement))
                {
                    if (node.DebugId == panel.Node.DebugId)
                    {
                        try
                        {
                            original.Dispose();
                        }
                        catch (SunfleckException error) when (error.Result == Result.InvalidState)
                        {
                            blocked = true;
                        }
                    }
                    else if (node.DebugId == child.Node.DebugId)
                    {
                        inherited = true;
                    }
                }
                if (ReferenceEquals(before, replacement) && after is null && node.DebugId == panel.Node.DebugId)
                {
                    throw failure;
                }
            }));
        panel.SetValue(property, original);
        app.SetRoot(panel.Node);
        app.OpenWindow();
        app.Post(() =>
        {
            panel.SetValue(property, replacement);
            // A rejected disposal must restore the original handle.
            var probe = new Button(app);
            probe.SetValue(property, original);
            original.Dispose();
            if (probe.GetValue(property) is not null)
            {
                throw new Exception("Retrying model release left an old reference.");
            }
            try
            {
                replacement.Dispose();
            }
            catch (ApplicationException error) when (ReferenceEquals(error, failure))
            {
                caught = true;
            }
        });
        app.Poll();
        if (!blocked || !inherited || !caught || child.GetValue(property) is not null)
        {
            throw new Exception("A posted change lost the old value or the release exception.");
        }
    }

    private static void CheckDisposal<T>(App app, T value) where T : class, IDisposable
    {
        var button = new Button(app);
        var hidden = new Button(app);
        var child = new Button(app);
        var panel = new StackPanel(app) { Children = { child } };
        var name = typeof(T).Name;
        var sink = app.RegisterProperty(NodeKind.Button, name + "Sink", new PropertyMetadata<T?>(null));
        var failure = new ApplicationException(name + " cleanup");
        var changes = new List<(ulong Id, T? Before, T? After)>();
        bool disposing = false;

        void RejectReuse()
        {
            try
            {
                button.SetValue(sink, value);
                throw new Exception($"A disposed {name} was accepted by another property.");
            }
            catch (ObjectDisposedException)
            {
                // The managed identity remains available for comparison only.
            }
        }

        void Changed(Node node, T? before, T? after)
        {
            if (!disposing)
            {
                return;
            }
            changes.Add((node.DebugId, before, after));
            if (changes.Count == 1)
            {
                RejectReuse();
                value.Dispose();
                throw failure;
            }
        }

        var local = app.RegisterProperty(NodeKind.Button, name + "Target", new PropertyMetadata<T?>(null, Changed: Changed));
        var shared = app.RegisterAttachedProperty("Section", name + "Target",
            new PropertyMetadata<T?>(null, PropertyEffects.Inherits, Changed: Changed));
        button.SetValue(local, value);
        hidden.Node.SetPropertyLayer(local, ValuePrecedence.Style, value);
        hidden.SetValue(local, null);
        panel.SetValue(shared, value);
        if (!ReferenceEquals(child.GetValue(shared), value) || hidden.GetValue(local) is not null)
        {
            throw new Exception($"Invalid inherited or masked {name} before disposal.");
        }

        disposing = true;
        try
        {
            value.Dispose();
            throw new Exception($"Disposing {name} swallowed the Changed exception.");
        }
        catch (ApplicationException error) when (ReferenceEquals(error, failure))
        {
            // Cleanup and the other notifications must finish before the exception escapes.
        }
        value.Dispose();
        RejectReuse();
        hidden.ClearValue(local);
        var expected = new[] { button.Node.DebugId, panel.Node.DebugId, child.Node.DebugId };
        if (!changes.Select(change => change.Id).Order().SequenceEqual(expected.Order()) ||
            changes.Any(change => !ReferenceEquals(change.Before, value) || change.After is not null) ||
            button.GetValue(local) is not null || hidden.GetValue(local) is not null ||
            panel.GetValue(shared) is not null || child.GetValue(shared) is not null)
        {
            throw new Exception($"Incorrect {name} identity, notifications or layers after disposal.");
        }
    }
}
