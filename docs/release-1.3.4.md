# Sunfleck SDK 1.3.4

本版增加了表单编辑控件、精确十进制运算和桌面输入接口。C、C++ 和 C# 共享原生绑定引擎。

## 表单与数据绑定

- [NumericBox](sdk.md#numericbox) 支持十进制步进、范围校验和独立的显示精度。C++ 可使用 `sunfleck::decimal`，C# 可使用 `Decimal128`。
- [EditableChoice](editable-choice.md) 支持输入筛选、键盘选择和自由文本。[DatePicker 和 Calendar](date-picker.md) 分别提供弹出和内嵌日历，区分输入草稿和已确认日期。
- `PriorityBinding` 按顺序选择可用的绑定，`BindingGroup` 可以统一校验、提交和取消表单编辑。集合视图支持当前位置同步，单选控件可以按行键绑定。
- [虚拟列表与表格](virtual-navigation.md) 支持定位和滚动到目标行。表格命令执行前会尝试提交编辑，校验失败时保留草稿。

## 窗口与输入

新增键盘与焦点事件、文本选区、[指针捕获](pointer-capture.md)、[拖入反馈](drag-feedback.md) 和关闭确认。Windows 桌面支持读取和设置[窗口状态及原生窗口互操作](window-interop.md)。

## 升级注意事项

API 仍为 v5，Fleck 资源仍为 v16。请成套升级原生库、头文件、托管程序集和 `fleckc`，并重新编译应用与页面。重点检查 Slider 的双精度值、C# 命令参数的实际类型，以及分组编辑时的写回时机。

[从 1.3.3 升级](sdk-migration.md#从-133-升级到-134) · [上一版说明](release-1.3.3.md)
