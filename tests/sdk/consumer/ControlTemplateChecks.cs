using Sunfleck;

internal static class ControlTemplateChecks
{
    public sealed class Badge : Control { }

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
        var badge = (Badge)app.FindComponent("badge");
        badge.ClearLayer("Level", ValuePrecedence.Local);
        if (badge.Get<int>("Level") != 3 || badge.GetValueSource("Level") != PropertyValueSource.Style ||
            badge.FindTemplatePart("level").Text != "3")
        {
            throw new Exception("The component style did not flow through its template.");
        }
    }

    public static void Run()
    {
        ComponentStyle();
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
              <Button Id="save"/>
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
        total = 0;
        model.NotifyPropertyChanged("Total");
        if (save.Opacity != 1)
        {
            throw new Exception("The trigger retained a stale condition.");
        }
    }
}
