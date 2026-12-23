param([Parameter(Mandatory)][string]$SdkRoot)
$ErrorActionPreference = 'Stop'
$env:SunfleckSdkRoot = (Resolve-Path $SdkRoot).Path
$dir = (New-Item -ItemType Directory "$PSScriptRoot/../../out/binding-test-$([guid]::NewGuid().ToString('N'))").FullName
@'
<Project Sdk="Microsoft.NET.Sdk">
  <PropertyGroup><TargetFramework>net10.0</TargetFramework></PropertyGroup>
  <ItemGroup><SunfleckBindingPage Include="Page.fleck;sub/Other.fleck" /></ItemGroup>
  <Import Project="$(SunfleckSdkRoot)/share/sunfleck/Sunfleck.props" />
</Project>
'@ | Set-Content "$dir/Test.csproj"
@'
namespace Demo;
public sealed class Editor
{
    public string Name { get; set; } = "";
    public string Title => Name;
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
    }
    Write-Output "$id passed"
}
Test-FleckBuild valid '<TextBox Text="{Binding Name, Mode=TwoWay}"/>'
Test-FleckBuild FLK101 '<TextBlock Text="{Binding Missing}"/>'
Test-FleckBuild FLK102 '<TextBox Text="{Binding Title, Mode=TwoWay}"/>'
Test-FleckBuild FLK103 '<Button Command="{Binding Name}"/>'
Test-FleckBuild validAfterEdit '<Button Command="{Binding Save}"/>'
