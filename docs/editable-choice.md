# 可编辑选择与自动补全

`EditableChoice` 将 `TextBox`、以输入框为锚点的 `Popup` 和 `ListView` 组合为一个节点。用代码创建组件，将 `Root` 插入页面。数据源是同一 `App` 中启用了文本集合的模型，可以只提供标签，也可以为每行附上独立的对象模型。组件拥有独立的集合视图，保留源行标识和顺序。多个组件可以同时筛选同一数据源，互不改变选中项和源集合的当前位置。

## 输入与确认

| 操作 | 行为 |
| --- | --- |
| 输入文字或调用 `Query` | 更新草稿，按标签做区分大小写的 UTF-8 子串筛选。空查询显示所有候选，无匹配时收起列表。 |
| ↑ 或 ↓ | 若尚未编辑，先显示全部候选。首次向上从末行开始，向下从首行开始。高亮移到边界后停止，保留输入框草稿与已选对象。 |
| Enter 或 `TryCommit` | 优先采用显式高亮的项。无高亮时，完整标签唯一匹配才能确定对象。同名项用方向键或指针区分。 |
| 点击候选 | 按行标识确认并把焦点移回输入框。 |
| Esc、`Cancel` 或焦点移到组件外 | 放弃草稿与高亮，恢复确认过的文本和选择。 |
| `Select(identity)` | 直接选择原集合中的一项。传入 `0` 可清空文本和选择。 |

限定选择模式下，无法确定唯一对象时 `TryCommit` 返回 `false`，保留输入内容和上一次确认的值，`HasError` 为真。重新输入、导航、确认或取消可清除该错误。自由输入模式允许采用未匹配或有重名的文本，此时行标识为 `0`，选中对象为空。无对象模型的纯文本行也可以选中，判断是否选中行应使用行标识。

输入法组字期间，预编辑文本不参与筛选，方向键、Enter 和 Esc 留给输入法。宿主提交文本后才更新候选。在组字期间主动改写草稿或确认、取消、切换选择会得到 `UI_ERROR_INVALID_STATE`。使用宿主文本协议时，预编辑通过 `ui_host_text_preview` 传递，提交通过 `ui_host_text_update` 传递。

## 接入

C 使用 `<sunfleck/ui.h>`。下面的 `source` 已启用文本集合。

```c
ui_node* root = NULL;
ui_result result = ui_editable_choice_create(app, source, UI_CHOICE_RESTRICTED, &root);
if (result == UI_OK) {
    result = ui_node_append(container, root);
}
ui_editable_choice_state state = {0};
if (result == UI_OK) {
    result = ui_editable_choice_get_state(root, &state);
}
```

`ui_editable_choice_query(root, text)` 设置草稿，`ui_editable_choice_select(root, identity)` 按标识选择。`ui_editable_choice_finish(root, 1)` 确认，传 `0` 取消。限定选择无法确认时返回 `UI_ERROR_INVALID_ARGUMENT`，可读取 `state.invalid` 判断校验状态。`state.text` 为借用的 UTF-8 指针，跨操作保存时请复制。

C++ 使用 `<sunfleck/choice.hpp>`。`state()` 返回与 C 相同的状态，`text()` 返回已确认文本的副本。

```cpp
sunfleck::PropertyModel source(app);
source.enableTextCollection();
const char* labels[] = {"Alpha", "Alpine", "Beta"};
source.spliceItems(0, 0, labels);
sunfleck::EditableChoice choice(app, source, UI_CHOICE_RESTRICTED);
app.setRoot(choice.root());
choice.select(source.item(2).first);
choice.query("Al");
choice.cancel();  // 仍选中 Beta
```

C# 中 `Editor.Text` 是编辑中的草稿，`Text`、`SelectedIdentity`、`SelectedModel` 是确认后的结果。应用可以在编辑器的操作回调中读取它们。

```csharp
using var source = app.CreatePropertyModel();
source.EnableTextCollection();
source.SpliceItems(0, 0, "Alpha", "Alpine", "Beta");
var choice = new EditableChoice(app, source, ChoiceMode.FreeText);
app.SetRoot(choice.Root);
choice.Editor.SetAction(_ =>
{
    Console.WriteLine($"{choice.SelectedIdentity} {choice.Text}");
});
```

C++ 与 C# 默认均为限定选择，C 以 `UI_CHOICE_FREE_TEXT` 启用自由输入。用户通过 Enter 或点击候选确认成功时触发输入框上的操作。程序调用 `Select`、`TryCommit` 或 `Cancel` 时由调用者处理结果。读取 `HighlightedIdentity`、`CandidateCount` 和 `IsOpen` 可分别获得高亮项、当前视图的候选总数和弹层状态。

## 使用边界

- 节点和内部视图由 `App` 管理。使用期间保持源集合模型和行模型有效。行移动后标识不变。编辑中增删匹配行会更新候选和弹层。移除已选行会清空已确认的值，保留尚未确认的草稿，取消时恢复为空。
- 可通过 `List` 设置现有列表项模板来展示附加信息，筛选仍以源标签为准。模板宜使用只读展示节点。组件管理列表数据源、临时选择和弹层开关。
- 通过 `Query` 设置程序草稿。直接写入 `Editor.Text` 不会触发用户输入筛选。需要延迟到确认时再写业务对象的场景，在确认回调中读取结果，避免给编辑器文本配置实时双向写回。
- 这是供 C、C++ 和 C# 调用的组合工厂。Fleck 页面可预留容器再追加生成的根节点。筛选在本地集合执行，无拼音、模糊搜索或远端查询协议。
