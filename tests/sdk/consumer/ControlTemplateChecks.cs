using Sunfleck;

internal static class ControlTemplateChecks
{
    public static void Run()
    {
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
