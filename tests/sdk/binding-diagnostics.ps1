param([Parameter(Mandatory)][string]$SdkRoot)
$ErrorActionPreference = 'Stop'
$env:SunfleckSdkRoot = (Resolve-Path $SdkRoot).Path
$dir = (New-Item -ItemType Directory "$PSScriptRoot/../../out/binding-test-$([guid]::NewGuid().ToString('N'))").FullName
@'
<Project Sdk="Microsoft.NET.Sdk">
  <PropertyGroup>
    <TargetFramework>net10.0</TargetFramework>
    <Nullable>enable</Nullable>
    <WarningsAsErrors>$(WarningsAsErrors);nullable</WarningsAsErrors>
  </PropertyGroup>
  <ItemGroup><SunfleckBindingPage Include="Page.fleck;sub/Other.fleck" /></ItemGroup>
  <Import Project="$(SunfleckSdkRoot)/share/sunfleck/Sunfleck.props" />
</Project>
'@ | Set-Content "$dir/Test.csproj"
@'
namespace Demo;
[System.ComponentModel.TypeConverter(typeof(System.ComponentModel.TypeConverter))]
public abstract class CodeBase { }
public sealed class Code : CodeBase { }
public interface IBaseSelection
{
    int? Number { get; set; }
    int? ReadOnly { get; }
}
public interface ISelection : IBaseSelection { }
public interface IOtherSelection { int? Number { get; } }
public interface IAmbiguous : ISelection, IOtherSelection { }
public sealed record Option(int Id);
public sealed class Editor
{
    public ISelection? Selection { get; }
    public IAmbiguous? Ambiguous { get; }
    public string Name { get; set; } = "";
    public string Title => Name;
    public System.DateTime Created { get; set; }
    public object Dynamic { get; } = new();
    public long LongChoice { get; set; }
    public int? SelectedId { get; set; }
    public System.Collections.Generic.List<Option> Options { get; } = [new(1)];
    public System.Collections.Generic.List<int> Numbers { get; } = [1, 2];
    public System.Collections.IEnumerable Legacy { get; } = new[] { 1, 2 };
    public System.Uri[] Links { get; } = [];
    public System.Version[] Releases { get; } = [];
    public Code[] Codes { get; } = [];
    public System.Windows.Input.ICommand Save => throw new System.NotSupportedException();
}
'@ | Set-Content "$dir/Editor.cs"
New-Item -ItemType Directory "$dir/sub" | Out-Null
'<Window xmlns="urn:sunfleck:v1" Model="Demo.Editor"><TextBlock Text="{Binding Title}"/></Window>' | Set-Content "$dir/sub/Other.fleck"
function Test-FleckBuild([string]$id, [string]$element) {
    @"
<Window xmlns="urn:sunfleck:v1" Model="Demo.Editor">
  $element
</Window>
"@ | Set-Content "$dir/Page.fleck"
    $log = "$dir/$id.log"
    dotnet build $dir -p:NuGetAudit=false > $log 2>&1
    if ($id -like 'valid*') {
        if ($LASTEXITCODE -ne 0) { throw "Unexpected failure. See $log" }
    } elseif ($LASTEXITCODE -eq 0 -or !(Select-String -LiteralPath $log -Pattern "Page\.fleck\(2,\d+\).*?$id")) {
        throw "Expected $id in Page.fleck on line 2. See $log"
    } elseif (Select-String -LiteralPath $log -Pattern "FleckBindings\.g\.cs\(.*CS\d+" -Quiet) {
        throw "Unexpected generated C# error alongside $id. See $log"
    }
    Write-Output "$id passed"
}
Test-FleckBuild valid '<TextBox Text="{Binding Name, Mode=TwoWay}"/>'
Test-FleckBuild validNullableSelection '<ComboBox ItemsSource="{Binding Numbers}" SelectedItem="{Binding Selection.Number}"/>'
Test-FleckBuild validReadOnlySelection '<ComboBox ItemsSource="{Binding Numbers}" SelectedItem="{Binding Selection.ReadOnly, Mode=OneWay}"/>'
Test-FleckBuild validSelectedValue '<ComboBox ItemsSource="{Binding Options}" SelectedValuePath="Id" SelectedValue="{Binding SelectedId, Mode=TwoWay}"/>'
Test-FleckBuild validConverter '<TextBox Text="{Binding Name, Converter=Prefix, Mode=TwoWay}"/>'
Test-FleckBuild validPriority '<TextBox><TextBox.Text><PriorityBinding><Binding Path="Title" Converter="Prefix"/><Binding Path="Name"/></PriorityBinding></TextBox.Text></TextBox>'
Test-FleckBuild validCurrency '<StackPanel><TextBlock Text="{Binding Options/Id}"/><TextBlock Text="{Binding Numbers/}"/><TextBlock Text="{Binding Numbers.CurrentPosition}"/><Button IsEnabled="{Binding Numbers.IsCurrentAfterLast}"/></StackPanel>'
Test-FleckBuild validProjection '<StackPanel><TextBlock Text="{Binding Created.Year}"/><TextBlock Text="{Binding Name.Length}"/></StackPanel>'
Test-FleckBuild validCollection '<StackPanel><TextBlock Text="{Binding Legacy.Count}"/><TextBlock Text="{Binding Numbers.Revision}"/><ListView ItemsSource="{Binding Legacy}"><ListView.ItemTemplate><DataTemplate><TextBlock Text="{Binding Value}"/></DataTemplate></ListView.ItemTemplate></ListView></StackPanel>'
Test-FleckBuild validScalarReferences @'
<StackPanel>
  <DataGrid ItemsSource="{Binding Links}" ItemModel="System.Uri">
    <DataGrid.Columns><DataGridTextColumn Binding="{Binding Value, Mode=OneWay}"/></DataGrid.Columns>
  </DataGrid>
  <DataGrid ItemsSource="{Binding Releases}" ItemModel="System.Version">
    <DataGrid.Columns><DataGridTextColumn Binding="{Binding Value, Mode=OneWay}"/></DataGrid.Columns>
  </DataGrid>
  <DataGrid ItemsSource="{Binding Codes}" ItemModel="Demo.Code">
    <DataGrid.Columns><DataGridTextColumn Binding="{Binding Value, Mode=OneWay}"/></DataGrid.Columns>
  </DataGrid>
</StackPanel>
'@
Test-FleckBuild FLK101 '<TextBlock Text="{Binding Missing}"/>'
Test-FleckBuild FLK101 '<TextBlock Text="{Binding Options/Missing}"/>'
Test-FleckBuild FLK101 '<TextBlock><TextBlock.Text><PriorityBinding><Binding Path="Name"/><Binding Path="Missing"/></PriorityBinding></TextBlock.Text></TextBlock>'
Test-FleckBuild FLK101 '<TextBlock Text="{Binding Ambiguous.Number}"/>'
Test-FleckBuild FLK101 '<ComboBox ItemsSource="{Binding Numbers}" SelectedItem="{Binding Selection.Missing}"/>'
Test-FleckBuild FLK101 '<ComboBox ItemsSource="{Binding Options}" SelectedValuePath="Missing" SelectedValue="{Binding SelectedId}"/>'
Test-FleckBuild FLK101 '<StackPanel DataContext="{Binding Selection}"><TextBlock Text="{Binding Missing}"/></StackPanel>'
Test-FleckBuild FLK101 '<ListView ItemsSource="{Binding Links}"><ListView.ItemTemplate><DataTemplate><TextBlock Text="{Binding Missing}"/></DataTemplate></ListView.ItemTemplate></ListView>'
Test-FleckBuild FLK102 '<TextBox Text="{Binding Title, Mode=TwoWay}"/>'
Test-FleckBuild FLK102 '<TextBox Text="{Binding Numbers.CurrentPosition}"/>'
Test-FleckBuild FLK102 '<TextBox><TextBox.Text><PriorityBinding><Binding Path="Title"/><Binding Path="Name"/></PriorityBinding></TextBox.Text></TextBox>'
Test-FleckBuild FLK102 '<TextBox Text="{Binding Title, Converter=Prefix, Mode=TwoWay}"/>'
Test-FleckBuild FLK102 '<ComboBox ItemsSource="{Binding Numbers}" SelectedItem="{Binding Selection.ReadOnly}"/>'
Test-FleckBuild FLK102 '<DataGrid ItemsSource="{Binding Numbers}" ItemModel="System.Int32"><DataGrid.Columns><DataGridTextColumn Binding="{Binding Value, Mode=TwoWay}"/></DataGrid.Columns></DataGrid>'
Test-FleckBuild FLK103 '<Button Command="{Binding Name}"/>'
Test-FleckBuild FLK104 '<ComboBox ItemsSource="{Binding Numbers}" SelectedItem="{Binding LongChoice}"/>'
Test-FleckBuild FLK104 '<ComboBox ItemsSource="{Binding Options}" SelectedValuePath="Id" SelectedValue="{Binding LongChoice}"/>'
Test-FleckBuild FLK104 '<Button IsEnabled="{Binding Name}"/>'
Test-FleckBuild FLK105 '<TextBlock Text="{Binding Dynamic.Name}"/>'
Test-FleckBuild validAfterEdit '<Button Command="{Binding Save}"/>'
dotnet run --project "$PSScriptRoot/compiled" -p:NuGetAudit=false
if ($LASTEXITCODE -ne 0) { throw 'Compiled binding smoke test failed' }
