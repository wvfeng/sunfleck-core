using Sunfleck;
using Sunfleck.Elements;

internal static class NodeChildrenChecks
{
    public static void Run()
    {
        using (var app = new App(Renderer.Software, headless: true))
        using (var first = app.CreatePropertyModel().Add("Caption", () => "first"))
        using (var second = app.CreatePropertyModel().Add("Caption", () => "second"))
        {
            var left = new StackPanel(app) { DataContext = first };
            var right = new StackPanel(app) { DataContext = second };
            var root = new StackPanel(app) { Children = { left, right } };
            var label = new TextBlock(app);
            var button = app.CreateNode(NodeKind.Button);
            var children = left.Children;
            children.Add(button);
            children.Insert(0, label);
            label.Node.BindContext(PropertyTarget.Text, "Caption", PropertyBindingMode.OneWay);
            if (label.Text != "first" || children.Count != 2 || children[0].DebugId != label.Node.DebugId)
            {
                throw new Exception("Inserting a typed child lost its position or inherited context.");
            }

            app.SetRoot(root.Node);
            app.OpenWindow();
            app.Poll();
            var level = app.RegisterAttachedProperty("Section", "Level",
                new PropertyMetadata<int>(0, PropertyEffects.Bindable | PropertyEffects.Inherits));
            left.SetValue(level, 1);
            right.SetValue(level, 2);
            var saved = app.RegisterRoutedEvent("Order.Saved");
            var deliveries = new List<int>();
            using (left.AddHandler(saved, (_, e) =>
            {
                deliveries.Add(e.Source.GetProperty(level));
                e.Source.MoveTo(right.Node);
                e.Handled = true;
            }))
            using (right.AddHandler(saved, (_, e) => deliveries.Add(e.Source.GetProperty(level)), handledEventsToo: true))
            {
                if (!button.RaiseEvent(saved) || button.RaiseEvent(saved) || !deliveries.SequenceEqual(new[] { 1, 2 }))
                {
                    throw new Exception("A move during dispatch changed the active route or lost inherited metadata.");
                }
            }
            button.MoveTo(left.Node);
            label.Node.MoveTo(left.Node, 1);
            if (!children.Select(child => child.DebugId).SequenceEqual(new[] { button.DebugId, label.Node.DebugId }))
            {
                throw new Exception("Moving a child did not preserve its identity or final index.");
            }
            label.Node.MoveTo(right.Node);
            if (children.Count != 1 || label.Text != "second" ||
                label.Node.GetParent(TreeKind.Logical)?.DebugId != right.Node.DebugId)
            {
                throw new Exception("Moving between parents did not update the tree and inherited binding.");
            }
            right.Children.Remove(label);
            if (label.Node.GetParent(TreeKind.Visual) != null || label.Text != "")
            {
                throw new Exception("Removing a child retained its visual parent or inherited value.");
            }
            label.Node.MoveTo(left.Node);
            button.Detach();
            children.Insert(0, button);
            children.RemoveAt(0);
            children.Add(new Button(app));
            if (button.GetParent(TreeKind.Logical) != null || label.Text != "first")
            {
                throw new Exception("Reattaching children lost their binding or detached the wrong child.");
            }
            children.Clear();
            app.Poll();
            if (children.Count != 0 || label.Node.GetParent(TreeKind.Logical) != null || root.Children.Count != 2)
            {
                throw new Exception("Clearing children affected the wrong level of the tree.");
            }

            using (var other = new App(Renderer.Software, headless: true))
            {
                try
                {
                    button.MoveTo(other.CreateNode(NodeKind.Grid));
                    throw new Exception("A cross-app move was accepted.");
                }
                catch (SunfleckException error) when (error.Result == Result.InvalidArgument)
                {
                    children.Add(button);
                    children.Remove(button);
                }
            }
        }
    }
}
