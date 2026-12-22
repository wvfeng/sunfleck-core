using Sunfleck;

using var app = new App(Renderer.Software, headless: true);
app.LoadFleck("""
    <Window xmlns="urn:sunfleck:v1">
      <StackPanel>
      <DataGrid Id="grid" SelectionMode="Multiple">
        <DataGrid.RowTemplate>
          <Grid>
            <Border><TextBlock Text="{Binding Name}"/></Border>
            <DataGridCellsPresenter/>
          </Grid>
        </DataGrid.RowTemplate>
        <DataGrid.Columns>
          <DataGridTextColumn Binding="{Binding Kind}" Header="Type" Width="100"/>
          <DataGridTemplateColumn Binding="{Binding Name}" Header="Name" Width="180">
            <DataGridTemplateColumn.CellTemplateSelector Path="Kind">
              <DataTemplate Key="Special"><TextBlock Text="selected cell"/></DataTemplate>
            </DataGridTemplateColumn.CellTemplateSelector>
            <DataGridTemplateColumn.CellTemplate>
              <DataTemplate>
                <Border><TextBlock Text="{Binding Name}"/></Border>
              </DataTemplate>
            </DataGridTemplateColumn.CellTemplate>
            <DataGridTemplateColumn.CellEditingTemplateSelector Path="Kind">
              <DataTemplate Key="Custom"><TextBox Text="{Binding Name, Mode=TwoWay}" Opacity="0.75"/></DataTemplate>
            </DataGridTemplateColumn.CellEditingTemplateSelector>
            <DataGridTemplateColumn.CellEditingTemplate>
              <DataTemplate><TextBox Text="{Binding Name, Mode=TwoWay}"/></DataTemplate>
            </DataGridTemplateColumn.CellEditingTemplate>
          </DataGridTemplateColumn>
        </DataGrid.Columns>
      </DataGrid>
      <TreeView Id="tree">
        <TreeView.ItemTemplateSelector Path="Kind">
          <DataTemplate Key="Special"><TextBlock Text="special"/></DataTemplate>
        </TreeView.ItemTemplateSelector>
        <TreeView.ItemTemplate>
          <HierarchicalDataTemplate ItemsSource="{Binding Children}">
            <StackPanel>
              <TextBlock Text="{Binding Name}"/>
              <Border Opacity="{TemplateBinding IsExpanded}"/>
            </StackPanel>
          </HierarchicalDataTemplate>
        </TreeView.ItemTemplate>
      </TreeView>
      <ComboBox Id="choice">
        <ComboBox.ItemTemplateSelector Path="Kind">
          <DataTemplate Key="File"><TextBlock Text="choice"/></DataTemplate>
        </ComboBox.ItemTemplateSelector>
        <ComboBox.SelectionBoxItemTemplateSelector>
          <DataTemplate Key="Compact"><TextBlock Text="compact"/></DataTemplate>
        </ComboBox.SelectionBoxItemTemplateSelector>
      </ComboBox>
      <ContentPresenter Id="content" Content="plain">
        <ContentPresenter.ContentTemplateSelector>
          <DataTemplate Key="Special"><TextBlock Text="chosen"/></DataTemplate>
        </ContentPresenter.ContentTemplateSelector>
      </ContentPresenter>
      <ItemsControl Id="items">
        <ItemsControl.Resources>
          <Style Key="Muted" TargetType="TextBlock"><Setter Property="Opacity" Value="0.5"/></Style>
          <DataTemplate DataType="Entry"><TextBlock Text="typed"/></DataTemplate>
        </ItemsControl.Resources>
        <ItemsControl.ItemContainerStyleSelector>
          <StyleCase Value="淡色" Style="{StaticResource Muted}"/>
        </ItemsControl.ItemContainerStyleSelector>
        <ItemsControl.ItemTemplateSelector Path="Kind">
          <DataTemplate Key="目录"><TextBlock Text="folder"/></DataTemplate>
        </ItemsControl.ItemTemplateSelector>
      </ItemsControl>
      </StackPanel>
    </Window>
    """);
var tree = app.FindFleckNode("tree");
var rootKind = "Regular";
var leafChildren = app.CreatePropertyModel();
leafChildren.EnableTextCollection();
var leaf = app.CreatePropertyModel();
leaf.Add("Name", () => "leaf");
leaf.Add("Kind", () => "Regular");
leaf.Add("Children", () => leafChildren);
var children = app.CreatePropertyModel();
children.EnableTextCollection();
children.SpliceModels(0, 0, ("leaf label", leaf));
var root = app.CreatePropertyModel();
var rootName = "root";
root.Add("Name", () => rootName, value => rootName = value);
root.Add("Kind", () => rootKind);
root.Add("Children", () => children);
var roots = app.CreatePropertyModel();
roots.EnableTextCollection();
roots.SpliceModels(0, 0, ("root label", root));
tree.SetItemsSource(roots);
var grid = app.FindFleckNode("grid");
grid.SetItemsSource(roots);
var host = app.FindFleckNode("items");
var item = app.CreatePropertyModel();
item.SetDataType("Entry");
item.Add("Kind", () => "File");
item.Add("Unrelated", () => "unchanged");
var source = app.CreatePropertyModel();
source.EnableTextCollection();
source.SpliceModels(0, 0, ("same", item));
host.SetItemsSource(source);
var choice = app.FindFleckNode("choice");
choice.SetItemsSource(source);
app.OpenWindow();
app.Poll();
if (choice.GetChild(TreeKind.Visual, 0).GetChild(TreeKind.Visual, 0).Text != "choice")
{
    throw new InvalidOperationException("ComboBox selector failed");
}
var option = choice.GetChild(TreeKind.Visual, 0);
if (option.GetChild(TreeKind.Visual, 1).Text != "choice")
{
    throw new InvalidOperationException("Selection box must fall back to the item template");
}
choice.SetSelectionBoxItemTemplateSelector(context => context.Label == "same" ? "Compact" : null);
if (option.GetChild(TreeKind.Visual, 1).Text != "compact" || option.GetChild(TreeKind.Visual, 0).Text != "choice")
{
    throw new InvalidOperationException("Selection box selector replaced the popup template");
}
choice.SetSelectionBoxItemTemplateSelector(null);
if (option.GetChild(TreeKind.Visual, 1).Text != "choice")
{
    throw new InvalidOperationException("Selection box selector reset failed");
}
void CheckCells()
{
    var row = grid.GetChild(TreeKind.Visual, 0);
    if (grid.IsRowSelected(row.ItemIdentity))
    {
        throw new InvalidOperationException("Multiple selection must start empty");
    }
    var visual = row.GetChild(TreeKind.Visual, 0);
    if (visual.GetChild(TreeKind.Visual, 0).GetChild(TreeKind.Visual, 0).Text != "root")
    {
        throw new InvalidOperationException("Row decoration lost its data context");
    }
    var cells = visual.GetChild(TreeKind.Visual, 1);
    if (cells.GetChild(TreeKind.Visual, 0).Text != rootKind ||
        cells.GetChild(TreeKind.Visual, 1).GetChild(TreeKind.Visual, 0).Text != "root")
    {
        throw new InvalidOperationException("Template column lost row context");
    }
}
CheckCells();
int cellCalls = 0;
int editorCalls = 0;
bool ValidCell(ItemTemplateContext context) =>
    context.Host == grid && context.ColumnIndex == 1 && context.Identity != 0 &&
    context.Model == root && context.Label == "root label";
grid.SetSelectorDependencies("Kind");
grid.SetCellTemplateSelector(1, context =>
{
    cellCalls++;
    return ValidCell(context) ? "Special" : null;
});
grid.SetCellEditingTemplateSelector(1, context =>
{
    if (ValidCell(context))
    {
        editorCalls++;
    }
    return "Custom";
});
GC.Collect();
var cellVisual = grid.GetChild(TreeKind.Visual, 0).GetChild(TreeKind.Visual, 0).GetChild(TreeKind.Visual, 1);
if (cellVisual.GetChild(TreeKind.Visual, 1).Text != "selected cell" || cellCalls == 0)
{
    throw new InvalidOperationException("SDK cell selector lost host, column or row");
}
int previousCalls = cellCalls;
root.NotifyPropertyChanged("Name");
app.Poll();
if (cellCalls != previousCalls)
{
    throw new InvalidOperationException("Cell selector ignored dependencies");
}
var customInput = grid.GetChild(TreeKind.Visual, 0).BeginCellEdit(1);
if (editorCalls != 1 || customInput.Text != rootName)
{
    throw new InvalidOperationException("SDK editing selector did not run on edit");
}
grid.SetCellEditingTemplateSelector(1, null);
customInput.FinishCellEdit(false);
app.Poll();
grid.SetCellTemplateSelector(1, null);
grid.SetSelectorDependencies();
CheckCells();
var input = grid.GetChild(TreeKind.Visual, 0).BeginCellEdit(1);
if (input.Text != rootName)
{
    throw new InvalidOperationException("Cell editor did not receive row context");
}
input.FinishCellEdit(false);
app.Poll();
CheckCells();
var originalRowId = grid.GetChild(TreeKind.Visual, 0).DebugId;
grid.SortColumn(1);
grid.SetColumnWidth(0, 120);
app.Poll();
CheckCells();
if (grid.GetChild(TreeKind.Visual, 0).DebugId != originalRowId)
{
    throw new InvalidOperationException("Column resize replaced row container");
}
var branch = tree.GetChild(TreeKind.Logical, 0);
if (branch.GetChildCount(TreeKind.Logical) != 0 ||
    branch.GetChild(TreeKind.Visual, 0).GetChild(TreeKind.Visual, 0).Text != "root")
{
    throw new InvalidOperationException("Tree header leaked into logical children");
}
if (ExpansionMarker(branch) != 0)
{
    throw new InvalidOperationException("Tree header should start collapsed");
}
branch.Value = 1;
app.Poll();
var child = branch.GetChild(TreeKind.Logical, 0);
double ExpansionMarker(Node node)
{
    var marker = node.GetChild(TreeKind.Visual, 0).GetChild(TreeKind.Visual, 1);
    return (double)marker.GetProperty(PropertyTarget.Opacity)!;
}
if (ExpansionMarker(branch) != 1 || ExpansionMarker(child) != 0)
{
    throw new InvalidOperationException("Each tree header must read its own expansion state");
}
if (child.GetChild(TreeKind.Visual, 0).GetChild(TreeKind.Visual, 0).Text != "leaf")
{
    throw new InvalidOperationException("Nested header binding failed");
}
var gridRow = grid.GetChild(TreeKind.Visual, 0);
rootKind = "Special";
root.NotifyPropertyChanged("Kind");
app.Poll();
if (grid.GetChild(TreeKind.Visual, 0).DebugId != gridRow.DebugId ||
    gridRow.GetChild(TreeKind.Visual, 0).GetChild(TreeKind.Visual, 1).GetChild(TreeKind.Visual, 1).Text != "selected cell")
{
    throw new InvalidOperationException("Cell selector failed to update the original row");
}
if (branch.GetChild(TreeKind.Visual, 0).Text != "special" ||
    branch.GetChild(TreeKind.Logical, 0).DebugId != child.DebugId)
{
    throw new InvalidOperationException("Changing header replaced a child");
}
var selectedCell = gridRow.GetChild(TreeKind.Visual, 0).GetChild(TreeKind.Visual, 1).GetChild(TreeKind.Visual, 1);
root.NotifyPropertyChanged("Kind");
app.Poll();
if (gridRow.GetChild(TreeKind.Visual, 0).GetChild(TreeKind.Visual, 1).GetChild(TreeKind.Visual, 1).DebugId != selectedCell.DebugId)
{
    throw new InvalidOperationException("Unchanged selection recreated the cell");
}
rootKind = "Regular";
root.NotifyPropertyChanged("Kind");
app.Poll();
CheckCells();
branch.Value = 0;
app.Poll();
if (branch.GetChildCount(TreeKind.Logical) != 0 || branch.GetChild(TreeKind.Visual, 0).GetChild(TreeKind.Visual, 0).Text != "root")
{
    throw new InvalidOperationException("Collapsing a tree removed its header");
}
var content = app.FindFleckNode("content");
content.SetContentTemplateSelector(context => context.Label == "plain" ? "Special" : null);
if (content.GetChild(TreeKind.Visual, 0).Text != "chosen")
{
    throw new InvalidOperationException("Content selector failed");
}
content.SetContentTemplateSelector(null);
if (content.GetChildCount(TreeKind.Visual) != 0 || content.Text != "plain")
{
    throw new InvalidOperationException("Content fallback failed");
}
var row = host.GetChild(TreeKind.Visual, 0);
void Expect(string text)
{
    if (row.GetChild(TreeKind.Visual, 0).Text != text)
    {
        throw new InvalidOperationException($"Expected {text}");
    }
}
Expect("typed");
int calls = 0;
host.SetItemTemplateSelector(context =>
{
    ++calls;
    if (context.Model != item || context.Label != "same" || context.Identity == 0)
    {
        throw new InvalidOperationException("Incorrect item context");
    }
    return "目录";
});
Expect("folder");
try
{
    host.SetItemTemplateSelector(_ => throw new ApplicationException("selector failed"));
    throw new InvalidOperationException("Missing callback error");
}
catch (ApplicationException error) when (error.Message == "selector failed")
{
    Expect("folder");
}
GC.Collect();
GC.WaitForPendingFinalizers();
int styleCalls = 0;
host.SetItemContainerStyleSelector(context =>
{
    if (context.Model != item || context.Identity != row.ItemIdentity || context.Label != "same")
    {
        throw new InvalidOperationException("Incorrect style context");
    }
    ++styleCalls;
    return "淡色";
});
void ExpectOpacity(double expected)
{
    if ((double)row.GetProperty(PropertyTarget.Opacity)! != expected)
    {
        throw new InvalidOperationException("Incorrect container style");
    }
}
ExpectOpacity(0.5);
Expect("folder");
try
{
    host.SetItemContainerStyleSelector(_ => throw new ApplicationException("style failed"));
    throw new InvalidOperationException("Missing style callback error");
}
catch (ApplicationException error) when (error.Message == "style failed")
{
    ExpectOpacity(0.5);
}
GC.Collect();
GC.WaitForPendingFinalizers();
int beforeStyles = styleCalls;
int before = calls;
host.SetSelectorDependencies("Kind");
item.NotifyPropertyChanged("Unrelated");
app.Poll();
if (calls != before || styleCalls != beforeStyles)
{
    throw new InvalidOperationException("Unrelated changes must not reselect the visual or style");
}
item.NotifyPropertyChanged("Kind");
app.Poll();
if (calls <= before || styleCalls <= beforeStyles)
{
    throw new InvalidOperationException("Lost the previous callback");
}
Expect("folder");
host.SetSelectorDependencies();
before = calls;
item.NotifyPropertyChanged("Unrelated");
app.Poll();
if (calls <= before)
{
    throw new InvalidOperationException("Empty dependency list must restore full notification");
}
host.SetItemTemplateSelector(null);
ExpectOpacity(0.5);
host.SetItemContainerStyleSelector(_ => "unknown");
ExpectOpacity(1);
host.SetItemContainerStyleSelector(null);
ExpectOpacity(1);
Expect("typed");
