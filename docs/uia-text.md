# 无障碍文本与 Windows UI Automation

框架使用同一份已提交文本支持跨平台读取、选择、滚动和 Windows `TextPattern`。IME 组合中的临时输入不计入文本。读取 `DocumentView` 前需完成文档布局。

| 控件 | 读取 | 选择 | 滚动到文本范围 |
| --- | --- | --- | --- |
| `TextBox` | 当前文本，含只读模式 | 单选区或插入点 | 编辑器内部滚动 |
| `TextBlock` | 只读 | 仅 `IsTextSelectionEnabled="true"` 时支持 | 无内部滚动 |
| `Label` | 只读 | 不支持 | 无内部滚动 |
| `DocumentView` | 排版后的纯文本 | 单选区或插入点 | 文档内滚动 |
| `PasswordBox` | 不提供内容 | 无障碍文本接口不可用 | 无障碍文本接口不可用 |

## 跨平台接口

`ui_node_get_accessible_text` 的缓冲区大小以 UTF-8 字节计，包含结尾零字节。先用空缓冲区查询大小，再分配并读取。容量不足时返回 `UI_ERROR_BUFFER_TOO_SMALL` 和所需大小。`ui_accessible_text_info` 的 `length`、`anchor`、`caret` 均以 UTF-16 代码单元计，与本机 `wchar_t` 宽度无关。

选择接口保留方向。滚动接口接收有序的半开范围 `[start, end)`，不改变选区。下面的 C++ 示例假设 `editor` 为已布局的可编辑 `TextBox`。

```cpp
editor.setText("A\xf0\x9f\x8c\xb1Z"); // A🌱Z
editor.selectAccessibleText(3, 1);
ui_accessible_text_info info{};
const auto text = editor.accessibleText(&info);
editor.scrollTextIntoView(1, 3, true);
```

此时 `length` 为 4，反向选区的锚点为 3，光标为 1。位置 2 位于代理对内部，传入 `ui_node_select_accessible_text` 或 `ui_node_scroll_text_into_view` 时会返回 `UI_ERROR_INVALID_ARGUMENT`。这些 API 需在所属 UI 线程调用。只读控件仍可选择，禁用控件拒绝选择和滚动。

`DocumentView` 支持通用滚动指标。通用 `scrollTo` 和 `scrollMetrics` 使用 DIP，原有 `setDocumentScroll` 和 `documentScroll` 使用设备像素。同一帧内先后提交标题锚点和位置时，最后一次请求优先。

### C# 示例

```csharp
var snapshot = article.GetAccessibleText();
var first = snapshot.Text.IndexOf("摘要", StringComparison.Ordinal);
if (first >= 0 && snapshot.Selectable)
{
    article.SelectAccessibleText((uint)first, (uint)first + 2);
    article.ScrollTextIntoView((uint)first, (uint)first + 2);
}
```

`article` 是已完成布局的 DocumentView。先确认范围仍属于当前文本。通用选择接口不更新绑定源。

## Windows 客户端

通过元素的 `TextPattern` 获取 `DocumentRange`、`GetSelection()` 或 `GetVisibleRanges()`。单选区控件没有选中文字时返回位于插入点的空范围。`RangeFromPoint` 使用屏幕物理像素，返回就近的插入位置。`GetBoundingRectangles` 仅返回范围的可见部分，空范围返回空数组。

范围支持复制、端点比较与移动、按单位展开、前后向查找、读取、选择及滚动。字符移动按 Windows ICU 字素边界执行，避免拆开代理对和组合字符。`GetText(-1)` 读取整个范围，非负上限按 UTF-16 长度向下截到完整字素。`FindText` 使用 Windows 序数比较，可忽略大小写。

依照 [Microsoft UI Automation 文本单位](https://learn.microsoft.com/en-us/windows/win32/winauto/uiauto-uiautomationtextunits)，未实现的格式单位使用单词，页单位使用整篇文档。行单位结合布局提供的软换行和全文显式换行。视口外未提供软换行的区域只能按显式换行导航。属性查询支持 `IsReadOnly`，不支持多选区、富文本格式属性或嵌入子元素。

范围保存创建时的文本。每次操作重新核对元素身份和内容，文字改变或元素离开可访问树后会返回 `UIA_E_ELEMENTNOTAVAILABLE`，此时应重新获取范围。单纯移动选区或滚动不会使已有范围过期。几何数据只在请求可见范围、命中点、矩形或行单位时生成。

## 回归验证

[跨平台测试](../tests/accessible_text.cpp)使用无窗口软件渲染。[Windows UIA 客户端](../tests/windows_accessibility_patterns.ps1)需要交互式桌面。在启用测试的 Windows 构建目录上运行以下命令。

```powershell
cmake --build out/local --config Release --target accessible_text_test windows_accessibility_patterns_fixture
ctest --test-dir out/local -C Release -R '^(accessible_text|windows_accessibility_patterns)$' --output-on-failure
```
