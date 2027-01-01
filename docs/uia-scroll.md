# Windows UI Automation 滚动

在 Windows 桌面上，应用按常规方式设置滚动容器、内容尺寸和滚动条策略即可。布局完成后，只要至少一个方向有有效视口和正的滚动范围，UI Automation 客户端就能从容器获取 `ScrollPattern`。内容缩小或窗口尺寸改变后，客户端应重新查询可用性和各轴状态。

| 容器 | 参与计算的区域 |
| --- | --- |
| `ScrollView` | 扣除滚动条占用空间后的内容视口。禁用某轴时该轴不可滚动 |
| `ListView`、`TreeView` | 垂直滚动区域。虚拟列表按全体行的布局范围计算 |
| `DataGrid` | 纵向按表头以下的行视口计算，横向按冻结列以外的可滚动区域计算 |
| `DocumentView` | 文档内纵向滚动，按排版后的总高度和视口计算 |

## 客户端约定

遵循 [Microsoft 的 Scroll 模式约定](https://learn.microsoft.com/en-us/windows/win32/winauto/uiauto-implementingscroll)。每轴的滚动百分比为当前偏移除以最大偏移，视口百分比为视口长度除以内容总长度，均以 0 到 100 表示。水平从右到左时，最右端为 0，最左端为 100。不可滚动轴报告 `Scrollable = false`、`ScrollPercent = -1` 和 `ViewSize = 100`。

- `SetScrollPercent` 接受有限的 0 到 100，传入 `NoScroll`（−1）保留该轴位置。
- `Scroll` 的小步长为 24 DIP，最多一个视口。大步长为一个视口。`NoAmount` 保留位置。步进抵达边界后停在边界。
- 无效枚举、非有限值或超范围百分比返回 `E_INVALIDARG`。要求移动不可滚动轴返回 `UIA_E_INVALIDOPERATION`。两轴通过检查后才会一起写入。
- 禁用的控件允许读取，滚动请求返回 `UIA_E_ELEMENTNOTENABLED`。控件离开可访问树后，例如打开框架内的模态对话框遮住背景，旧引用发起的滚动返回 `UIA_E_ELEMENTNOTAVAILABLE`。

[Windows 提供程序](../src/windows_accessibility.cpp)通过现有窗口消息桥在 UI 线程读写。滚动范围来自最近一次布局的 `ui_scroll_metrics`，连续请求使用最新位置。位置改变时调用 `ui_scroll_to`，与应用主动滚动共用失效、虚拟化和 `UI_SCROLL_PROGRAMMATIC` 通知路径。客户端若要操作新进入视口的行，应等到下一次布局将其加入可访问树。

## 逐项定位与文档滚动

`ScrollItemPattern` 支持将 DataGrid 单元格、列表项、树项及表格行带入视口。虚拟行可从 [GridPattern](accessible-grid.md) 按位置取得单元格，客户端应等待下一轮布局。列表和树的逐项定位面向已有可访问元素。

`DocumentView` 在排版、锚点和滚动裁剪完成后提供纵向指标。水平方向的代码块及表格各自滚动，文档整体不报告横向范围。原有文档滚动方法使用设备像素，通用滚动方法使用 DIP。锚点和偏移按最后一次请求执行。也可使用[文本范围](uia-text.md)定位内容并保留选区。

## 验证

在有交互式桌面的 Windows 会话中，使用启用测试的本地构建目录运行以下命令。多配置生成器需在两条命令中选择同一配置。

```powershell
cmake --build out/local --target windows_accessibility_fixture --config Release
ctest --test-dir out/local -C Release -R '^windows_accessibility$' --output-on-failure
```

[外部客户端](../tests/windows_accessibility.ps1)依次启动[测试窗口](../tests/windows_accessibility.cpp)的控件和滚动场景。滚动场景检查实际可见内容、虚拟项、冻结列、方向、边界、错误的原子性、内容缩小、禁用状态和模态遮挡。
