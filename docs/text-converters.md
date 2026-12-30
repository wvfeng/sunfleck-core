# C++ 自定义值与文本转换

使用 C++20 时，可针对自己的值类型特化 `sunfleck::TextConverter<T>`。在第一次用到该类型的属性或集合前引入特化，通常把它与类型定义放到同一头文件。注册在编译期生效，无需为每个窗口单独配置。

## 示例

下面的编号使用 `R-数字` 格式。解析拒绝缺少前缀、尾随字符和越界的输入。编号不需要默认构造器，也可以包含不可赋值的成员。

```cpp
#include <sunfleck/binding.hpp>
#include <charconv>
#include <stdexcept>

struct RecordId {
    const unsigned number;
    explicit RecordId(unsigned n) : number(n) {}
};

template<> struct sunfleck::TextConverter<RecordId> {
    static std::string format(const RecordId& id) {
        return "R-" + std::to_string(id.number);
    }
    static RecordId parse(std::string_view text) {
        if (!text.starts_with("R-")) throw std::invalid_argument("missing prefix");
        unsigned n{};
        auto end = text.data() + text.size();
        auto result = std::from_chars(text.data() + 2, end, n);
        if (result.ec != std::errc{} || result.ptr != end)
            throw std::invalid_argument("invalid ID");
        return RecordId(n);
    }
};
static_assert(sunfleck::TextConvertible<RecordId>);
```

下面在窗口拥有者的作用域内建立绑定。假设 `app` 已载入名为 `editor` 的 TextBox 和名为 `label` 的 TextBlock。变量与 `model` 应在绑定使用期间保持有效。

```cpp
using namespace sunfleck;
unsigned current = 7;
PropertyModel model(app);
model.property("Id", [&]{ return RecordId(current); },
               [&](RecordId id){ current = id.number; });
model.property("Label", [&]{ return RecordId(current); });
auto editor = app.findFleckNode("editor");
auto edit = editor.setBinding(UI_PROPERTY_TEXT,
    Binding("Id").source(model).updateSourceTrigger(UI_UPDATE_EXPLICIT));
model.bind(app.findFleckNode("label"), UI_PROPERTY_TEXT, "Label", UI_BIND_ONE_WAY);

// 在保存按钮回调中使用。成功后通知依赖 Id 的只读属性刷新。
auto save = [&] {
    auto status = ui_node_update_source(editor.nativeHandle(), UI_PROPERTY_TEXT);
    if (status == UI_OK) model.notify("Label");
    return status;
};
```

对 `Label` 请求双向绑定会返回 `UI_ERROR_INVALID_ARGUMENT`。代码直接改变 `current` 时，用 `model.notify("Id")` 和 `model.notify("Label")` 分别通知相应的绑定。

## 转换与错误约定

- `format(const T&)` 返回 UTF-8 字符串。SDK 持有格式化结果的副本，拒绝内嵌 NUL。建议保证 `parse(format(value))` 可还原原值。格式化异常属于模型读取失败，可通过 `model.takeError()` 取得异常。
- `parse(std::string_view)` 返回 `T`。传入的文本只在本次调用期间有效。校验、读取组提案和实际提交都可能触发解析，请保持转换无副作用。输入不合法时抛出异常，如 `std::invalid_argument`。直接调用 `PropertyModel::parse<T>` 时解析器异常会传给调用方。
- 对 `std::optional<T>`，空文本表示 `std::nullopt`，解析时跳过 `parse`。有值时格式化结果必须非空。普通 `T` 是否接受空文本由解析器决定。上例中 `R-0` 与空值不同。
- 编辑时输入 `R-` 或 `R-9x`，解析失败会保留草稿与原始模型值，`edit.hasError()` 为真。显式提交返回 `UI_ERROR_INVALID_ARGUMENT`，`edit.isPending()` 仍为真。改为 `R-19` 并重新提交后，setter 才会收到编号，错误随之清除。使用 `edit.updateSource()` 时 C++ 将失败状态包装为 `sunfleck::Error`。
- 对 `BindingGroup`，各字段先验证转换，再用 `proposed.getValue<RecordId>(model, "Id")` 读取提案。字段解析失败或组规则返回错误时，`commitEdit()` 返回 `false`，不会调用各字段的 setter，修正后可重试。

## 边界与回归

自定义值在 C ABI 中使用 `UI_VALUE_STRING`。集合的标量行通过 `Value` 提供格式化结果，选择匹配采用文本键，因此不同值要有可区分的文本。类型特有的比较或排序逻辑需要由应用提供。此扩展点适用于 C++，不改变 C 和 C# 的类型系统。

源码中的 `core/tests/text_converter.cpp` 覆盖非默认构造类型、空值、只读属性、双向编辑、错误修正、组验证和同名选项的选择回写。已在 Windows x64、MSVC、软件无窗口宿主上验证。
