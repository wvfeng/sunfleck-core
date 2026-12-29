# 安装式 SDK 与独立消费

模型、队列配置与各入口的边界见[容量与资源限制](limits.md)。

框架和 SDK 的发布版本取自根 CMake 的 `PROJECT_VERSION`。VS Code 和 Visual Studio 扩展由开发工具仓库单独发布。安装包括 C/C++ 头文件、原生库、可选 `fleckc`、CMake 导出以及启用 C# 时的 .NET 10 程序集和原生共享库。

SDK 1.3.3 沿用 API v5 和 Fleck 资源 v16。Windows 11 上的 Dock 主窗和浮窗默认使用系统外框。阅读 [SDK 迁移](sdk-migration.md) 了解兼容性和重建步骤。

普通按钮与切换按钮默认居中，Auto 宽度按内容和密度测量。旧页面需要左对齐时请显式设置 `TextAlignment="Left"`。

安装后的 `share/sunfleck/examples/command-bar.fleck` 演示内置图标、六种按钮外观、纯图标命令、分组、溢出和等宽 Flex。缩窄窗口或点击更多按钮可查看菜单。`commands.fleck` 保留不使用新属性的原有示例。两个示例只展示界面，应用可绑定自己的命令。

Microsoft Fluent System Icons 已编入静态库和原生共享库。程序可在离线环境运行。名称表和上游文件映射见 `share/sunfleck/fluent-icons/names.txt`，分发时请包含 `share/sunfleck/licenses/Microsoft-Fluent-System-Icons-LICENSE`。

Windows TextBox 保留 1.2.3 的超长无换行段落分块排版，以及 1.2.2 的嵌套滚动修复。

1.2.1 增加 C++ 强类型命令、异步状态绑定、计算属性依赖、批量通知、自动验证和集合视图增量刷新。请参阅 [C++ MVVM 指南](https://github.com/wvfeng/sunfleck-docs/blob/v1.2.1/guides/cpp-mvvm.md)。

1.2.0 支持在 XML 和编译后的 Fleck 页面中使用 `CommandParameter="dialog"` 等固定字符串。`CheckBox`、`RadioButton`、`Switch` 和 `ToggleButton` 的 `Value` 可写 `true` 或 `false`，原有的 `1` 和 `0` 仍然有效。列表索引和滑块数值继续使用整数。

Windows x64 可在 MSVC 开发者终端中构建包含四种链接组合的 SDK。

```powershell
cmake -S . -B out/sdk-build -G Ninja -DCMAKE_BUILD_TYPE=Release -DUI_BUILD_MSVC_MT=ON -DUI_BUILD_CSHARP=ON -DUI_BUILD_EXAMPLES=OFF -DUI_BUILD_DEMOS=OFF -DBUILD_TESTING=OFF
cmake --build out/sdk-build --target sunfleck sunfleck_mt sunfleck_native sunfleck_native_mt fleckc sunfleck_sdk_managed
cmake --install out/sdk-build --prefix C:/SDK/Sunfleck
```

自动本机验收入口为 `pwsh -NoProfile -File tools/sdk/validate.ps1`，它使用独立输出、将 SDK 移到含空格的新前缀，再复制安装内的消费示例到临时目录，验证三个语言入口。不需要修改系统安装目录。验收产物见脚本输出的报告。

## macOS 安装与复验

准备 Apple Command Line Tools、CMake 和同架构的 .NET 10 SDK。启用 C# 时使用以下命令将 SDK 安装到仓库内的独立目录。只需要 C/C++ 时，可关闭 `UI_BUILD_CSHARP`，并构建 `sunfleck` 与 `fleckc`。

```sh
cmake -S . -B out/macos-sdk-build -G "Unix Makefiles" -DCMAKE_BUILD_TYPE=Release \
  -DUI_BUILD_CSHARP=ON -DUI_BUILD_EXAMPLES=OFF -DUI_BUILD_DEMOS=OFF -DBUILD_TESTING=OFF
cmake --build out/macos-sdk-build --target sunfleck fleckc sunfleck_sdk_managed
cmake --install out/macos-sdk-build --prefix "$PWD/out/macos-sdk"
```

将安装包内的示例复制到新的独立目录。传入 SDK 的绝对路径，可在移动安装树后用同一方式复验。

```sh
sdk="$PWD/out/macos-sdk"
cp -R "$sdk/share/sunfleck/examples" out/macos-sdk-consumer
cmake -S out/macos-sdk-consumer -B out/macos-sdk-consumer-build \
  -DCMAKE_PREFIX_PATH="$sdk" -DCMAKE_BUILD_TYPE=Release
cmake --build out/macos-sdk-consumer-build
ctest --test-dir out/macos-sdk-consumer-build --output-on-failure
dotnet publish out/macos-sdk-consumer/Consumer.csproj -c Release \
  "-p:SunfleckSdkRoot=$sdk" -o out/macos-sdk-consumer-publish
dotnet out/macos-sdk-consumer-publish/Consumer.dll
```

C# 构建和发布会将 `libsunfleck_native.dylib` 复制到应用目录。使用 `Renderer.Metal` 的窗口需要在 macOS 图形会话的主线程打开。[原生 SDK 验收](validation.md#原生桌面与-sdk)

## C 与 C++

### Windows x64 选择框架和 CRT

在同一个 Windows Release SDK 中，C 和 C++ 应用可按目标选择链接组合。下面的工程默认使用静态 Sunfleck 和静态 CRT。切换选项后重新配置并编译应用即可。

```cmake
cmake_minimum_required(VERSION 3.25)
project(Example LANGUAGES CXX)
find_package(Sunfleck CONFIG REQUIRED)
add_executable(MyApp main.cpp)
set(APP_SUNFLECK STATIC CACHE STRING "STATIC or SHARED")
set(APP_CRT MT CACHE STRING "MD or MT")
sunfleck_link_msvc(MyApp ${APP_SUNFLECK} ${APP_CRT})
```

```powershell
cmake -S . -B build -DCMAKE_PREFIX_PATH=C:/SDK/Sunfleck -DAPP_SUNFLECK=SHARED -DAPP_CRT=MD
cmake --build build --config Release
```

| 参数 | CMake 导入目标 | 链接库 | 运行时需部署的 Sunfleck DLL | VC++ 动态运行库 |
| --- | --- | --- | --- | --- |
| `STATIC MD` | `Sunfleck::sunfleck` | `sunfleck.lib` | 无 | 需要 |
| `STATIC MT` | `Sunfleck::sunfleck_mt` | `sunfleck_mt.lib` | 无 | 无需 |
| `SHARED MD` | `Sunfleck::sunfleck_native` | `sunfleck_native.lib` | `sunfleck_native.dll` | 需要 |
| `SHARED MT` | `Sunfleck::sunfleck_native_mt` | `sunfleck_native_mt.lib` | `sunfleck_native_mt.dll` | 无需 |

`sunfleck_link_msvc` 设置应用目标的 `MSVC_RUNTIME_LIBRARY`、链接对应库，并在动态链接时将 DLL 复制到程序目录。直接使用导入目标或 Visual Studio 工程时，请自行匹配“C/C++ → 代码生成 → 运行库”，确保链接到同一个 EXE 或 DLL 的其他静态库也使用相同 CRT。使用 Release 包时请选择 Release 配置。Debug 需要另行构建匹配的 SDK。

`STATIC MT` 允许仅分发应用 EXE，前提是应用的其他依赖和资源也已静态链接或嵌入。Windows 系统 DLL 仍由系统提供。使用 `SHARED MT` 时，应用和 DLL 各自拥有 CRT 状态，应由分配内存的一方负责释放，跨模块使用 SDK 的句柄和销毁接口。

Windows 发布脚本开启 `UI_BUILD_MSVC_MT`。自行构建时此选项默认关闭。可选的 Skia D3D12 构建依赖固定为 `/MD`，不支持该选项。C# 绑定和构建工具 `fleckc` 继续使用默认的 `/MD` 版本。

### 通用桌面链接方式

Windows x64、Linux x64、macOS arm64 的发布流程都开启 `UI_BUILD_CSHARP=ON`，同一份桌面 SDK 包含两种 C/C++ 链接方式。C++ 封装调用同一套 C ABI。

| CMake 目标 | 链接方式 | 应用部署 |
| --- | --- | --- |
| `Sunfleck::sunfleck` | 静态 | Windows 链接 `sunfleck.lib`，Unix 链接 `libsunfleck.a`。无需随应用分发 Sunfleck 共享库，仍需平台运行库。 |
| `Sunfleck::sunfleck_native` | 动态 | Windows 链接导入库 `sunfleck_native.lib` 并复制 `sunfleck_native.dll` 到应用目录。Linux 和 macOS 需确保运行时能找到对应的 `.so` 或 `.dylib`。 |

自建桌面 SDK 时，关闭 `UI_BUILD_CSHARP` 只生成静态库。Web/Wasm 发布流程仅提供静态链接。桌面发布验收使用 `-DSUNFLECK_TEST_SHARED=ON`，分别构建并运行静态和动态版本的 C、C++ 示例。

消费工程通过 `-DCMAKE_PREFIX_PATH=<SDK安装目录>` 找到 SDK：

```cmake
find_package(Sunfleck 1.3.3 CONFIG REQUIRED)
target_link_libraries(MyApp PRIVATE Sunfleck::sunfleck)
sunfleck_compile_page(page_bindings INPUT main.fleck OUTPUT bindings.hpp FORMAT cpp SYMBOL load_main)
add_dependencies(MyApp page_bindings)
target_include_directories(MyApp PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
```

改用动态链接时，将上例的 `target_link_libraries` 一行替换为以下配置。

```cmake
target_link_libraries(MyApp PRIVATE Sunfleck::sunfleck_native)
if(WIN32)
  add_custom_command(TARGET MyApp POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different
      "$<TARGET_FILE:Sunfleck::sunfleck_native>" "$<TARGET_FILE_DIR:MyApp>"
    VERBATIM)
endif()
```

`Sunfleck::fleckc` 为安装的编译工具，生成头按 Fleck 声明自动适配字段、属性和命令。先包含模型定义，再包含生成头；`sunfleck::generated::load_main::load(app, model, xml)` 可加载原始 XML。完整 C/C++ 消费示例位于 SDK 的 `share/sunfleck/examples`。

## 复选框

C# 和 C++ 的 `CheckBox` 继承 `ToggleButton`。C# 的 `IsChecked` 为 `bool?`，可用 `null` 表示半选。C++ 用 `isChecked()`、`setChecked(bool)`、`isIndeterminate()` 和 `setIndeterminate()`。C 的 `ui_CheckBox_IsCheckedProperty` 指向原有的 `UI_PROPERTY_VALUE`。

未选中、已选中、半选对应 `Value` 的 0、1、2。半选显示横杠。设置 `IsThreeState="true"` 后可以循环切换三种状态，默认只切换两种。双向绑定普通布尔字段时保留两态。保存三态可用 `Value` 绑定整数字段，C# 也可将 `IsChecked` 绑定到 `bool?` 属性。

Fleck 中 `IsChecked` 和 `Value` 共用一个状态，同一元素只设置其一。下例把默认 18 DIP 的方框放大到 36 DIP。显式指定高度时，方框和对号按实际高度的一半缩放，受可用宽度限制。文字大小由 `FontSize` 控制。

```xml
<CheckBox Text="同步文件夹" Height="72" IsThreeState="true" IsChecked="null"/>
```

## 控件属性和迁移

内置控件的 C++ 与 C# 类型由同一份 Fleck 定义生成。C 的结构体布局和访问路径保持不变。语言服务通过类型目录中的 `baseType` 和 `declaringType` 查找声明。原生属性与绑定能力分别判断，未开放绑定的属性也能通过相应的原生属性编号读写，例如 `InfoBar.Severity`、`Dialog.OverlayOpacity`、`TextBlock.IsTextSelectionEnabled` 和图形的坐标、填充、描边。

| 直接基类 | 派生控件 | 共同能力 |
| --- | --- | --- |
| ButtonBase | Button、ToggleButton | 文本、命令、图标、外观、辅助名称、提示和圆角 |
| ToggleButton | CheckBox | 选中、未选中和半选状态 |
| CheckableBase | RadioButton、Switch | 布尔选中状态与命令 |
| RangeBase | Slider、SpinBox、ProgressBar | 范围上下界和模板 |
| TextBoxBase | TextBox、PasswordBox | 编辑文本、拖放和命令 |
| ItemsControlBase | ItemsControl、TreeView、DataGrid、MenuBar、ToolBar、Selector | 数据集合及容器样式 |
| Selector | ListView、ComboBox、TabView、NavigationView | 索引、选中模型和命令 |

更新 SDK 后请重新编译调用方。原先将 `Button` 作为 `LayoutElement` 传递的代码，可根据用途改用 `ButtonBase` 或 `VisualElement`。按钮仍支持 `Spacing` 和 `Padding`。普通 Button 与 Hyperlink 的 `Value` 保留给既有回调，新增页面应使用命令处理激活。C# 的 `CommandParameter` 改为 `object?`，支持绑定数值、布尔、字符串和模型，未设置时为 null。读取时可使用类型匹配，原先直接赋给字符串的代码改用 `as string` 或按需转换。

### 选择与绑定

`RadioButton` 和 `Switch` 的 `IsChecked` 为 bool。同一父容器内点击另一个 RadioButton 时，原选项和新选项都会更新各自的双向绑定。普通 ToggleButton 可手动设置半选，默认仍按两态切换。CheckBox 的 `Icon` 可替换选中标记，`Padding` 可调留白，`ToolTip`、`AccessibleName` 可为无标签选项补充说明。溢出选项只在支持溢出菜单的命令宿主中生效。

`TreeItem.IsExpanded` 和选择容器的 `SelectedIndex` 都是本控件 `Value` 的别名，声明时不能同时写同一槽位的两个名字。索引从 0 开始，静态选项按子元素顺序编号。DockGroup 也支持 `SelectedIndex`。模型集合可在 Selector 上用 `SelectedItem` 按模型实例选择。若仅用纯文本条目，请绑定索引。DataGrid 的单选和多选分别使用 `SelectedItem` 与 `SelectedItems`，可将对应的可空属性清空。

```xml
<StackPanel>
  <ComboBox SelectedIndex="{Binding Index}">
    <ListItem Text="标准"/>
    <ListItem Text="紧凑"/>
  </ComboBox>
  <ListView ItemsSource="{Binding Rows}" SelectedItem="{Binding Current}"/>
  <TreeView>
    <TreeItem Text="文件" IsExpanded="true"><TreeItem Text="项目"/></TreeItem>
  </TreeView>
  <Switch Text="自动保存" IsChecked="{Binding AutoSave}"/>
</StackPanel>
```

### 范围和主题

默认范围为 0 到 100。Slider 的 `Minimum`、`Maximum`、`Value` 和 `SmallChange` 使用双精度浮点数，步长必须为正。未指定步长时可连续拖动，方向键每次调整 5。设置 `SmallChange="0.125"` 后，拖动和方向键使用指定步长。用 C# 强类型属性 `Slider.Value` 或 `Node.GetProperty(PropertyTarget.Value)` 读取小数，兼容接口 `Node.Value` 仍返回无符号整数。SpinBox 和 ProgressBar 的上下限为 0 到 2147483647 之间的整数，SpinBox 支持正整数步长。

Fleck 中未设置 Value 时从下界开始，显式越界值会被拒绝。运行时缩小范围会将当前值限制到新范围内。用代码把整个区间提高到 100 以上时应先设置上界。ProgressBar 的 Value 默认单向绑定，Slider 和 SpinBox 默认双向绑定。

```xml
<StackPanel>
  <SpinBox Minimum="10" Maximum="250" SmallChange="5" Value="{Binding Count}"/>
  <Slider Height="48" Minimum="10" Maximum="250" SmallChange="5" Value="{Binding Count}"/>
  <ProgressBar Height="48" Minimum="10" Maximum="250" Value="{Binding Count}"/>
</StackPanel>
```

未指定高度时保留主题默认尺寸。显式高度可调整指示器、滑块与轨道尺寸，可用宽度会限制图形大小。文字单独使用 `FontSize`。主题可通过 `info.success`、`info.warning` 和 `info.error` 配置 InfoBar 的语义色，使用六位 RGB 色值。自定义主题应同时检查禁用、悬停、按下和键盘焦点效果。

## 动态资源

内建元素可在局部属性、样式 Setter 和触发器 Setter 中写入 `{DynamicResource 键名}`。可用范围包括 `Text`、`Content`、`PlaceholderText`、`IsEnabled`、`Value`、尺寸与对齐、字体、颜色、边框、变换、`Dialog.OverlayOpacity`、`InfoBar.Severity` 和图形的坐标、描边、填充与路径数据。用 `fleckc --schema` 导出的 `dynamicResource` 字段检查具体标签与属性组合。

```xml
<Window xmlns="urn:sunfleck:v1">
  <Window.Resources>
    <Resource Key="Title" Value="文件名"/>
    <Resource Key="ColumnSize" Value="2*"/>
  </Window.Resources>
  <StackPanel Id="scope">
    <TextBlock Text="{DynamicResource Title}"/>
    <DataGrid>
      <DataGrid.Columns>
        <DataGridTextColumn Header="{DynamicResource Title}"
                            Width="{DynamicResource ColumnSize}"
                            Binding="{Binding Name}"/>
      </DataGrid.Columns>
    </DataGrid>
  </StackPanel>
</Window>
```

例如在 C# 中对上面的 `scope` 节点调用 `scope.SetResource("Title", "Name")`，文本和表头会同步刷新。调用 `scope.ClearResource("Title")` 后，两处恢复为“文件名”。查找时依次检查当前元素及逻辑祖先上的运行时覆盖和 Fleck 声明，然后检查应用与主题资源。

`DataGridTextColumn` 和 `DataGridTemplateColumn` 的 `Header` 与 `Width` 在所属 DataGrid 的作用域查找资源。修改标题保留单元格模板。列宽支持固定值、`Auto`、`*`、`2*` 等比例值，`0` 可隐藏列。资源缺失时标题回退到绑定路径，宽度回退到 120。显式调用 `setColumnHeader` 或 `setColumnWidth` 只解除对应列的这一项资源引用。

动态资源面向属性值。模型、命令、模板和结构声明（如 `ItemsSource`、`DataContext`、`SelectedItems`、`Command`、`Style`、`Template` 和 `Grid.ColumnDefinitions`）仍使用各自的绑定或声明语法。索引型 `Value` 需有对应选项，触发器不能设置索引型 `Value` 或自身条件属性。颜色资源使用 `#RRGGBB` 或 `#AARRGGBB`。

## DataGrid 的动态列和层级行

`Header` 和 `Width` 从 DataGrid 的数据上下文读取，列上的 `Binding`、单元格模板和 `RowDepthPath` 从每行的模型读取。以下示例中 `Rows` 和 `Chosen` 是两个独立的模型集合，行模型导出字符串 `Name`、`Status` 和整数 `Depth`。

```xml
<DataGrid ItemsSource="{Binding Rows}" SelectionMode="Multiple"
          SelectedItems="{Binding Chosen, Mode=TwoWay}" RowDepthPath="Depth">
  <DataGrid.Columns>
    <DataGridTemplateColumn Header="{Binding View.NameTitle}"
                            Width="{Binding NameWidth, Mode=TwoWay}" Binding="{Binding Name}">
      <DataGridTemplateColumn.CellTemplate>
        <DataTemplate><TextBlock Text="{Binding Name}"/></DataTemplate>
      </DataGridTemplateColumn.CellTemplate>
    </DataGridTemplateColumn>
    <DataGridTextColumn Header="状态" Binding="{Binding Status}" Width="Auto"/>
    <DataGridTextColumn Header="说明" Binding="{Binding Name}" Width="*"/>
  </DataGrid.Columns>
</DataGrid>
```

- 语言切换时通知表头字段变化，或调用 C++ `grid.setColumnHeader(0, caption.c_str())`。单独改表头保留单元格模板、编辑模板和选择器。使用 `setGridColumns` 会替换整组列。
- 固定宽度为逻辑像素，最小 16，0 表示隐藏。`Auto` 测量标题和已实现的可见单元格，滚动时可能改变。`*` 和 `2*` 按权重分配剩余宽度。运行时用 `setColumnSize(1, "2*")` 切换。宽度绑定接受整数、数值、长度或字符串，默认单向。拖动列边界改为固定宽度，显式 TwoWay 会写回可写字段。
- `grid.onGridChanged(handler, context)` 同步通知列宽、排序和选择变化。列索引从 0 开始。回调只读取事件参数，修改控件请延后执行。C# 使用 `OnGridChanged`，C 使用 `ui_data_grid_set_changed_handler`。
- `SelectedItems` 默认双向同步可修改的集合内容，可以绑定只读的集合引用。按行模型实例匹配，纯文本行按标签匹配。要区分同名行，请为每行提供不同模型实例。C++ `selectedItems()` 和 `setSelectedItems(ids)` 使用源集合内的行身份，与排序后的索引无关。
- 普通表格省略 `RowDepthPath`。层级行使用先序排列的扁平集合，首行深度 0，往下最多增加一级，最大深度 128。点击箭头或调用 `setRowExpanded(identity, false)` 折叠子树。排序只重排同级行，折叠时多选集合保留隐藏行。

## C#

消费项目导入 SDK 的 `share/sunfleck/Sunfleck.props`：

```xml
<Import Project="$(SunfleckSdkRoot)/share/sunfleck/Sunfleck.props" />
```

构建时传入 `-p:SunfleckSdkRoot=<安装目录>`。props 引用 `lib/net10.0/Sunfleck.dll`，并把对应平台的原生库复制到构建和发布输出。完整示例为安装包内的 `Consumer.csproj`；应用运行需要 .NET 10，Windows 原生库需要匹配架构的 MSVC 运行库。

## 配置与交付范围

Windows 安装式验收默认使用 x64 Release、MSVC 与动态 CRT，消费方应匹配 ABI、架构和构建配置。Linux 依赖通过 CMake 查找 Threads、X11/Xext 和 FreeType。独立 C++ Wasm 项目可以使用安装式 SDK，配置示例见 [文档站维护](../../docs/guides/documentation-site.md#准备-wasm-sdk)。.NET 的浏览器构建见 [Web 交付](web-delivery.md)。

安装布局支持整体移动；C++ 生成头中的应用源码位置属于消费工程自身的调试元数据。SDK 不包含 IDE VSIX、运行时字体或操作系统运行库，交付清单见 [分发与候选包](distribution.md)。

当前验证范围见 [验证与复现](validation.md)；安装与消费者须使用同一源码候选。

## 按语言分发与内建类型导航

完整安装树可用 `tools/sdk/package-language.py` 拆分为单语言 Windows SDK 和独立编辑器工具。输出目录必须不存在；该入口不覆盖应用代码。

```powershell
python tools/sdk/package-language.py --language c --sdk out/components-sdk --tools out/devtools/tools/development --output out/c-distribution
```

`--language` 支持 c、cpp、csharp。每份输出包括：

- `sdk`：本语言的公开声明、运行库及构建依赖。C 为 ui.h/elements.h 和原生库；C++ 为 .hpp、必需的 C ABI ui.h 和原生库；C# 为程序集、原生运行库、组件生成器、MSBuild 配置及完整的 C# 参考源码工程。
- `.tools/fleck`：共用 .NET 语言服务及依赖，与应用 SDK 分开。C/C++ 应用不链接这些托管程序集；编辑器仍需 .NET 10。
- `fleck.project.json`：language 和 sdk 路径。SDK 的 fleck.types.json 保存相对路径与类型/属性源码位置，整体移动后仍可定位。

VS Code 设置 `sunfleck.serverPath` 为 `${workspaceFolder}/.tools/fleck/Sunfleck.Development.dll`。C# 的模型导出工具也可使用该目录。C# 项目应通过 DefaultItemExcludes 排除 sdk/** 和 .tools/**，避免把接口定义当作应用源文件编译。

C# SDK 的 `types/Sunfleck.Navigation.csproj` 为独立的源码导航工程。将它与应用项目一起加入解决方案，并在 VS Code 的 `dotnet.defaultSolution` 中选择该解决方案，官方 C# 扩展即可继续解析父类、泛型属性描述和 partial 类型。应用仍通过 Sunfleck.props 引用 SDK 中的 Sunfleck.dll；不要给应用添加指向导航工程的 ProjectReference。完整安装树中的导航工程位于 `share/sunfleck/types`，按语言打包后位于 `sdk/types`。

例如应用的 `.slnx` 可以包含：

```xml
<Solution>
  <Project Path="MyApp.csproj" />
  <Folder Name="/SDK Reference Source/">
    <Project Path="sdk/types/Sunfleck.Navigation.csproj" />
  </Folder>
</Solution>
```

Fleck 的定义查询使用 SDK 元数据；打开 `.cs` 后继续按 F12 则由 C# 扩展解析，因此仅复制 Elements.cs 和 Components.cs 不够。FrameworkElement 为 partial 类，定义分别位于 Components.cs 和 FrameworkElement.cs；DataContextProperty 位于 Components.cs。多个定义时编辑器可能显示候选列表。已有窗口更新 SDK 和解决方案后执行 Developer: Reload Window。

内建声明与导航映射由 `tools/development/generate-element-types.py <schema.json>` 同时生成，覆盖普通节点、文档根及主题标签，数量以当前生成 schema 为准。公开声明保留属性类型、可绑定性及默认方向；不会把原本不可绑定的布局属性变成绑定目标。

```cpp
#include <sunfleck/elements.hpp>
sunfleck::elements::Slider slider(app);
slider.bind(sunfleck::elements::Slider::ValueProperty, model, "Score");
```

C 对应 `ui_Slider_create(app, &slider)` 与 `ui_element_bind(ui_Slider_node(&slider), &ui_Slider_ValueProperty, model, "Score", UI_BIND_DEFAULT)`。实例均借用 App 管理的原生节点，不独立销毁节点。

内建视觉控件继承 VisualElement 的公共属性；布局控件再继承 LayoutElement 的 Spacing/Padding。各语言 SDK 的映射包含 declaringType，继承属性定位到父类声明。C 的公共描述使用兼容宏别名，实例改用首成员嵌入父类，使用 ui_控件名_node 访问原生节点。

组件公共属性导航还需要随包的 componentAttributes 映射：C 的 component_attributes.h、C++ 的 components.hpp、C# 的 types/Components.cs。package-language.py 会同时复制并重定向这些相对路径。语言服务共用宿主视觉属性的类型、绑定能力和源码位置，DataContext/Template 则使用组件父类的专用描述。


组件独立消费检查使用 `python tests/sdk/check_components.py --sdk <安装目录> --configuration Release`；安装的是 Debug SDK 时选择 `--configuration Debug`（默认）。原生消费者必须与 SDK 的配置一致，避免 MSVC CRT 与迭代器调试级别不匹配。

## 为多个模型生成 C++ 绑定

在入口 Window 或外部 UserControl 上声明 `Model="vm:Desktop"`，在集合上声明 `ItemModel="vm:Row"`。前缀可以从 `xmlns:vm="cpp-namespace:Example"` 引入。DataTemplate 可以显式指定 `Model`，默认使用所属集合的元素类型。ItemsSource、SelectedItems 和 DataGrid 列头使用外层模型，列值、行模板、选择器和单元格命令使用行模型。独立资源字典中可同时使用 DataType 匹配模板和 Model 声明绑定类型。

```cmake
sunfleck_compile_page(desktop_page INPUT Views/MainWindow.fleck OUTPUT main_page.c
  FORMAT c SYMBOL desktop BINDINGS main_page.hpp)
add_dependencies(MyApp desktop_page)
target_sources(MyApp PRIVATE main_page.c main_page.hpp)
target_include_directories(MyApp PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
```

生成头按完整类型名提供 `sunfleck::generated::desktop::bind(app, instance)` 重载。用 `load(app, desktop)` 加载主页面。对声明了 `ItemModel` 的集合控件，C++ 的 `ItemsSource` 可以绑定到 `sunfleck::ObservableCollection<Row>` 字段或返回该集合引用的 getter。生成代码自动绑定每行的属性、命令和嵌套集合。已有的 `ui_model*` 集合仍可配合手工行适配器使用。迁移已有项目时可删除展开 Fleck 的脚本和逐模型生成命令。未声明类型的页面仍可使用动态模型。

```cpp
#include <sunfleck/binding.hpp>

struct Row : sunfleck::ObservableObject {
    std::string state;
    const std::string& status() const { return state; }
    void setStatus(std::string value) { setProperty(state, std::move(value), "status"); }
    sunfleck::ObservableProperty<int> progress{0};
};
```

实体代码可以分别调用 `row.setStatus("Running")` 和 `row.progress = 50`。Fleck 绑定使用 `{Binding status}` 和 `{Binding progress}`。需要动态创建绑定时使用 `editor.setBinding(editor.TextProperty, sunfleck::Binding::from(row, "status", &Row::status, &Row::setStatus))`。C# 可直接调用 `editor.SetBinding(TextBox.TextProperty, new Binding(nameof(Row.Status)) { Source = row })`。显式实体应在绑定期间保持有效。参见[跨文件用例](../tests/fixtures/scoped/Page.fleck)和[通知、写回与行命令测试](../tests/scoped_bindings.cpp)。

## C++ 强类型集合

引入 `<sunfleck/observable_collection.hpp>`，在模型中声明 `sunfleck::ObservableCollection<ContainerRow> containers;`。如果行构造函数接受名称，用 `containers.emplaceBack("id-1", "数据库")` 原位构造实体，或通过 `containers.add(row, "id-1")` 添加值。可以先填充集合，再加载页面。绑定页面持有行适配器，释放页面后数据仍保留在集合中。页面和绑定期间的集合操作均在所属 UI 线程进行，页面必须先于 App 和根模型释放。

后台查询返回完整列表时，通过 `app.post` 在 UI 线程调用 `containers.reconcile(snapshot, &Record::id, &Record::data)`。键和具体行类型相同的实体在重新排序后保留原地址、行标识和绑定。相等的值不会刷新。返回值表示结构是否变化，适合决定是否按业务键更新选择。可用 `containers.selectInto(selection, includeKey)` 将匹配的行填入启用了文本集合的 `PropertyModel`。

主动调用 `replace` 会生成新身份。移除行时，SDK 在回调结束后的安全时点断开属性订阅，取消并等待该行的异步命令，然后释放实体。工作线程应响应取消令牌。参见[嵌套行模板](../tests/fixtures/observable.fleck)和[行生命周期测试](../tests/observable_collection.cpp)。

### 1.2.0 的选择集合与绑定实例

在数据集合之后声明 `sunfleck::SelectionCollection<ContainerRow> selectedContainers{containers};`。给同一个 DataGrid 绑定 `ItemsSource="{Binding containers}"` 和 `SelectedItems="{Binding selectedContainers}"`。`selectedContainers.select(0)` 选中首行，`select(1, true)` 切换第二行并保留其他选择。通过索引读取的是源集合的原始行。移动或按键刷新保持选中行身份。应用无需手动保活行或回写选择集合。

`BindingOperations::getBindingExpression` 可查询目标上的绑定实例。`isAttached()` 判断实例是否已被替换，`updateTarget()` 刷新目标，`updateSource()` 提交待写回的值。C# 提供对应的 PascalCase API。目标控件销毁后不再使用其绑定表达式。

编程式相对源通过 `ui_node_bind_relative_source` 接入原生引擎。C++ 使用 `Binding("Width").relativeSource(RelativeSource::Self)`，C# 使用 `new Binding("Width") { RelativeSource = RelativeSource.Self }`。模板内选择 `TemplatedParent` 可读取宿主属性或行状态。指定 `FindAncestor` 时需同时提供祖先类型。切换模板后请重新获取目标节点。示例见[相对源测试](../tests/scoped_bindings.cpp)。

1.2.0 新增原生选择回调、相对源与绑定状态入口。请配套使用同版本的托管程序集、头文件、原生库与 fleckc，更新后重新生成页面和源码映射。

## C# 实体集合

`CollectionView<T>` 支持 `CurrentItem`、`CurrentPosition`、`MoveCurrentToNext()`、`MoveCurrentToPrevious()` 和按位置导航。路径 `Rows/Name` 读取或编辑当前行的 Name。列表和单选 DataGrid 可设置 `IsSynchronizedWithCurrentItem="True"` 让选择与当前位置双向同步。用 `CurrentChanging` 取消可取消的导航，用 `CurrentChanged` 观察最终位置。

在目标属性元素内声明 `PriorityBinding` 时，按顺序使用首个可用的 `Binding`，由 `BindingExpression.ActivePath` 报告当前路径。对表单容器设置 `BindingGroup` 可延迟默认双向绑定的写回。通过 `ValidationRules` 读取类型转换后的提议值，`ValidateWithoutUpdate()` 仅校验，`UpdateSources()` 更新源，`CommitEdit()` 结束会话，`CancelEdit()` 撤销由 `BeginEdit()` 启动的编辑。模型可实现 `IEditableObject` 管理自身的编辑生命周期。

这些操作共用原生绑定引擎。C 使用 `ui_node_bind_model_options`、`ui_node_bind_priority_options`、`ui_collection_move_current_to_position` 和 `ui_binding_group_commit_edit`。C++ 在 `<sunfleck/binding.hpp>` 中提供 `Binding`、`PriorityBinding` 和 `BindingGroup`。可调用 `BindingExpression::activePath()` 获取当前候选。组内显式指定的即时触发器仍即时写回，C 的描述符须设置 `UI_BIND_TRIGGER_SPECIFIED`。提交失败时组会尝试撤销已执行的同步属性写入，业务 setter 的外部副作用由应用处理。C 和 C++ 端到端示例见 `tests/binding_group.c`、`tests/binding_group.cpp`、`tests/priority_binding_c.c` 和 `tests/priority_binding_cpp.cpp`。

`app.LoadFleck(xml, viewModel)` 和 `app.LoadFleckResource(bytes, viewModel)` 返回可释放的属性适配器。根模型直接公开 `ObservableCollection<Row>`，在 Fleck 中声明 `ItemsSource="{Binding Rows}"` 和 `ItemModel="vm:Row"`。行通过 `INotifyPropertyChanged` 通知字段变化，集合通过 `INotifyCollectionChanged` 通知结构变化。集合变更在 UI 线程执行。需要代码绑定时，用 `Binding.From(row, r => r.Name)` 创建受编译器检查的路径。

同一 App 中数据集合和选择集合按对象引用共享行适配器。移动保留行标识，最后一个集合释放该行后 SDK 自动退订。业务实体和应用创建的命令仍由应用管理。请在释放 App 前释放页面适配器。反射绑定在裁剪发布时需要保留根模型、行和嵌套类型的公开属性。
