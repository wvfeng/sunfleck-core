# 安装式 SDK 与独立消费

SDK 1.3.5 新增[自定义属性、路由事件与动态子节点](dynamic-controls.md)，包含从 WPF 迁移的 C# 示例和 C、C++ 接口对照。

**1.3.5 升级提示**　请先核对[迁移清单](sdk-migration.md#从-134-升级到-135)。表单可从 [NumericBox](#numericbox)、[日期选择](date-picker.md)、[可编辑选择](editable-choice.md) 和 [C++ 文本转换](text-converters.md) 开始。桌面交互见[键盘与焦点](#键盘焦点与文本选区)、[窗口状态](window-interop.md) 和[关闭确认](#窗口关闭确认)。

模型、队列配置与各入口的边界见[容量与资源限制](limits.md)。

框架和 SDK 的发布版本取自根 CMake 的 `PROJECT_VERSION`。VS Code 和 Visual Studio 扩展由开发工具仓库单独发布。安装包括 C/C++ 头文件、原生库、可选 `fleckc`、CMake 导出以及启用 C# 时的 .NET 10 程序集和原生共享库。

SDK 1.3.5 沿用 API v5 和 Fleck 资源 v16。新增接口需要配套的原生库、托管程序集和页面编译器。阅读 [SDK 迁移](sdk-migration.md) 了解兼容性和重建步骤。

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
find_package(Sunfleck 1.3.5 CONFIG REQUIRED)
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

## Decimal

用 `TextBox.Text` 双向绑定十进制数，支持失焦、显式更新和分组提交。需要设置上下限、步长或显示小数位数时使用 [NumericBox](#numericbox)。原生值、解析和算术不需要创建窗口或应用。C/C++ 示例随 SDK 安装在 `share/sunfleck/examples`，链接方式与上节相同。使用新增符号时请配套更新头文件、库与托管程序集。

### C 和 C++ 数值规则

`ui_decimal` 占 16 字节，存储有限的 IEEE 754 decimal128 BID，最多 34 位有效数字。最小正数为 `1e-6176`，最大数为 `9.999999999999999999999999999999999e6144`。按字节交换时先写 `high` 再写 `low`，两字均按大端写入。全零初始化有效，带符号零按零处理。数值相等请用 `ui_decimal_compare`，同一数值可能有不同的 BID 表示。

| 操作 | 行为 |
|---|---|
| `ui_decimal_parse`、`ui_decimal_format` | 精确读写，接受可选正负号、小数点和十进制指数。禁止分组符、空白、NaN 和无穷。输出去除无意义的尾零，科学计数法指数小于 −6 或大于等于 34 时使用 `e` |
| `ui_decimal_from_int/uint`、`ui_decimal_to_int/uint` | 在有符号或无符号 64 位整数和十进制数之间精确转换。转整数时有非零小数部分会报精度损失 |
| `ui_decimal_add/sub/mul/div` | 舍入到最近的可表示值，中点取偶。使用后缀 `_exact` 可在需要舍入时返回 `UI_ERROR_DECIMAL_INEXACT` |
| `ui_decimal_round` | 按小数位数显式舍入，负数位表示十位、百位等。支持中点取偶、中点远离零、截断、向下和向上取整 |

失败时数值目标保持原值。语法错误和非法 BID 返回 `UI_ERROR_INVALID_ARGUMENT`，溢出、下溢和除零分别返回 `UI_ERROR_DECIMAL_OVERFLOW`、`UI_ERROR_DECIMAL_UNDERFLOW`、`UI_ERROR_DIVIDE_BY_ZERO`。算术中非零结果舍入成零会报告下溢。格式化时可用 `NULL, 0, &required` 测量含结束符的字节数，缓冲区不足时返回 `UI_ERROR_BUFFER_TOO_SMALL` 并更新 `required`，不写入部分文本。

### 模型和编辑器

新建 C 属性时用 `ui_model_add_decimal_value`。模型读写、分组提交的候选值及组件属性使用 `UI_VALUE_DECIMAL`。自定义回调用 `ui_value_from_decimal` 封装数值，检查 `kind` 后用 `ui_value_as_decimal` 取出数值。`ui_binding_value` 按值保存两个 64 位字，沿用原有结构大小。

已有程序调用的 `ui_model_add_decimal_property` 保留 `UI_VALUE_STRING` 契约，文本使用点号且不分组。要让集合视图或表格按十进制数值排序，请改用强类型注册，并同步更新读取字符串的回调。

C 调用方持有 `ui_decimal` 存储及可选的存在标志，两者在模型存续期间必须有效。下面的 `reading` 由调用方提供，`editor` 是已有的 TextBox。传入空的标志指针表示必填，传入可写的 `int*` 时用 0 表示空值、1 表示有值。外部直接修改存储后调用 `ui_model_notify_property_changed`。

```c
#include <sunfleck/ui.h>

ui_result bind_reading(ui_model* model, ui_node* editor, ui_decimal* reading)
{
    ui_result result = ui_model_add_decimal_value(model, "Reading", reading, NULL);
    if (result != UI_OK) return result;
    ui_binding_candidate binding = {0};
    binding.path = "Reading";
    binding.mode = UI_BIND_TWO_WAY;
    return ui_node_bind_model_options(editor, model, UI_PROPERTY_TEXT, &binding);
}
```

C++ 包含 `<sunfleck/decimal.hpp>` 即可计算，`_dec` 直接读取字面量字符，不接受 `double` 构造。失败时抛出 `sunfleck::Error`，通过 `result()` 读取 C 状态码。下例中的 `app` 和 `editor` 已创建，绑定期间请保留模型和它引用的字段。

```cpp
#include <sunfleck/property_model.hpp>
using namespace sunfleck::literals;

std::optional<sunfleck::decimal> reading = 0.1_dec + 0.2_dec;
sunfleck::PropertyModel model(app);
model.property("Reading", [&] { return reading; },
               [&](std::optional<sunfleck::decimal> value) { reading = value; });
model.setDecimalSeparator("Reading", ',');
model.bind(editor, UI_PROPERTY_TEXT, "Reading", UI_BIND_TWO_WAY);
```

C++ 的 `sunfleck::decimal` 和 `std::optional<sunfleck::decimal>` 自动注册为 `UI_VALUE_DECIMAL`。普通文本框可用 C 的 `ui_model_set_decimal_separator` 或 C++ 的 `setDecimalSeparator` 为单个属性选择小数点 `.` 或 `,`。上例显示 `0,3`。清空可空字段写回空值。非法输入会保留草稿和原值，纠正后可重新提交。直接设置本地 Text 会覆盖绑定，模拟用户编辑请参照示例中的 `edit_text.h`。

C# 模型的 `decimal`、`decimal?`、`Sunfleck.Decimal128` 及其可空类型默认都映射为 `UI_VALUE_DECIMAL`。普通文本框编辑 `System.Decimal` 时遵循 `CultureInfo.CurrentCulture`，需要舍入才能存入 CLR 的输入会触发校验错误，例如 `1e-29`。要保留原生的 34 位有效数字，请将字段声明为 `Decimal128`，用 `Decimal128.Parse(text)` 读取规范文本，或用 `Decimal128.FromDecimal(value)` 从 CLR 数值转换。`ToDecimal()` 在超出范围或精度时抛出 `OverflowException`，`TryToDecimal(out var value)` 返回失败。`CompareTo` 按数值比较，`==` 按 BID 位比较。两种类型的内存布局不同。

### 组件属性、集合视图和排序

Fleck 组件属性元数据使用 `"type":"decimal"`。十进制字面量使用点号。`DataGrid` 按源属性的类型排序，十进制列中 `2` 排在 `10` 前面，`1.00` 和 `1` 维持原始先后次序。空值升序在前，降序在后。行属性变更后通知模型，下一轮 `Poll` 会更新行序。普通字符串列仍按文本排序，Slider 的数值精度仍受 `double` 限制。

若多个控件要共用同一排序结果，可在另一个空模型上创建只读视图。C 调用 `ui_collection_set_decimal_view(view, rows, "Reading", UI_COLLECTION_ASCENDING, "")`，C++ 调用 `view.setDecimalView(rows, "Reading")`，C# 调用 `view.SetDecimalView(rows, "Reading")`。每个参与排序的行模型都要提供指定的十进制字段。可选筛选串按标签做区分大小写的子串匹配。排序键变化时视图自动重排，并保留源行身份。自定义 C++ 值类型的文本显示、解析和选择匹配见 [C++ 文本转换](text-converters.md)。

## NumericBox

`NumericBox` 在单行 TextBox 上提供十进制编辑。Fleck 的 `Value` 对应底层的 `Text` 绑定，查询验证结果时使用 `UI_PROPERTY_TEXT` 或 `PropertyTarget.Text`。下面的 `Reading` 是可写的可空十进制属性。

```xml
<NumericBox Id="reading" Minimum="-10" Maximum="10" Step="0.1"
            Nullable="true" DecimalSeparator="," DisplayDigits="2"
            Value="{Binding Reading, Mode=TwoWay, UpdateSourceTrigger=Explicit}"/>
```

| 配置 | 行为 |
|---|---|
| `Minimum`、`Maximum` | 均可省略，包含端点。最小值不能大于最大值。越界输入提交失败，保留草稿 |
| `Step` | 默认 1，必须大于 0。↑ 和 ↓ 精确增减一步，空值从 0 起算。越界或运算需要舍入时保留原草稿 |
| `Nullable` | 默认 `false`。允许清空时设为 `true`，绑定源也要能接收空值 |
| `DisplayDigits` | 默认 −1，保留有效数字。0 到 34 表示固定小数位数，显示时中点取偶，已提交的值保持完整精度 |
| `DecimalSeparator` | Fleck 默认 `.`，也可用 `,`。只影响输入和显示。Fleck 中的步长、边界和初始值仍使用点号，不接受分组符 |

上例的源值若为 `0.125`，未聚焦时显示 `0,12`，聚焦后显示 `0,125`。`Explicit` 下输入或步进只修改草稿，失焦保留草稿。按 Enter 提交，按 Esc 恢复已提交值。其他更新时机遵循绑定的 `UpdateSourceTrigger`。取消只能放弃尚未写回的输入。

| 操作 | C | C++ | C# |
|---|---|---|---|
| 创建或包装 | 对单行 `UI_TEXT_BOX` 调用 `ui_numeric_box_configure` | 包含 `<sunfleck/numeric_box.hpp>`，使用 `sunfleck::NumericBox(app, options)` 或 `sunfleck::NumericBox(node)` | `new NumericBox(app, options)` 或 `new NumericBox(node)` |
| 编辑和步进 | `ui_numeric_box_edit`、`ui_numeric_box_step` | `edit`、`step` | `Edit`、`Step` |
| 提交和取消 | `ui_numeric_box_finish(editor, 1)` 提交，传 0 取消 | `tryCommit()`、`cancel()` | `TryCommit()`、`Cancel()` |
| 读取已提交值 | `ui_numeric_box_value` 输出数值及存在标志 | `value()` 返回 `std::optional<decimal>` | `ExactValue` 返回 `Decimal128?`，`Value` 精确转换为 `decimal?` |

C 的 `ui_numeric_options` 需设置 `struct_size`、`version = 1`、正步长、显示位数及小数点。C# 代码创建时用 `NumericBoxOptions.Culture` 选择小数点，默认取当前区域性，仅支持点号和逗号。步进方向只接受 `1` 和 `-1`。校验失败时 C 返回 `UI_ERROR_INVALID_ARGUMENT`，C++ 和 C# 的尝试提交方法返回 `false`。其他错误仍会抛出异常。组字期间请先让输入法完成编辑，再修改或提交草稿。

## DatePicker 与 Calendar

需要紧凑布局时使用带弹层的 `DatePicker`，需要始终显示月份时使用 `Calendar`。它们由代码创建，可把根节点加入现有 Fleck 容器。两者均用公历日期，不带时间和时区。

| 操作 | C | C++ | C# |
|---|---|---|---|
| 创建 | `ui_date_picker_create`、`ui_calendar_create` | `<sunfleck/date_picker.hpp>` 下的 `sunfleck::DatePicker`、`sunfleck::Calendar` | `new DatePicker(app, options)`、`new Sunfleck.Calendar(app, options)` |
| 日期 | `ui_date` 的年、月、日全部为 0 表示空 | `std::optional<std::chrono::year_month_day>` | `DateOnly?` |
| 手输与确认 | `ui_date_picker_edit`、`ui_date_picker_finish` | `edit`、`tryCommit`、`cancel` | `Edit`、`TryCommit`、`Cancel` |

编辑按 `yyyy-MM-dd` 解析。上下限包含端点。按 Enter 或点击日期确认，Esc 取消。按 PageUp 或 PageDown 切换月份，按住 Ctrl 切换年份。关键区别是高亮光标可先移动，确认才更新已选日期。详见[日期交互和示例](date-picker.md)。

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

需要输入筛选、候选高亮和确认后再改变选择时，使用 [EditableChoice 可编辑选择与自动补全](editable-choice.md)。它为同一数据源创建独立视图，重名候选可按行身份区分。限定选择和允许自由输入两种模式的确认规则见分册。

`RadioButton` 和 `Switch` 的 `IsChecked` 为 bool。同一父容器内点击另一个 RadioButton 时，原选项和新选项都会更新各自的双向绑定。普通 ToggleButton 可手动设置半选，默认仍按两态切换。CheckBox 的 `Icon` 可替换选中标记，`Padding` 可调留白，`ToolTip`、`AccessibleName` 可为无标签选项补充说明。溢出选项只在支持溢出菜单的命令宿主中生效。

`TreeItem.IsExpanded` 和选择容器的 `SelectedIndex` 都是本控件 `Value` 的别名，声明时不能同时写同一槽位的两个名字。索引从 0 开始，静态选项按子元素顺序编号。DockGroup 也支持 `SelectedIndex`。模型集合可在 Selector 上用 `SelectedItem` 按模型实例选择。静态文本选项可绑定索引。C# 的标量 ItemsSource 可直接把 SelectedItem 绑定到对应的可空类型。对象行要保存键值时，使用 SelectedValuePath 指定行字段并绑定 SelectedValue，不同时声明 SelectedItem。DataGrid 的单选和多选分别使用 `SelectedItem` 与 `SelectedItems`，可将对应的可空属性清空。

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

## 通用节点自绘与 DrawingContext

使用当前源码构建的 SDK。普通节点可注册一个同步绘制回调。节点先画默认内容和子节点，再运行回调，最后统一处理效果、透明度和变换。用空 Canvas 可以独立绘制图表，也可以在已有控件上叠加标记。自绘不增加布局尺寸、命中目标或无障碍节点。

以下两段代码假定 `app` 已加载含 `<Canvas Id="meter" Width="180" Height="36"/>` 的页面。示例在画布内绘制一条进度带，更新数据后请求重绘。

```cpp
auto meter = app.findFleckNode("meter");
auto progress = std::make_shared<double>(0.3);
meter.setRenderCallback([progress](sunfleck::DrawingContext& draw) {
    const auto size = draw.size();
    draw.fillRectangle({0, 0, size.width, size.height}, ui_color{0xffe0e8f0}, 5);
    draw.pushClip({0, 0, size.width * *progress, size.height});
    draw.fillRectangle({0, 0, size.width, size.height}, ui_color{0xff168374}, 5);
    draw.popClip();
});
*progress = 0.65;
meter.invalidateVisual();
```

```csharp
var meter = app.FindFleckNode("meter");
double progress = 0.3;
meter.SetRenderCallback(draw =>
{
    var size = draw.Size;
    draw.FillRectangle(new(0, 0, size.Width, size.Height), new(0xffe0e8f0), 5);
    draw.PushClip(new(0, 0, size.Width * progress, size.Height));
    draw.FillRectangle(new(0, 0, size.Width, size.Height), new(0xff168374), 5);
    draw.PopClip();
});
progress = 0.65;
meter.InvalidateVisual();
```

| C++ | C# | 参数和行为 |
| --- | --- | --- |
| `size()`、`dpi()` | `Size`、`Dpi` | 原点为节点左上角，位置、宽高、圆角和线宽使用 DIP，96 DPI 下 1 DIP 对应 1 像素。无需手动缩放。 |
| `fillRectangle`、`drawRectangle` | `FillRectangle`、`DrawRectangle` | 矩形按 x、y、宽、高指定。颜色使用 0xAARRGGBB。填充可指定圆角，描边可依次指定线宽、圆角。 |
| `drawLine`、`fillEllipse`、`drawEllipse` | `DrawLine`、`FillEllipse`、`DrawEllipse` | 线段传入起点、终点，椭圆传入外接矩形。描边默认 1 DIP。 |
| `drawText` | `DrawText` | 单行居中，沿用节点字体，显式指定颜色。文本上限为 16384 个 UTF-8 字节。 |
| `drawImage` | `DrawImage` | 传入目标矩形、连续 RGBA8、源像素宽高。按最近邻缩放，调用时同步读取。数据长度严格为宽 × 高 × 4。 |
| `pushClip`、`popClip` | `PushClip`、`PopClip` | 与节点边界、祖先裁剪以及当前裁剪取交集。最多嵌套 64 层，退出时必须配对。 |
| `clearRenderCallback` | `ClearRenderCallback` | 移除回调并请求重绘，恢复节点原有外观。 |

在 UI 线程准备好状态，再请求重绘。失效请求沿用应用现有的脏标记，可能合并，也可能重绘其他节点。回调中只使用传入的绘制上下文和预备的数据，不操作控件树，不递归调用 Poll、请求重绘或释放应用。不要保存绘制上下文。C++ 禁止复制和移动，C# 回调结束后再访问会抛出 `ObjectDisposedException`。

节点持有已注册的回调。临时摘下并重新挂接同一节点、热刷新复用同一节点时保留回调。替换、清除、节点销毁或应用释放时解除持有。C++ 应确保捕获对象的生存期覆盖回调。C# 应显式释放 App。

C 接口使用 `ui_node_set_render_callback`，传入大小为 `sizeof(ui_render_callback)`、版本为 1 的结构，传入空指针清除。注册成功才转移回调状态的所有权。使用 `ui_node_invalidate_visual` 请求重绘。回调失败或裁剪未配对会丢弃这次回调产生的命令，保留原有绘制。C++ 异常在 C 边界内转为错误码，C# 异常在退出原生调用后由 `Poll` 重新抛出。

弹层外壳、页签项、行内文本、Dock 分割与分组、DataGrid 生成行由专用流程绘制，直接注册返回 `UI_ERROR_UNSUPPORTED`。可在内容或模板中使用普通节点。既有 Dock 皮肤的 `ui_draw_context` 仍采用窗口像素坐标，与自绘的 `ui_drawing_context` 分开使用。

## 原生控件宿主 NativeControlHost

Windows 桌面下可将已有的子窗口挂接到布局节点。参见[能力查询、所有权、焦点及裁剪边界](window-interop.md#原生子控件-nativecontrolhost)。C++ 与 C# 的安装版示例可用 `--native-control-desktop` 运行真实子控件回归。

## 装饰层 AdornerLayer

当选框、操作手柄或校验提示需要盖住普通兄弟节点时，可以给目标添加装饰。装饰使用同一个 `DrawingContext`，跟随节点移动、滚动、DPI 和变换，不占布局空间，也不改变逻辑树、视觉树、焦点顺序或无障碍节点。普通内容绘制完毕后合成装饰，再绘制弹层。弹层内普通节点的装饰随所在弹层合成。同一目标可添加多项装饰，后添加的在上方，输入优先检查上方装饰。不同目标按节点完成绘制的顺序叠放。

以下示例给页面中名为 `meter` 的普通节点增加一个外扩 2 DIP 的选择框。保存返回的注册对象，直到不再需要选择框时移除。

```cpp
auto target = app.findFleckNode("meter");
auto outline = sunfleck::AdornerLayer::add(target, [](sunfleck::DrawingContext& draw) {
    const auto size = draw.size();
    draw.drawRectangle({-2, -2, size.width + 4, size.height + 4}, ui_color{0xff1769ca}, 2);
}, {}, 2);
```

```csharp
var target = app.FindFleckNode("meter");
using var outline = AdornerLayer.Add(target, draw =>
{
    var size = draw.Size;
    draw.DrawRectangle(new(-2, -2, size.Width + 4, size.Height + 4), new(0xff1769ca), 2);
}, outset: 2);
```

### 输入与裁剪

- 默认只绘制，输入穿透。可在绘制回调后传入可选的指针处理器。指针位置同样是目标的局部 DIP。外扩区域可能出现负坐标。
- `outset` 默认 0，取值范围 0 至 4096 DIP，向四周等量扩大可绘制和可命中的区域。目标尺寸保持不变，祖先裁剪和滚动视口仍然生效。绘制中的 `PushClip` 只影响绘图。命中范围内究竟哪些点可以操作，由指针回调决定。
- 处理器返回 `false` 可放行到下层。对 `Down` 返回 `true` 会捕获该手势，离开边界后仍可收到移动和抬起。抬起或取消后释放捕获。收到 `Cancel` 或 `CaptureLost` 时结束本地拖动状态。显式移除会停止回调并解除捕获。
- 回调中需要的模型数据应提前准备好。只在指针或业务事件里更新状态并请求重绘。沿用自绘的 UI 线程、裁剪栈及错误处理约定，绘制失败的装饰不会覆盖下层，也不参与该帧命中。

例如下面的 C# 手柄只处理左上角的按下，拖动时手柄跟随指针。实际编辑器可在移动时更新模型，在取消时恢复原值。

```csharp
var position = new Point(0, 0);
var dragging = false;
using var grip = AdornerLayer.Add(target, draw =>
{
    draw.FillEllipse(new(position.X - 4, position.Y - 4, 8, 8), new(0xff1769ca));
}, (action, local) =>
{
    if (action == PointerAction.Down)
    {
        dragging = Math.Abs(local.X - position.X) <= 4 && Math.Abs(local.Y - position.Y) <= 4;
        return dragging;
    }
    if (action == PointerAction.Move && dragging)
    {
        position = local;
        target.InvalidateVisual();
        return true;
    }
    if (action is PointerAction.Up or PointerAction.Cancel or PointerAction.CaptureLost)
    {
        dragging = false;
    }
    return false;
}, outset: 4);
```

### 生命周期

| 操作 | C++ | C# |
| --- | --- | --- |
| 注册 | `AdornerLayer::add` | `AdornerLayer.Add` |
| 查询连接状态 | `isAttached()` | `IsAttached` |
| 请求更新 | `invalidate()` | `Invalidate()` |
| 主动移除 | `reset()` 或析构 | `Dispose()` 或退出 using 作用域 |

C++ 注册对象只能移动。C# 建议使用 `using` 或将其保存在与界面同寿命的字段中，结束使用后主动释放。同一次换父、热刷新复用同一节点会保留装饰。显式摘下目标或其祖先、节点退役或应用销毁会解除注册并释放回调。重新挂接已摘下的节点需重新注册。失效后可安全清理注册对象，再次请求更新会报告 `InvalidState`。

C 接口 `ui_adorner_layer_add` 复用版本 1 的 `ui_render_callback`。绘制与指针回调共享同一份 context，注册成功后框架负责调用一次 release。用 `ui_adorner_is_attached`、`ui_adorner_invalidate` 管理注册。无论目标是否已经退役，调用方都要在 UI 线程上对每个成功返回的句柄调用一次 `ui_adorner_destroy`。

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

## DataGrid 单元格与矩形选区

默认 `SelectionUnit="Row"` 沿用 `SelectionMode`、`SelectedItem` 和 `SelectedItems`。设置 `SelectionUnit="Cell"` 后，鼠标拖动或按住 Shift 使用方向键、Home、End、PageUp、PageDown 可从锚点扩选。单独使用导航键会移动活动单元格并收起选区。键盘移动会滚动到目标，拖动越过视口边缘时每次移动向外扩展一步。可编辑列可用 F2 或 Enter 进入编辑。

选区独立于行绑定。以首尾两次调用选择矩形时传入稳定的行标识和从零开始的逻辑列号。下例的 `grid` 是 C# 的 `Node`，`rows` 是已绑定的集合模型。

```csharp
grid.SetGridSelectionUnit(GridSelectionUnit.Cell);
grid.SelectCell(rows.GetItem(2).Identity, 1);
grid.SelectCell(rows.GetItem(8).Identity, 4, extend: true);
var range = grid.CellSelection;
var identities = grid.SelectedCellRows();
```

C++ 使用 `Node::setGridSelectionUnit(UI_GRID_SELECTION_CELL)`、`selectCell`、`cellSelection`、`selectedCellRows`。C 使用 `ui_data_grid_set_selection_unit` 和 `ui_data_grid_select_cell`。通过 `IsCellSelected` 判断成员，`ClearCellSelection` 清空。变化通过 `GridChange.CellSelectionChanged` 通知，在回调返回后读取新选区。

扩选以当前显示顺序确定行集合，列范围含两个端点。排序后这些行可能不再相邻，读取选中行请用 `SelectedCellRows()` 返回的标识集合。筛选或折叠只隐藏行，底层数据删除时才移除对应标识。锚点暂不可见时，新一次扩选会从目标重新开始。隐藏列不能作为新端点，导航会跳过它们。替换列定义、切换到另一底层数据源或恢复行模式会清空选区。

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

### 冻结列

在绑定集合的 `DataGrid` 上设置 `FrozenColumnCount="2"` 可固定左侧前两列。默认值为 0。也可在运行时使用 C++ 的 `grid.setFrozenColumnCount(2)` 和 `grid.frozenColumnCount()`、C# 的 `grid.FrozenColumnCount`，或 C 的 `ui_data_grid_set_frozen_column_count` 和 `ui_data_grid_get_frozen_column_count`。

- 冻结数量按逻辑列顺序计算，宽度为 0 的列占一个列号，不占空间。替换列集合时保留请求值。超出当前列数时冻结全部现有列。
- 层级行的展开按钮仍在冻结区左侧。表头、单元格和编辑器共用列宽与分界位置。横向滚动和调整列宽时，仍在冻结区且行未被回收的活动编辑器保留焦点和草稿。
- 水平滚动指标仅计算可滚动区。定位冻结列保持当前水平偏移。冻结区占满视口时暂停横向滚动，可减小列宽或冻结数量来显示后续列。

### 虚拟行列定位

定位屏幕外的单元格时，保存集合项的身份和从零开始的绝对列号。例如 `grid.RevealItem(identity, 20, RevealMode.Edit)` 会在布局时按最新顺序查找行，生成第 21 列并尝试聚焦编辑器。后续轮询可读取 `RevealStatus`。筛掉或移除的行返回 `Unavailable`，不会把焦点移交给占用旧索引的行。

`ScrollMetrics` 以逻辑像素提供偏移、视口、内容范围和最大偏移。通过 `OnScrollChanged` 可区分用户滚动、程序定位和内容缩短导致的偏移修正。C、C++、C# 对应接口和借用节点的生命周期见 [虚拟行列定位与滚动通知](virtual-navigation.md)。

## 键盘、焦点与文本选区

普通按键和文字输入分开传递。按键从当前模态范围的根节点沿逻辑树预览到焦点节点，再执行目标上的直接处理函数和控件自身的处理。剩余按键从目标向上冒泡。回调返回非零或 `true` 即停止后续路由及默认行为。以 `null` 或空指针替换处理函数即可注销。已有快捷键和功能键可以继续使用。

| 功能 | C | C++ | C# |
|---|---|---|---|
| 节点按键 | `ui_node_set_key_handler` | `Node::setKeyHandler` | `Node.SetKeyHandler` |
| 宿主派发 | `ui_host_key_down`，读取 `handled` | `App::hostKeyDown` | `HostedSurface.KeyDown` |
| 焦点进出和查询 | `ui_node_set_focus_handler`、`ui_node_has_focus` | `setFocusHandler`、`hasFocus` | `SetFocusHandler`、`HasFocus` |
| 读取、设置和全选 | `ui_node_get_text_selection`、`ui_node_set_text_selection`、`ui_node_select_all` | `textSelection`、`setTextSelection`、`selectAll` | `TextSelection`、`SelectAll()` |
| 读写光标 | 读取活动端，设置起止位置相同的选区 | `caretIndex`、`setCaretIndex` | `CaretIndex` |

按键包含大写 ASCII 字母、数字、标点、功能键和 `ui_input_key` 命名键。修饰键和是否重复按下单独传递。宿主应让输入法优先处理组字，已处理的按键无需再次派发或生成字符。未处理的按键由宿主按键盘布局处理，实际文字通过编辑会话提交。焦点通知的另一端在窗口获得或丢失焦点时可能为空。返回 `true` 可停止通知传播，焦点变更仍然生效。

`TextBox` 和 `PasswordBox` 使用从零开始的 UTF-16 半开区间 `[start, end)`。反向选择的光标在起点。越界或拆分编辑器识别的字素会返回 `UI_ERROR_INVALID_ARGUMENT` 并保留原选区。组字期间只能读取已提交文本的选区，修改会返回 `UI_ERROR_INVALID_STATE`。改变活动选区后，宿主应先重新读取会话版本再写入文本。

下例让搜索框优先处理 Esc。选区非空时收起选区，下一次 Esc 可交给所在弹层处理。

```csharp
var search = app.FindFleckNode("search");
search.SetKeyHandler(EventPhase.Direct, (_, source, key) =>
{
    if (!key.Is(InputKey.Escape) || key.IsRepeat)
    {
        return false;
    }
    var selection = source.TextSelection;
    if (selection.Start == selection.End)
    {
        return false;
    }
    source.CaretIndex = selection.CaretIndex;
    return true;
});
```

### DataGrid 提交和取消

`CellEditingTemplate` 可以组合多个可写控件。每个输入只声明一个明确的 `Mode=TwoWay` 行字段，其他辅助绑定默认只读。支持 `TextBox.Text`、`CheckBox`、`ToggleButton`、`Slider` 和 `SpinBox` 的 `Value`，以及 `ComboBox.SelectedIndex` 或 `Value`。使用 `ItemsSource` 时还可绑定 `SelectedItem` 或配合 `SelectedValuePath` 绑定 `SelectedValue`。

```xml
<DataGridTemplateColumn.CellEditingTemplate>
  <DataTemplate>
    <StackPanel Orientation="Horizontal">
      <ComboBox Width="100" SelectedIndex="{Binding Unit, Mode=TwoWay}">
        <ListItem Text="件"/><ListItem Text="箱"/>
      </ComboBox>
      <TextBox Width="100" Text="{Binding Quantity, Mode=TwoWay}"/>
    </StackPanel>
  </DataTemplate>
</DataGridTemplateColumn.CellEditingTemplate>
```

在已生成的行上调用 C++ `row.beginCellEdit(column)` 或 C# `row.BeginCellEdit(column)` 返回首个输入。使用 `ui_data_grid_get_edit_input`、`row.cellEditInput(index)` 或 `row.GetCellEditInput(index)` 取得其他输入，索引按模板顺序从零开始。编辑结束或虚拟行回收后，重新按集合项身份获取行和控件。

Tab 和 Shift+Tab 在字段间移动，方向键改变下拉选项。同一行的输入之间或移入下拉弹层时保留草稿。焦点移到行容器或离开这一行时尝试按行提交。任一待提交输入或活动模板字段设为 `UpdateSourceTrigger=Explicit` 时，整行等待显式提交。从任一输入提交时，框架先校验全部草稿，转换失败时保留输入并聚焦错误字段。多个字段的写入通过绑定组的批量更新与回滚流程完成。业务 setter 应允许恢复原值，框架无法撤回已经执行的外部操作。

Enter 提交当前单元格，Esc 取消当前单元格尚未写回的草稿。代码可以使用 `ui_data_grid_finish_edit`、`finishCellEdit` 或 `FinishCellEdit`，传入 1 或 `true` 提交，传入 0 或 `false` 取消。

### 行级提交

行容器提供 `ui_data_grid_finish_row_edit(row, 1)`、C++ `row.finishRowEdit(true)` 和 C# `row.FinishRowEdit(true)`。传入 0 或 `false` 丢弃本行尚未写回的输入并从模型恢复。直接激活按钮、快捷键命令和指针命令在解析并执行命令前自动处理当前窗口及模态范围内的待提交行，无需额外轮询。

假设行模型为两个整数 `(7, 8)`，编辑为 `(11, 12x)` 后保存，两个字段都不会写入，命令也不会执行。第二格保留校验信息和焦点。更正为 `(11, 12)` 后再保存，命令只执行一次，并读到两个新值。

- 希望整行随保存按钮提交时，各列使用 `UpdateSourceTrigger=Explicit`。主动提交单元格的值已写回模型，之后取消行编辑不会撤销该次写入。
- 事务边界为同一已实现行的待提交字段。多行依次提交，后续行失败时不撤销之前行的提交。长时间跨视口保存编辑草稿请使用业务模型。事务期间不要重新绑定或递归写回正在提交的字段。
- 校验通过后批量写回。若 setter 拒绝，按逆序尝试恢复原值，业务模型须允许写回原值。外部副作用及业务持久化由应用管理。使用配套的 `fleckc` 重新编译页面资源。

## 指针捕获与拖入反馈

在画布、分隔条等控件中，按下时可显式捕获主指针。后续移动和抬起仍由捕获节点接收。抬起后框架自动释放，也可以主动提前释放。用 `CaptureLost` 收尾拖动状态。失焦或取消时先收到 `Cancel`，再收到 `CaptureLost`。详见[指针捕获](pointer-capture.md)。

从外部拖入数据时，目标可按客户区设备像素和数据类型选择允许的效果。进入和移动阶段不读取文件内容。离开或投放时清理高亮。既有投放回调仍可拒绝最终数据，原有 `AllowDrop` 文本框保留复制行为。详见[拖入过程和投放反馈](drag-feedback.md)。

| 用途 | C | C++ | C# |
|---|---|---|---|
| 捕获与释放 | `ui_node_capture_pointer`、`ui_node_release_pointer` | `capturePointer()`、`releasePointer()` | `CapturePointer()`、`ReleasePointer()` |
| 丢失通知 | `UI_POINTER_CAPTURE_LOST` | 同 C，使用 `setPointerHandler` | `PointerAction.CaptureLost` |
| 注册反馈 | `ui_node_set_drag_feedback_handler` | `Node::setDragFeedbackHandler` | `Node.SetDragFeedbackHandler` |
| 宿主注入 | `ui_host_drag` | `App::hostDrag` | `HostedSurface.Drag` |

## 窗口关闭确认

Windows 桌面应用若要在首次显示前指定位置、借用 HWND 作为对话框所有者或订阅客户区和 DPI 变化，请参阅 [原生窗口互操作与状态通知](window-interop.md)。关闭确认由下面的独立处理函数决定。

每个顶层窗口可以注册一个关闭处理函数。系统关闭、Sunfleck 自绘标题栏的关闭按钮和程序请求共用这条路径。处理函数在 UI 线程同步执行，此时当前窗口就是请求关闭的窗口。未注册处理函数时默认允许关闭。Dock 浮窗继续执行自己的停靠项关闭规则，强制销毁应用不经过确认。

| 语言 | 获取窗口和注册处理函数 | 发起请求与完成确认 |
|---|---|---|
| C | `ui_app_get_current_window(app, &window)`，`ui_window_set_closing_handler(window, handler, context)`。回调 `handler(window, reason, request, context)` 返回 `ui_close_decision`，调用方保管 `context` | `ui_window_request_close(window)` 或 `ui_app_request_close(app)`，延迟后调用 `ui_window_complete_close(window, request, decision)` |
| C++ | `auto window = app.currentWindow();`，`window.setClosingHandler(handler, context)` 使用同一个 C 回调签名 | `window.requestClose()` 或 `app.requestClose()`，延迟后调用 `window.completeClose(request, decision)` |
| C# | `var window = app.CurrentWindow;`，`window.SetClosingHandler((reason, request) => ...)`。参数为 `WindowCloseReason` 和 `ulong`，返回 `WindowCloseDecision` | `window.RequestClose()` 或 `app.RequestClose()`，延迟后调用 `window.CompleteClose(request, decision)` |

原因分别为 `UI_CLOSE_SYSTEM`、`UI_CLOSE_CAPTION` 和 `UI_CLOSE_PROGRAMMATIC`。C# 对应 `System`、`Caption` 和 `Programmatic`。请求返回 `UI_OK` 表示已处理，包括取消和延迟。处理函数的返回值决定后续行为。

- `UI_CLOSE_CANCEL` / `Cancel` 保留窗口、焦点和编辑草稿。下一次请求会重新确认。
- `UI_CLOSE_ALLOW` / `Allow` 同意关闭，由事件循环完成销毁。最后一个顶层窗口关闭后，轮询返回 `UI_EXITED`。
- `UI_CLOSE_DEFER` / `Defer` 保持窗口可用。回调执行期间及延迟确认期间，同一窗口的重复请求合并。待处理函数返回后，在 UI 线程使用原窗口和原请求编号，完成一次允许或取消。后台任务可通过 `ui_app_post`、`app.post` 或 `app.Post` 切回 UI 线程。

以下 C# 示例假定应用提供 `ShowConfirmation(Action<bool> completed)`，在用户作出选择时调用一次 `completed`。保存发起请求的窗口可避免处理答复时误关其他窗口。

```csharp
var window = app.CurrentWindow;
window.SetClosingHandler((reason, request) =>
{
    ShowConfirmation(allow =>
    {
        app.Post(() => window.CompleteClose(request,
            allow ? WindowCloseDecision.Allow : WindowCloseDecision.Cancel));
    });
    return WindowCloseDecision.Defer;
});
```

处理函数内不可重入轮询、切换窗口或销毁应用。替换或清除处理函数会取消尚未完成的确认，应用应同步撤销旧对话框。过期编号、重复完成、错用窗口或在回调返回前完成都会得到 `UI_ERROR_INVALID_STATE`。C# 处理函数抛出异常时会取消关闭，异常在返回托管调用方时报告。

本轮验证范围为 Windows x64。无窗口用例 `window_closing` 覆盖多窗口、重入、异步完成和编辑状态，`window_closing_desktop` 用于验证 Win32 系统关闭和自绘标题栏。X11 和 macOS 的系统关闭转发尚未进行实机验收。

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
