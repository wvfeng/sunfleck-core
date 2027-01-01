using System.Runtime.CompilerServices;
using Sunfleck;
using Sunfleck.Elements;

internal static class RoutedEventChecks
{
    private sealed class Editor : UserControl
    {
        public void Save() => Raise("Saved", "内容");
    }

    [MethodImpl(MethodImplOptions.NoInlining)]
    private static WeakReference RemoveDuringRaise(Button source, RoutedEvent routed, out IDisposable retained)
    {
        var marker = new object();
        var calls = 0;
        IDisposable? subscription = null;
        subscription = source.AddHandler(routed, (_, _) =>
        {
            ++calls;
            subscription!.Dispose();
            source.RaiseEvent(routed);
            GC.KeepAlive(marker);
        });
        source.RaiseEvent(routed);
        source.RaiseEvent(routed);
        if (calls != 1)
        {
            throw new InvalidOperationException("An unsubscribed callback ran in a nested or subsequent raise.");
        }
        retained = subscription;
        return new WeakReference(marker);
    }

    public static void Run()
    {
        IDisposable retained;
        using (var app = new App(Renderer.Software, headless: true))
        {
            var panel = new StackPanel(app);
            var child = new Button(app);
            panel.Children.Add(child);
            var saved = app.RegisterRoutedEvent("Order.Saved");
            var target = RemoveDuringRaise(child, saved, out var disposed);
            GC.Collect();
            GC.WaitForPendingFinalizers();
            GC.Collect();
            if (target.IsAlive)
            {
                throw new InvalidOperationException("A disposed subscription retained its callback target.");
            }
            GC.KeepAlive(disposed);
            var seen = new List<string>();
            retained = panel.AddHandler(saved, EventPhase.Preview, (sender, e) =>
            {
                if (sender.DebugId != panel.Node.DebugId || e.Source.DebugId != child.Node.DebugId ||
                    e.RoutedEvent != saved || e.Phase != EventPhase.Preview || e.Value is not "确认")
                {
                    throw new InvalidOperationException("Incorrect routed sender, source, phase or payload.");
                }
                seen.Add("preview");
            });
            using (IDisposable classHandler = app.RegisterClassHandler(NodeKind.Button, saved, EventPhase.Direct, (_, _) => seen.Add("class")),
                direct = child.AddHandler(saved, EventPhase.Direct, (_, e) =>
                {
                    seen.Add("direct");
                    e.Handled = true;
                }),
                skipped = panel.AddHandler(saved, (_, _) => seen.Add("skipped")),
                observer = panel.AddHandler(saved, (_, e) =>
                {
                    if (e.Handled) { seen.Add("observer"); }
                }, handledEventsToo: true))
            {
                GC.Collect();
                if (!child.RaiseEvent(saved, "确认") ||
                    !seen.SequenceEqual(new[] { "preview", "class", "direct", "observer" }))
                {
                    throw new InvalidOperationException("Incorrect routed event order or handled state.");
                }
            }
            seen.Clear();
            if (child.RaiseEvent(saved, "确认") || !seen.SequenceEqual(new[] { "preview" }))
            {
                throw new InvalidOperationException("Disposed routed subscription remained active.");
            }
            retained.Dispose();
            retained.Dispose();
            using (panel.Node.AddHandler(saved, (_, _) => throw new FormatException("event failure")))
            {
                try
                {
                    child.Node.RaiseEvent(saved);
                    throw new InvalidOperationException("Missing routed callback error.");
                }
                catch (FormatException error) when (error.Message == "event failure") { }
            }

            app.RegisterFleckResources(new Dictionary<string, string>
            {
                ["editor.fleck"] = """
                    <UserControl xmlns="urn:sunfleck:v1" Namespace="urn:test" Class="Demo.Editor">
                      <TextBlock Text="Edit"/>
                    </UserControl>
                    """
            });
            app.RegisterComponent<Editor>("urn:test", "Editor", events: ["Saved"]);
            var editor = (Editor)app.CreateComponent("urn:test", "Editor");
            panel.Children.Add(editor);
            var routed = editor.GetRoutedEvent("Saved");
            retained = panel.AddHandler(routed, (_, e) =>
            {
                if (e.Source.DebugId == editor.Node.DebugId && e.Value is "内容") { seen.Add("bridged"); }
            });
            editor.Save();
            if (seen.Last() != "bridged")
            {
                throw new InvalidOperationException("Missing declared component event.");
            }
        }
        retained.Dispose();

        using (var app = new App(Renderer.Software, headless: true))
        {
            const string initial = "<Window xmlns='urn:sunfleck:v1'><StackPanel><Button Id='run' Content='Run'/></StackPanel></Window>";
            app.LoadFleck(initial);
            app.OpenWindow();
            var evt = app.RegisterRoutedEvent("Action");
            var calls = 0;
            using (app.FindFleckNode("run").AddHandler(evt, (_, _) => ++calls))
            {
                app.RefreshFleck(initial.Replace("Content='Run'", "Content='Go'"));
                app.FindFleckNode("run").RaiseEvent(evt);
                app.RefreshFleck(initial.Replace("Button Id='run' Content", "TextBlock Id='run' Text"));
                app.FindFleckNode("run").RaiseEvent(evt);
                if (calls != 1)
                {
                    throw new InvalidOperationException("Routed handlers must follow reused nodes only.");
                }
            }
        }
    }
}
