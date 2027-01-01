# SDK 迁移

当前契约为 **SDK 1.3.5 / API v5 / Fleck 资源 v16**。版本常量见 [公共头文件](../include/sunfleck/ui.h)。

沿用 1.2.3 的 Windows TextBox 分块排版。超长单行和无硬换行的多行文本仍使用原文 UTF-16 位置。应用无须手动插入换行或修改声明。

## 从 1.3.4 升级到 1.3.5

1.3.5 新增 84 个公开 C 入口。旧库可能通过版本握手，但在调用新接口时缺少符号。请将 SDK 安装到独立目录，再按[重建顺序](#重建顺序)更新应用、生成文件和部署目录。Web 项目需要同版本的 Wasm SDK 和桌面 `fleckc`。编辑器请使用配套的 1.3.5 语言服务，旧版缺少新控件与绑定模式的补全。

| 受影响的项目 | 升级时的检查 |
| --- | --- |
| [项容器和模板](item-types.md) | 旧 ListItem 和 TreeItem 声明仍可用。ItemsSource 分别生成 ComboBoxItem、ListViewItem 和 TreeViewItem。检查类型判断和 ControlTemplate 的 TargetType。 |
| [日期和数字](regional-settings.md) | 默认星期标题改用中文。需要特定地区格式时设置应用或控件地区，切换前先提交或取消编辑。核对首日、日期格式与小数分隔符。 |
| [编辑与绑定](reverse-binding.md) | OneWayToSource 在初始化时不会写回。检查显式提交、双向 MultiBinding 的校验与失败回滚。MaxLength 按 UTF-16 代码单元计数，不会截短程序赋的值。 |
| [自定义属性、路由事件与动态子节点](dynamic-controls.md) | 每个 App 分别注册。检查动态移除节点后的订阅释放、继承值和数据上下文。 |

## 从 1.3.3 升级到 1.3.4

1.3.4 保留 API v5 和 Fleck 资源 v16。版本握手无法检测 1.3.3 原生库缺少的新入口。请将 SDK 1.3.4 安装到独立目录，使用同一套头文件、库、托管程序集和 `fleckc` 重建应用与页面。

| 检查项 | 应用需要核对的行为 |
|---|---|
| Slider | 范围、值和步长均使用双精度。C 读取 `ui_binding_value.number`，C# 使用强类型 `Slider.Value` 或 `GetProperty(PropertyTarget.Value)`。通用 `Node.Value` 仍是无符号整数。省略步长时允许连续拖动。 |
| 集合与选择 | C++ 集合视图已提供 `CurrentItem`，移除重复注册，改用 `moveCurrentToPosition`。只在需要联动的单选控件上启用 `IsSynchronizedWithCurrentItem`。选择对象和选择行键分别使用 `SelectedItem` 和 `SelectedValue`。 |
| C# 命令与转换器 | 绑定的 `CommandParameter`、`MultiBinding` 和转换器可能收到原始 CLR 值，包括枚举、decimal 和 null。检查原先按字符串强制转换的逻辑。Fleck 固定命令参数仍按字符串传递。 |
| 十进制 | 原有 `ui_model_add_decimal_property` 保留字符串契约。新模型使用 `ui_model_add_decimal_value`、`sunfleck::decimal` 或 `Decimal128`。[十进制转换](sdk.md#decimal)超出 System.Decimal 精度时应处理转换失败。 |
| 提交时机 | 表单分组会延迟默认双向绑定的写回。组内需要即时写回时显式指定 PropertyChanged。表格命令会先尝试提交当前编辑，失败时保留草稿并阻止命令。 |
| 窗口与输入 | [窗口状态与 HWND](window-interop.md) 仅用于 Windows 桌面。关闭确认可允许、取消或延迟。区分 [指针捕获](pointer-capture.md) 和 [拖入反馈](drag-feedback.md)，只在最终投放时消费数据。 |

升级后先验证金额精度、空选项、保存失败与取消，再检查虚拟行重新排序时的定位及焦点。新控件见 [NumericBox](sdk.md#numericbox)、[日期输入](date-picker.md) 和 [可编辑选择器](editable-choice.md)。

## 从 1.3.2 升级到 1.3.3

Windows 11 上，Dock 主窗和浮窗的外框默认跟随系统。需要固定颜色时可设置主题资源 `dock.window_title.border`。高对比度模式下原生外框使用系统默认色。已有页面和 Fleck v16 资源可直接沿用。静态链接应用重新链接新版库，动态链接应用部署新版运行库即可。

## 从 1.3.1 升级到 1.3.2

`Expander` 折叠时，标题左侧的箭头向右指向标题文字。展开后，箭头按 `ExpandDirection` 指向内容。已有页面无需修改属性或重新生成 Fleck 资源。静态链接的应用需要重新链接新版库，使用动态库的应用需要部署新版运行库。若有截图测试，请更新对应的箭头方向。

## 从 1.3.0 升级到 1.3.1

1. 同步更新 `fleckc`、运行库、头文件、类型目录和托管程序集，重新生成绑定并编译应用。使用新属性时，CMake 项目可声明 `find_package(Sunfleck 1.3.1 CONFIG REQUIRED)`。旧的 v16 页面仍可加载，新增的属性需要新版运行库。
2. C++ 和 C# 中的 `Button` 改为继承 `ButtonBase`。原先接收 `LayoutElement` 的按钮辅助函数应根据用途接收 `ButtonBase` 或 `VisualElement`。C# 的 `CommandParameter` 可接收不同类型，返回值为 `object?`。只接受文本的代码可用 `as string` 读取。C++ 属性描述符改为使用 `ui_binding_value`。
3. 保留旧页面中的 `Value`，或者按控件改用 `IsChecked`、`SelectedIndex` 和 `IsExpanded`。每个状态只声明一个名称。三态复选框可用 `IsChecked="null"` 表示半选，单选按钮与开关只接受两态。
4. 复核显式高度、禁用外观和高 DPI 截图。使用范围控件时，请确认上下界和步长符合数据模型。详见[控件属性和迁移](sdk.md#控件属性和迁移)。

## 从 1.2.x 升级到 1.3.0

旧 v16 页面可在新版运行库加载。即使页面没有重编译，未指定的默认外观也会更新。使用 `ToggleButton.Padding`、`Icon.Source`、命令属性或 `CommandBar` 时，需同时升级编译器、运行库、头文件、类型目录和托管程序集。旧版的 API 握手无法识别所有新增属性，旧版编译器及运行库也不支持新页面。旧 `UI_ICON` 编号 28、位图设置函数和 Dock 的文字 `Icon` 语义保留。新增节点、属性及宿主按键均追加编号。

### 命令与排版

- 单次执行用 `Button`，保持状态用 `ToggleButton` 或 `Switch`，切换内容页面用 `TabView`。普通按钮使用中性底色和边框。键盘焦点有独立描边，选中标记在聚焦时仍可见。使用原生 `Appearance` 无需加载额外字典。现有 `SfAction`、`SfQuietAction` 可以继续使用。显式模板负责自己的外观，若要采用原生配色，请移除接管外观的模板。
- `TextAlignment` 只在 Button、ToggleButton 以及代替它们显示纯文本的模板呈现器上默认居中。显式值、绑定、样式及祖先显式对齐仍按原有优先级工作。恢复旧版左侧排版可写 `TextAlignment="Left"`。这与改变控件槽位的 `HorizontalAlignment` 相互独立。
- 在内置 Normal / Compact 密度下，原生命令的自然最小宽度为 64 / 56，基准高度为 36 / 28，左右默认各留 12 / 8，上下各留 4 / 2，单位为逻辑像素。字号变大时高度可增长。显式 `Padding` 按统一数值替代默认留白，零值也生效。清除属性恢复主题留白。读取未设置的标量 Padding 仍返回 0，主题留白仅参与原生布局。模板根负责模板内的 Padding。
- 原生图文按钮默认整体居中。图标在 Normal / Compact 密度下为 20 / 16，纯图标按钮为 36 × 36 / 28 × 28。图文同时出现时才留 6 / 4 的间隔。设置 `FlowDirection="RightToLeft"` 时图标排在文字右侧。多元素组合可继续嵌套横向 StackPanel，子元素显式对齐优先。
- 有限宽度的 Flex 仍按 Width 或 MinWidth 起算，剩余空间按 Weight 分配。两项同权且基础宽度相同时仍然等宽。内容宽度的命令组使用横向 StackPanel，需要填满槽位时显式写 `HorizontalAlignment="Stretch"`。还原旧的自然宽度下限可设置 `MinWidth="96"`。检查固定窄宽度、缩放、长译文和自定义模板，更新截图基线。

```xml
<StackPanel Orientation="Horizontal" Spacing="8">
  <Button Content="停止"/>
  <Button>
    <StackPanel Orientation="Horizontal">
      <Image Source="app.refresh" Stretch="Uniform"/>
      <Label Text="刷新"/>
    </StackPanel>
  </Button>
  <ToggleButton Text="固定" Value="true"/>
</StackPanel>
```

### 页签、单行文字与数据表

`TabView` 的 `IsEqualWidth` 默认为 `true`，已有页签继续等分。`CommandBar` 的同名属性仍默认为 `false`。`Flex` 的权重规则没有变化。下面的写法让页签按标题或模板内容确定宽度。

```xml
<TabView IsEqualWidth="false" Spacing="8">
  <TabItem Text="概览"><TextBlock Text="服务状态"/></TabItem>
  <TabItem Text="运行日志与诊断信息"><TextBlock Text="暂无记录"/></TabItem>
  <TabItem Text="设置" Width="80"/>
</TabView>
```

- 宽度充足时，页签不会平分尾部空白。窗口变窄时，先限制长标题的可用宽度，空间允许时保留指定宽度和最小宽度。若这些下限已超过整栏宽度，退回等分并按槽位裁切。保留完整文本、选择索引和点击身份。过窄时可能只能看到省略号，应用可设置窗口最小宽度。完整示例见安装包的 `share/sunfleck/examples/content-tabs.fleck`。
- 该属性复用 `UI_PROPERTY_IS_EQUAL_WIDTH`。C 使用 `ui_TabView_IsEqualWidthProperty.target`，C++ 使用 `sunfleck::elements::TabView::IsEqualWidthProperty.target`，C# 使用 `TabView.IsEqualWidth`。含此属性的 TabView 要配套升级编译器、运行库和类型目录。
- 常规单行标签与页签在溢出时按字符删节。可显式使用 `TextTrimming="None"` 保留裁切，或使用 `WordEllipsis` 按词删节。长段落请用 `TextBlock`。编辑器保留文本及光标边界。不同平台的字体、换行及分词边界可能不同。FreeType 的单行路径识别常见组合符、变体选择符和 emoji 序列，不能替代完整的 Unicode 分词器。
- DataGrid 的 Auto 列使用本次生成的视口行和少量预取行。滚动时宽度仍可变化，离开横向视口的列保留已有宽度。需要固定宽度时可指定像素值。层级占位随数据顺序和深度快照更新。
- 共享尺寸 Grid 的尺寸在成员、折叠状态和测量依赖不变时复用。检查器详细快照 `layoutWork` 的前五个计数仍为累计值。新字段 `constraintWidthPx`、`measuredWidthPx`、`measuredHeightPx`、`naturalWidthPx`、`naturalHeightPx`、`slotPx` 为当前有效的设备像素值，缺失、无穷或不适用时为 `null`。`slotPx` 依次记录左、上、右、下边缘。`dpi` 和 `widthDependent` 标示测量环境。查询本身不会执行测量。

### 内置图标和命令外观

```xml
<StackPanel Spacing="12">
  <Icon Source="Warning" AccessibleName="待处理警告"/>
  <CommandBar AccessibleName="文件命令" Text="更多命令" Spacing="8">
    <Button Icon="Save" Content="保存" Appearance="Primary" Overflow="Never"/>
    <Button Icon="Refresh" AccessibleName="刷新列表" ToolTip="刷新列表"/>
    <Separator/>
    <ToggleButton Icon="Pin" Text="固定"/>
    <Button Icon="Settings" Content="设置" HorizontalAlignment="Right"/>
    <Button Icon="Delete" Appearance="Danger" Content="删除" Overflow="Always"/>
  </CommandBar>
</StackPanel>
```

| Appearance | 常规状态及用途 |
|---|---|
| Default | 中性底色与可见轮廓，适合多数命令 |
| Primary | 强调色填充，标明主要操作 |
| Secondary | 强调色轮廓和文字，适合辅助操作 |
| Subtle | 弱化背景，悬停或按下时显示反馈 |
| Transparent | 透明底色和强调文字 |
| Danger | 用危险色突出破坏性操作，是否需要确认由业务决定 |

`Appearance` 不改变单次执行和切换语义。停止任务不会自动使用危险色。紧凑尺寸沿用主题密度。自定义前景色时应重新检查深浅色及禁用态对比度。

- `Icon.Source`、`Button.Icon` 和 `ToggleButton.Icon` 共用名称表，区分大小写。可以绑定字符串，例如 `Source="{Binding StatusIcon}"`。空字符串移除图标。未知内置名在编译时报告错误，运行时写入失败保留原值。自定义图片使用 `ui_app_register_image_rgba` 注册完整的 `app:Brand` 键并以同名引用，保留其原色。
- 使用 `Button.Icon` 时，正文可用字符串 `Content` 或 `Text`。需要视觉子树或 ContentTemplate 时，移除便捷属性并在子树内放置 `Icon`。现有 `ui_node_set_image_rgba` 仍可给 `UI_ICON` 设置位图，设置位图会覆盖当前具名图标。
- 为纯图标按钮填写本地化的 `AccessibleName`。命令名称依次采用显式名称、正文、可见内容中的标签、悬停提示和图标名。装饰性 `Icon` 不参与键盘焦点。独立图标需要读屏时请设置名称。`ToolTip` 是单行悬停提示，现有锚定的 Tooltip 优先。
- `CommandBar` 接受 Button、ToggleButton 和 Separator。默认按内容排布，`IsEqualWidth="true"` 使用最宽主栏候选命令的槽宽。第一个 `HorizontalAlignment="Right"` 命令及其后续命令组成右侧分区。旧 ToolBar、Flex 的分配策略保持不变。
- 默认 `Overflow="Auto"` 从末尾逐项收纳。`Always` 固定放入菜单，`Never` 留在主栏。极窄窗口会裁切保留项，请根据重要命令的最小尺寸给容器留出空间。弹出菜单复用原节点和命令，保持禁用、选中及绑定状态。通过 `CommandBar.Text` 本地化更多按钮名称。
- Tab 将命令栏作为一个停靠点。方向键在当前区域移动，Home / End 到首末项。聚焦更多按钮后按上、下方向键或激活键打开。Enter 或空格激活，Esc 关闭并返回更多按钮。菜单过高可滚动。使用宿主 API 时传入 `UI_HOST_HOME`、`UI_HOST_END` 或 C# 的 `HostedKey.Home`、`HostedKey.End`。

在 C 中可用 `ui_node_set_property` 设置 `UI_PROPERTY_ICON`、`UI_PROPERTY_APPEARANCE` 等字符串属性。C++ 类型目录提供 `sunfleck::elements::Button::IconProperty.target`。C# 直接使用 `new Sunfleck.Elements.Button(app) { Icon = "Save", Appearance = "Primary" }`。各语言可运行示例见安装目录的 `share/sunfleck/examples`。

### 输入和选择

- 直接命令与路由命令在切换值、写回模型和执行操作前检查可执行状态。条件变化后应通知命令系统重新查询。模态对话框限制后台快捷键和辅助功能操作。编辑提交引起焦点切换时，Enter 抬起不会再次激活新焦点。
- 虚拟列表和表格的键盘移动按全局行索引定位，排序后按身份保留选择。多选表格中方向键移动焦点，激活键切换成员。显式清空单选后滚动仍保持空选择。
- ScrollView 在 DPI 变化时保持逻辑偏移并受新滚动范围约束。滚动范围只包含项目间距。依赖原末尾空隙的页面可给末项增加 Margin。

## 更早版本

从 1.2.0 升级时请成套替换头文件、库和 fleckc。C++ 异步命令使用新增的 `ui_command_set_started` 入口，旧版原生库未导出该符号。旧版非模板 `sunfleck::RelayCommand` 继续可用，强类型命令在 `sunfleck::mvvm` 命名空间下。重新生成绑定头后可在编译错误中看到 SFCPP 代码及 Fleck 源位置。

从 1.1.0 升级时，API 和 Fleck 资源版本未改变，版本握手无法检测 1.1.0 原生库缺少的新增入口。使用选择集合、绑定实例、编程式 RelativeSource 或按引用绑定时，请同时更新库、程序集和生成器。重新运行 fleckc 后，映射中的每个绑定都包含各处引用的文件位置和绑定选项。

## 重建顺序

1. 使用同一源码候选重建并安装原生库、头文件、C# 程序集、fleckc、组件生成器和开发工具。
2. 使用新接口的项目应指定 `find_package(Sunfleck 1.3.5 CONFIG REQUIRED)`。CMake 按 `SameMinorVersion` 匹配版本，要求 1.3.4 的项目也能使用 1.3.5。
3. 重新导出组件元数据并编译页面，更新 `.flkb`、生成 C/C++ 页面和内嵌组件资源。只重新链接旧生成页面不够。
4. 重新编译应用并成套部署托管与原生产物。独立 Demos 的私有 SDK 和开发工具也需更新。
5. 从安装后的 SDK 验证三语言消费，记录实际源码、库和资源身份；不要沿用旧候选的通过结论。

## 版本入口

| 入口 | 当前契约 | 不匹配时 |
|---|---|---|
| C App 创建 | `ui_app_options.api_version=UI_API_VERSION`，当前为 5 | 返回 `UI_ERROR_VERSION_MISMATCH`，输出 App 为空 |
| 运行时查询 | `ui_api_version()` | C# 创建 App 前检查；旧库缺少入口也报告 VersionMismatch |
| 页面/组件资源 | `FLECK` + 字节 `0x10`，即 v16；生成 C/C++ 内嵌同一资源 | 版本字节不匹配时返回 `UI_ERROR_VERSION_MISMATCH`，要求重编译 |
| 手写 Builder | 添加节点前调用 `ui_fleck_require_version`，固定为编写该 Builder 时使用的 ABI 版本 | 缺失握手或版本错误在读取载荷前拒绝 |
| 组件类型描述 | `UI_COMPONENT_TYPE_VERSION` 当前为 2，独立于 App ABI | 读取属性数组前拒绝旧版描述 |

Fleck XML 的 `xmlns="urn:sunfleck:v1"` 是标记语法命名空间，不随 App ABI 改名；主题 `FLKTH` 有独立资源版本。生成器将资源版本固化在产物中，重新编译旧生成源码不能绕过检查。

## 尺寸与轨道

API v5 引入二维 Grid。省略行列定义时，所有子项默认放入同一单元格。旧单行页面需补上 `ColumnDefinitions` 和 `Grid.Column`，或改用 Flex。[二维 Grid](../../docs/guides/layout-properties.md#二维-grid)

API v3 删除 `UI_PROPERTY_PREFERRED_WIDTH`、生成类型中的同名描述、`ui_fleck_node_spec.preferred_width` 和 `ui_node_set_track` / C# `SetTrack`，后续属性编号发生变化。固定宽度使用 Width；Flex 的增长基础使用 MinWidth + Weight；DockHost 高度使用 Height。完整例外与替代写法见 [PreferredWidth 迁移](../../docs/guides/layout-properties.md#preferredwidth-迁移)。

Width/Height/Min/Max 的原生有效值从整数改为 `UI_VALUE_LENGTH`，C# 属性改为 `Length`。整数或 double 模型源仍可绑定；读取必须按 Length 处理。C# 数字隐式转换为 Pixels，Auto/Infinity 使用对应静态值。旧 C 整数 Height 便利入口的范围与读取限制见 [布局属性](../../docs/guides/layout-properties.md#绑定与代码)。

Margin 从字符串改为 `UI_VALUE_THICKNESS`；C++ 使用 `ui_thickness`，C# 使用 `Thickness`。Fleck 保留逗号分隔写法并支持小数，模型和 TemplateBinding 的属性类型需同步迁移。

## 间距与内边距

API v4 将 `ui_node_set_layout` 的两个参数及 `ui_fleck_node_spec.spacing/padding` 改为 double；旧二进制必须重编译。Spacing/Padding 的属性值改为 `UI_VALUE_DOUBLE`，C++/C# 生成描述使用 double。整数模型仍可绑定，Weight 保持整数。当前 Fleck 数值范围为 0..10000000，Spacing 可写 `Theme`；API 中仅 -1 表示主题默认值。Padding 保持四边相同的单值，不是 Thickness。资源 v15 用 binary64 保存这两个值。

## 属性与上下文

- 既有 setter 与绑定共用属性层。清除局部值显露较低层；动画覆盖期间基础值继续更新。相同有效值不会重置光标/选区，无其他脏内容时 Poll(0) 可返回 Timeout。
- 普通节点和组件使用同一 DataContext 继承规则：显式空值截断继承，清除局部值恢复继承。模型销毁会移除其提供的绑定值，不保留文本快照；需要快照时应先显式解绑或赋值。
- 自定义属性的 Inherits 由框架维护；不同注册类型的同名属性不互相继承。原枚举仍表示内建宿主属性，注册标识优先解析组件自定义同名属性，并拒绝写入只读属性。

值优先级、生命周期、注册标识和代码示例见 [属性系统](../../docs/guides/property-system.md)。
## Windows 交互

Windows 原生窗口向 UI Automation 提供控件名称、角色、焦点、屏幕坐标及适用的交互模式。Fleck 的 `Id` 对应 AutomationId。文本框通过 Value 模式编辑，密码框拒绝读取明文。内建控件主题响应 Windows 对比度主题的启用、颜色变更及恢复。

按钮和图标按钮可用 `DragText` 提供文本，编辑控件可用 `AllowDrop="true"` 接受文本并发布编辑结果。以下页面可以直接操作。

```xml
<Window xmlns="urn:sunfleck:v1" Title="Drag and drop">
  <StackPanel>
    <Button Content="拖动地址" DragText="上海"/>
    <TextBox Id="address" AllowDrop="true"/>
  </StackPanel>
</Window>
```

原生应用在指针事件中调用 `ui_node_start_drag`，用 `ui_node_set_drop_handler` 注册接收的格式。C++ 对应 `Node::startDrag` 和 `setDropHandler`，C# 对应 `Node.StartDrag` 和 `SetDropHandler`。Windows OLE 支持复制 UTF-8 文本、多个文件路径，以及仅供同一应用使用的 64 位对象标识。C 回调中的路径和文本在回调期间有效。取消或未成功投放时 C 返回 `UI_CANCELLED`，C++ 和 C# 返回 false。使用拖放的宿主应在 STA 线程创建 Windows 原生窗口。

1.3.0 按需注册原生拖放。开窗时已有接收目标的窗口会注册 OLE。开窗后添加的 `AllowDrop` 或接收处理器在渲染该树的 Poll 返回前生效。仅发起拖放的窗口在首次发起时初始化。宿主如需自行使用 COM，应显式初始化自己的线程，不能依赖普通窗口隐式初始化 OLE。

通过启动令牌连接 Inspector 时仍立即检查授权。普通应用的按进程附加检查从首轮 Poll 起约 750 ms 后开始，后续轮询间隔不变。
