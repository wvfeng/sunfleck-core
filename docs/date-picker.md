# DatePicker 与 Calendar

`DatePicker` 使用输入框和带锚点的弹层。`Calendar` 将同一套日期网格放在输入框下方，始终可见。两者均为代码创建的组合控件，生成的节点归 `App` 管理。将 `Root` 加入窗口或已有 Fleck 容器，在应用的 UI 线程操作。

## 日期和草稿

日期采用公历，精度为一天，支持 `0001-01-01` 到 `9999-12-31`，不携带时刻和时区。输入框接受固定格式 `yyyy-MM-dd`，使用半角数字和短横线。`2000-02-29` 合法，`2100-02-29` 无效。上下限均包含端点。创建时会检查范围顺序、初值和每个日历日期。

- 默认允许空值。清空输入框后仍需确认。必填模式若未指定初始日期，使用本地今天，超出范围时取最近的端点。
- `Value` 是上次确认的日期，`Editor.Text` 是输入草稿，`Cursor` 是日历中高亮的日期。未选择日期时，高亮从范围内的今天或最近端点开始。
- 手输或 `Edit` 允许尚未完成的草稿。日期合法且在范围内时会同步日历。确认失败时，`TryCommit` 返回 `false`，`HasError` 为真，保留草稿和原值。重新编辑、导航或取消可清除错误。
- 点击日期立即确认。键盘导航仅更新光标和草稿。先按月移动，目标月份天数不足时取月末，再按日移动，最终停在允许的范围内。
- 用户按 Enter 或点击日期确认成功，会触发编辑器的操作回调。程序调用 `TryCommit` 或直接设置值时由调用方处理结果。需要确认后才写入模型时，在操作回调中读取 `Value`。

## 交互

| 操作 | 结果 |
| --- | --- |
| 点击展开按钮、F4 或 Alt+↓ | 打开弹层。再次触发时取消编辑并收起弹层。 |
| 弹层关闭时按 ↑ 或 ↓ | 打开当前月份。左右键仍可移动输入光标。 |
| 日历可见时按 ← 或 → | 移动一天，可跨月、跨年。 |
| 日历可见时按 ↑ 或 ↓ | 移动七天。 |
| 日历可见时按 Home 或 End | 移至当月首日或末日，受范围限制。 |
| PageUp 或 PageDown | 移动一个月。按住 Ctrl 移动一年。弹层原先关闭时自动打开。 |
| Enter | 确认当前草稿。 |
| Esc 或焦点移出组件 | 取消草稿，恢复已确认日期和输入文本。内嵌日历仍可见。 |
| Tab 或 Shift+Tab | 移至其他控件。输入框是组件内唯一的 Tab 停靠点。 |

日历表头的双箭头切换年份，单箭头切换月份。星期标题默认依次为「一 二 三 四 五 六 日」。周起始日可配置为任意星期，标题和日期列会一起调整。日期区使用七列、六周，空白格和范围外的日期不可选。输入法组字期间按键优先交由输入法处理，外部写操作返回 `UI_ERROR_INVALID_STATE`。宿主提交文本后才处理新草稿。

## C

引入 `<sunfleck/ui.h>`。`ui_date` 的三个字段全部为零表示空值。`first_day_of_week` 为 `0` 至 `6`，依次对应周日至周六。传入空配置指针时使用默认值。显式配置使用版本 1。

```c
ui_date_picker_options options = {
    sizeof(ui_date_picker_options), 1, 1, 1,
    {1999, 1, 1}, {2100, 12, 31}, {2000, 2, 29}
};
ui_node* root = NULL;
ui_result result = ui_date_picker_create(app, &options, &root);
if (result == UI_OK) {
    result = ui_node_append(container, root);
}
ui_date_picker_state state = {0};
if (result == UI_OK) {
    result = ui_date_picker_get_state(root, &state);
}
```

用 `ui_calendar_create` 创建内嵌版本，此时 `state.button` 和 `state.popup` 为空。操作函数接收工厂返回的根节点。

| C 函数 | 用途 |
| --- | --- |
| `ui_date_picker_get_state(root, &state)` | 读取节点、已确认日期、光标、展开和错误状态。 |
| `ui_date_picker_select(root, date)` | 直接设置合规日期。越界或向必填组件传入空值会失败。 |
| `ui_date_picker_edit(root, draft)` | 设置 UTF-8 文本草稿。 |
| `ui_date_picker_open(root)` | 展开日历。 |
| `ui_date_picker_navigate(root, months, days)` | 按带符号的月数和天数导航。 |
| `ui_date_picker_finish(root, commit)` | `1` 确认，`0` 取消。草稿无效时返回 `UI_ERROR_INVALID_ARGUMENT`。 |

## C++

日期类型为 `std::chrono::year_month_day`，空值使用 `std::nullopt`。`sunfleck::Calendar` 与 `sunfleck::DatePicker` 共用操作接口。

```cpp
#include <sunfleck/date_picker.hpp>

using std::chrono::year;
sunfleck::DatePicker picker(app, {
    .minimum = year(1999) / 1 / 1,
    .maximum = year(2100) / 12 / 31,
    .value = year(2000) / 1 / 31
});
app.setRoot(picker.root());
picker.navigate(1);
picker.tryCommit(); // 2000-02-29
picker.edit("2100-02-29");
if (!picker.tryCommit()) {
    picker.cancel();
}
```

## C#

`Value` 使用 `DateOnly?`。下例用内嵌日历接收必填日期。

```csharp
using Sunfleck;

var options = new DatePickerOptions(
    Value: new DateOnly(2000, 2, 29),
    Minimum: new DateOnly(1999, 1, 1),
    Maximum: new DateOnly(2100, 12, 31),
    Nullable: false,
    FirstDayOfWeek: DayOfWeek.Monday);
var calendar = new Sunfleck.Calendar(app, options);
app.SetRoot(calendar.Root);
calendar.Editor.SetAction(_ =>
{
    Console.WriteLine(calendar.Value?.ToString("yyyy-MM-dd"));
});
```

## 使用边界

日期格式固定。`Grid` 的前七个子节点是按周起始日排列的标题，应用可自行替换标题文本。其余节点为复用的日期按钮。请保留组件管理的选中状态、按钮可用状态和弹层开关。需要切换范围或周起始日时重新创建组件。
