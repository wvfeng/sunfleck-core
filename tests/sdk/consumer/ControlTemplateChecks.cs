using Sunfleck;

internal static class ControlTemplateChecks
{
    public sealed class Badge : Control
    {
        public bool RejectNext { get; set; }
        public Node? RejectedPart { get; private set; }

        protected override void OnTemplateApplied()
        {
            if (!RejectNext) { return; }
            RejectNext = false;
            RejectedPart = FindTemplatePart("level");
            throw new InvalidOperationException("Reject staged badge.");
        }
    }

    private static void CheckRetired(Node part)
    {
        try
        {
            _ = part.DebugId;
            throw new Exception("A retired template part remained usable.");
        }
        catch (SunfleckException ex) when (ex.Result == Result.InvalidState) { }
    }

    [System.Runtime.CompilerServices.MethodImpl(System.Runtime.CompilerServices.MethodImplOptions.NoInlining)]
    private static Adorner TrackFrame(Node part, out WeakReference lifetime)
    {
        var target = new object();
        lifetime = new WeakReference(target);
        part.SetRenderCallback(_ => GC.KeepAlive(target));
        return AdornerLayer.Add(part, _ => GC.KeepAlive(target));
    }

    private static void ComponentStyle()
    {
        using var app = new App(Renderer.Software, headless: true);
        app.RegisterComponent<Badge>("urn:styles", "Badge", [new("Level", typeof(int), 0)], template: "BadgeFace");
        app.RegisterFleckResources([new("badge.fleck", """
            <ControlTemplate xmlns="urn:sunfleck:v1" xmlns:c="urn:styles"
                Class="BadgeFace" Namespace="urn:styles" TargetType="c:Badge">
              <TextBlock Id="level" Text="{TemplateBinding Level}"/>
            </ControlTemplate>
            """)]);
        app.LoadFleck("""
            <Window xmlns="urn:sunfleck:v1" xmlns:c="urn:styles">
              <Window.Resources>
                <Style TargetType="c:Badge"><Setter Property="Level" Value="3"/></Style>
              </Window.Resources>
              <c:Badge Id="badge" Level="9"/>
            </Window>
            """);
        app.OpenWindow();
        var badge = (Badge)app.FindComponent("badge");
        var original = badge.FindTemplatePart("level");
        badge.RejectNext = true;
        try
        {
            badge.ApplyTemplate("urn:styles", "BadgeFace");
            throw new Exception("Template rejection was ignored.");
        }
        catch (InvalidOperationException ex) when (ex.Message == "Reject staged badge.") { }
        CheckRetired(badge.RejectedPart ?? throw new Exception("The callback did not receive a staged part."));
        if (badge.FindTemplatePart("level").DebugId != original.DebugId)
        {
            throw new Exception("The original template was lost on rejection.");
        }
        app.Poll();
        badge.ClearLayer("Level", ValuePrecedence.Local);
        if (badge.Get<int>("Level") != 3 || badge.GetValueSource("Level") != PropertyValueSource.Style ||
            badge.FindTemplatePart("level").Text != "3")
        {
            throw new Exception("The component style did not flow through its template.");
        }
    }

    private static void CollectionTemplate()
    {
        using var app = new App(Renderer.Software, headless: true);
        app.RegisterFleckResources([
            new("plain.fleck", """
                <ControlTemplate xmlns="urn:sunfleck:v1" Namespace="urn:views" Class="Plain" TargetType="ComboBox">
                  <ItemsPresenter/>
                </ControlTemplate>
                """),
            new("framed.fleck", """
                <ControlTemplate xmlns="urn:sunfleck:v1" Namespace="urn:views" Class="Framed" TargetType="ComboBox">
                  <Border Id="frame" Padding="4"><ItemsPresenter/></Border>
                </ControlTemplate>
                """)]);
        app.LoadFleck("""
            <Window xmlns="urn:sunfleck:v1" xmlns:v="urn:views">
              <ComboBox Id="combo" Template="v:Plain" SelectedIndex="1">
                <ListItem Text="A"/><ListItem Text="B"/>
              </ComboBox>
            </Window>
            """);
        var combo = app.FindFleckNode("combo");
        var control = (Control)app.FindComponent("combo");
        var before = combo.ItemsPresenter ?? throw new Exception("Missing ItemsPresenter.");
        var selected = before.GetChild(TreeKind.Visual, 1);
        var previousId = before.DebugId;
        control.ApplyTemplate("urn:views", "Framed");
        if (combo.ItemsPresenter is not { } after || after.DebugId == previousId || combo.Value != 1 ||
            after.GetChild(TreeKind.Visual, 1).DebugId != selected.DebugId ||
            control.FindTemplatePart("frame").GetChild(TreeKind.Visual, 0).DebugId != after.DebugId)
        {
            throw new Exception("Replacing a ComboBox template lost the live selection.");
        }
        CheckRetired(before);
        for (var i = 0; i < 16; ++i)
        {
            var frame = control.FindTemplatePart("frame");
            using var overlay = TrackFrame(frame, out var lifetime);
            try
            {
                control.ApplyTemplate("urn:views", "Missing");
                throw new Exception("A missing template was accepted.");
            }
            catch (SunfleckException ex) when (ex.Result == Result.InvalidArgument) { }
            if (!overlay.IsAttached || !lifetime.IsAlive)
            {
                throw new Exception("An unsuccessful replacement detached the live callbacks.");
            }
            control.ApplyTemplate("urn:views", "Framed");
            CheckRetired(frame);
            GC.Collect();
            if (overlay.IsAttached || lifetime.IsAlive || combo.ItemsPresenter!.GetChild(TreeKind.Visual, 1).DebugId != selected.DebugId)
            {
                throw new Exception("A replaced template retained callbacks or lost the selected item.");
            }
        }
    }

    public static void Run()
    {
        ComponentStyle();
        CollectionTemplate();
        using var app = new App(Renderer.Software, headless: true);
        var ready = false;
        var total = 2;
        using var model = app.CreatePropertyModel().Add("Ready", () => ready).Add("Total", () => total);
        app.LoadFleck("""
            <Window xmlns="urn:sunfleck:v1">
              <Window.Resources>
                <Style TargetType="Button">
                  <MultiDataTrigger>
                    <MultiDataTrigger.Conditions>
                      <Condition Binding="{Binding Ready}" Value="true"/>
                      <Condition Binding="{Binding Total}" Value="2"/>
                    </MultiDataTrigger.Conditions>
                    <Setter Property="Opacity" Value="0.25"/>
                  </MultiDataTrigger>
                </Style>
              </Window.Resources>
              <StackPanel><Grid Id="scope"><Button Id="save"/></Grid></StackPanel>
            </Window>
            """, model);
        var save = new Sunfleck.Elements.Button(app.FindFleckNode("save"));
        if (save.Opacity != 1)
        {
            throw new Exception("A single match activated a multi-data trigger.");
        }
        ready = true;
        model.NotifyPropertyChanged("Ready");
        if (save.Opacity != 0.25)
        {
            throw new Exception("The second matching binding did not activate the trigger.");
        }
        var scope = app.FindFleckNode("scope");
        scope.DataContext = null;
        if (save.Opacity != 1)
        {
            throw new Exception("The trigger retained its disconnected data context.");
        }
        scope.ClearDataContext();
        if (save.Opacity != 0.25)
        {
            throw new Exception("The trigger did not follow the inherited data context.");
        }
        total = 0;
        model.NotifyPropertyChanged("Total");
        if (save.Opacity != 1)
        {
            throw new Exception("The trigger retained a stale condition.");
        }
    }
}
