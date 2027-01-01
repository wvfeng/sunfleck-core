using Sunfleck;
using Elements = Sunfleck.Elements;

internal static class ItemTypeChecks
{
    private static void CheckContainer(Node host, NodeKind expected, string caption)
    {
        var item = host.GetChild(TreeKind.Visual, 0);
        var opacity = expected == NodeKind.ComboBoxItem ? 0.25 : expected == NodeKind.ListViewItem ? 0.5 : 0.75;
        if (item.Kind != expected || item.Text != caption || !Equals(item.GetProperty(PropertyTarget.Opacity), opacity) ||
            item.GetChild(TreeKind.Visual, 0).Text != caption)
        {
            throw new InvalidOperationException($"{host.Kind} generated {item.Kind} with label '{item.Text}'.");
        }
    }

    private static void GeneratedItems()
    {
        using var app = new App(Renderer.Software, headless: true);
        using var items = app.CreatePropertyModel();
        items.EnableTextCollection();
        items.SpliceItems(0, 0, "One", "Two");
        foreach (var type in new[] { "ComboBoxItem", "ListViewItem", "TreeViewItem" })
        {
            app.RegisterFleckResources([new(type + ".fleck", $$"""
                <ControlTemplate xmlns="urn:sunfleck:v1" Class="Face{{type}}"
                                 Namespace="urn:item" TargetType="{{type}}">
                  <TextBlock Text="{TemplateBinding Content}"/>
                </ControlTemplate>
                """)]);
        }
        app.LoadFleck("""
            <Window xmlns="urn:sunfleck:v1" xmlns:item="urn:item">
              <Window.Resources>
                <Style TargetType="ComboBoxItem">
                  <Setter Property="Opacity" Value="0.25"/>
                  <Setter Property="Template" Value="item:FaceComboBoxItem"/>
                </Style>
                <Style TargetType="ListViewItem">
                  <Setter Property="Opacity" Value="0.5"/>
                  <Setter Property="Template" Value="item:FaceListViewItem"/>
                </Style>
                <Style TargetType="TreeViewItem">
                  <Setter Property="Opacity" Value="0.75"/>
                  <Setter Property="Template" Value="item:FaceTreeViewItem"/>
                </Style>
              </Window.Resources>
              <StackPanel>
                <ComboBox Id="combo"/>
                <ListView Id="list" Height="120"/>
                <TreeView Id="tree" Height="120"/>
              </StackPanel>
            </Window>
            """);
        var combo = app.FindFleckNode("combo");
        var list = app.FindFleckNode("list");
        var tree = app.FindFleckNode("tree");
        combo.SetItemsSource(items);
        list.SetItemsSource(items);
        tree.SetItemsSource(items);
        app.OpenWindow();
        app.Poll();
        CheckContainer(combo, NodeKind.ComboBoxItem, "One");
        CheckContainer(list, NodeKind.ListViewItem, "One");
        CheckContainer(tree, NodeKind.TreeViewItem, "One");
        items.SpliceItems(0, 1, "Replacement");
        app.Poll();
        CheckContainer(combo, NodeKind.ComboBoxItem, "Replacement");
        CheckContainer(list, NodeKind.ListViewItem, "Replacement");
        CheckContainer(tree, NodeKind.TreeViewItem, "Replacement");
    }

    private static void ReplaceGeneratedFrame()
    {
        using var app = new App(Renderer.Software, headless: true);
        var text = "First";
        using var item = app.CreatePropertyModel().Add("Text", () => text);
        using var rows = app.CreatePropertyModel();
        rows.EnableTextCollection();
        rows.SpliceModels(0, 0, ("One", item));
        app.RegisterFleckResources([
            new("row.fleck", """
                <ControlTemplate xmlns="urn:sunfleck:v1" Namespace="urn:items" Class="Row" TargetType="ComboBoxItem">
                  <Border><ContentPresenter/></Border>
                </ControlTemplate>
                """),
            new("empty.fleck", """
                <ControlTemplate xmlns="urn:sunfleck:v1" Namespace="urn:items" Class="Empty" TargetType="ComboBoxItem">
                  <TextBlock Text="Missing slot"/>
                </ControlTemplate>
                """)]);
        app.LoadFleck("""
            <Window xmlns="urn:sunfleck:v1" xmlns:i="urn:items">
              <Window.Resources>
                <Style TargetType="ComboBoxItem"><Setter Property="Template" Value="i:Row"/></Style>
              </Window.Resources>
              <ComboBox Id="combo">
                <ComboBox.ItemTemplate><DataTemplate><TextBlock Text="{Binding Text}"/></DataTemplate></ComboBox.ItemTemplate>
                <ComboBox.SelectionBoxItemTemplate><DataTemplate><TextBlock Text="Closed"/></DataTemplate></ComboBox.SelectionBoxItemTemplate>
              </ComboBox>
            </Window>
            """);
        var combo = app.FindFleckNode("combo");
        combo.SetItemsSource(rows);
        app.OpenWindow();
        app.Poll();
        var row = combo.GetChild(TreeKind.Visual, 0);
        var content = row.GetChild(TreeKind.Logical, 0);
        var closed = row.GetChild(TreeKind.Visual, 1);
        var frame = row.GetChild(TreeKind.Visual, 0);
        try
        {
            row.ApplyTemplate("urn:items", "Empty");
            throw new Exception("Lost item content without a ContentPresenter.");
        }
        catch (SunfleckException ex) when (ex.Result == Result.InvalidArgument) { }
        var id = frame.DebugId;
        row.ApplyTemplate("urn:items", "Row");
        text = "Updated";
        item.NotifyPropertyChanged("Text");
        app.Poll();
        if (row.GetChild(TreeKind.Visual, 0).DebugId == id || row.GetChild(TreeKind.Logical, 0).DebugId != content.DebugId ||
            row.GetChild(TreeKind.Visual, 1).DebugId != closed.DebugId || content.Text != text || closed.Text != "Closed")
        {
            throw new Exception("Item frame replacement lost its projected binding or closed selection.");
        }
    }

    private static void DeclaredItems()
    {
        using var app = new App(Renderer.Software, headless: true);
        var choice = 0;
        var index = 0;
        var expanded = false;
        var caption = "Second";
        using var model = app.CreatePropertyModel()
            .Add("Choice", () => choice, value => choice = value)
            .Add("Index", () => index, value => index = value)
            .Add("Expanded", () => expanded, value => expanded = value)
            .Add("Caption", () => caption);
        app.LoadFleck("""
            <Window xmlns="urn:sunfleck:v1"><StackPanel>
              <ComboBox Id="combo" SelectedIndex="{Binding Choice, Mode=TwoWay}">
                <ListItem Id="old" Text="First"/>
                <ComboBoxItem Id="option" Content="{Binding Caption}"/>
              </ComboBox>
              <ListView Id="list" Height="100" SelectedIndex="{Binding Index, Mode=TwoWay}">
                <ListViewItem Id="first" Content="First"/>
                <ListViewItem Id="row" Text="{Binding Caption}"/>
              </ListView>
              <TreeView Height="140">
                <TreeViewItem Id="branch" Content="Branch" IsExpanded="{Binding Expanded, Mode=TwoWay}">
                  <TreeViewItem Id="leaf" Content="{Binding Caption}"/>
                </TreeViewItem>
                <TreeItem Id="legacy" Text="Legacy"/>
              </TreeView>
            </StackPanel></Window>
            """, model);
        app.OpenWindow();
        var host = new HostedSurface(app);
        host.Resize(500, 450);
        host.Focus(true);
        app.Poll();
        var combo = app.FindFleckNode("combo");
        var list = app.FindFleckNode("list");
        var branch = app.FindFleckNode("branch");
        var option = new Elements.ComboBoxItem(app.FindFleckNode("option"));
        var row = new Elements.ListViewItem(app.FindFleckNode("row"));
        var leaf = new Elements.TreeViewItem(app.FindFleckNode("leaf"));
        if (option.Node.Kind != NodeKind.ComboBoxItem || row.Node.Kind != NodeKind.ListViewItem ||
            leaf.Node.Kind != NodeKind.TreeViewItem || app.FindFleckNode("old").Kind != NodeKind.ListItem ||
            app.FindFleckNode("legacy").Kind != NodeKind.TreeItem)
        {
            throw new InvalidOperationException("Explicit Fleck item types lost their identity.");
        }
        caption = "Updated";
        model.NotifyPropertyChanged("Caption");
        if (option.Text != caption || row.Content != caption || leaf.Text != caption)
        {
            throw new InvalidOperationException("Content and Text did not observe the same model updates.");
        }
        combo.Focus();
        host.Key(HostedKey.Down);
        app.FindFleckNode("first").Focus();
        host.Key(HostedKey.Down);
        branch.Focus();
        host.Key(HostedKey.Activate);
        app.Poll();
        if (choice != 1 || index != 1 || combo.Value != 1 || list.Value != 1 || !expanded)
        {
            throw new InvalidOperationException("Item keyboard selection or expansion did not update its source.");
        }
        option.Content = "Option";
        row.Text = "Row";
        leaf.Content = "Leaf";
        if (option.Text != "Option" || row.Content != "Row" || leaf.Text != "Leaf")
        {
            throw new InvalidOperationException("Generated item properties did not share Content and Text.");
        }
    }

    public static void Run()
    {
        GeneratedItems();
        ReplaceGeneratedFrame();
        DeclaredItems();
    }
}
