# 拖入过程与投放反馈

为目标控件注册反馈处理函数，按位置和来源允许的效果决定是否接收。只在最终投放时读取文件或文本。已有的 `AllowDrop="true"` 和 `SetDropHandler` 仍可单独使用。

## 事件顺序

| C 枚举 | C# 枚举 | 触发与返回值 |
|---|---|---|
| `UI_DRAG_ENTER` | `DragAction.Enter` | 第一次进入目标，返回允许的单一效果或拒绝 |
| `UI_DRAG_MOVE` | `DragAction.Move` | 在同一目标内移动，可随位置改变决定 |
| `UI_DRAG_LEAVE` | `DragAction.Leave` | 离开、取消或目标失效，使用上次位置清理反馈，忽略返回值 |
| `UI_DRAG_DROP` | `DragAction.Drop` | 预览已接受，提供实际数据，返回最终效果或拒绝 |

坐标以窗口客户区左上角为原点，单位是设备像素。子元素没有对应类型的处理函数时，可由祖先接收。跨控件移动先通知原控件离开，再通知新控件进入。预览拒绝后仍可在后续移动时改为接受。最终拒绝预览时以 `Leave` 收尾，不读取投放数据。已收到 `Drop` 的目标不会再收到本次拖入的 `Leave`，请在两种收尾事件中都清除高亮。

返回值必须是来源允许的一种效果。`None` 拒绝，`Copy` 复制，`Move` 移动，`Link` 建立链接。组合值或来源未允许的值按拒绝处理。反馈表示处理结果，框架不会替应用移动文件或建立链接。只有在应用确实完成移动语义时才返回 `Move`，因为拖动来源可能据此移除原数据。

## C# 示例

以下目标只接受复制，进入时记录位置，最终投放时分别处理文本和文件列表。`target` 是已有的 `Node`。

```csharp
bool highlighted = false;
target.SetDragFeedbackHandler(DropKind.Text | DropKind.Files, (_, e) =>
{
    bool canCopy = (e.AllowedEffects & DropEffect.Copy) != 0;
    highlighted = canCopy && (e.Action is DragAction.Enter or DragAction.Move);
    if (highlighted)
    {
        Console.WriteLine($"({e.X}, {e.Y})");
    }
    if (e.Action == DragAction.Leave || !canCopy)
    {
        return DropEffect.None;
    }
    if (e.Action == DragAction.Drop && e.Data is { } data)
    {
        if (data.Kind == DropKind.Files)
        {
            foreach (var path in data.Files!)
            {
                Console.WriteLine(path);
            }
        }
        else
        {
            Console.WriteLine(data.Text);
        }
    }
    return DropEffect.Copy;
});
```

`e.X` 和 `e.Y` 是当前落点。若同一控件还注册了旧的 `SetDropHandler`，请在反馈函数中只决定是否接收，实际处理数据交给旧函数。反馈返回 `None` 会阻止旧函数执行，旧函数返回 `false` 也会拒绝投放。只启用 `AllowDrop` 的文本框使用复制效果，接受后替换文本。设置旧处理函数会接管默认文本写入。

## C 和 C++

包含 `<sunfleck/ui.h>` 或 `<sunfleck/ui.hpp>`。两种语言共用下面的回调签名。`data` 仅在 `UI_DRAG_DROP` 时有效，文本和各文件路径是借用的 UTF-8 字符串。回调返回前复制后续需要的数据。控件不会保存传入的文件数组或借用指针。

```c
static ui_drop_effect receive_files(ui_node* target, ui_drag_action action,
    ui_drop_kind kind, int32_t x, int32_t y, uint32_t allowed,
    const ui_drop_data* data, void* context)
{
    (void)target;
    (void)x;
    (void)y;
    (void)context;
    if (action == UI_DRAG_LEAVE || kind != UI_DROP_FILES ||
        !(allowed & UI_DROP_EFFECT_COPY)) return UI_DROP_EFFECT_NONE;
    if (action == UI_DRAG_DROP) {
        for (uint32_t i = 0; i < data->count; ++i) {
            puts(data->paths[i]);
        }
    }
    return UI_DROP_EFFECT_COPY;
}
```

使用 `puts` 时还需包含 `<stdio.h>`。C 调用 `ui_node_set_drag_feedback_handler(target, UI_DROP_FILES, receive_files, NULL)`，C++ 调用 `target.setDragFeedbackHandler(UI_DROP_FILES, receive_files)`。每个节点有一个反馈函数。传入空函数指针可取消订阅，C# 使用 `target.SetDragFeedbackHandler(0, null)`。替换或注销可能同步向原函数发送 `Leave`，请在注销返回后再释放原上下文。

回调在 UI 线程同步执行。失焦、禁用、虚拟化行移出、热更新和关窗都可能结束当前反馈。`Leave` 只需清理本地状态，修改布局或重新注册请延后执行。需要在边缘滚动时，可根据最近一次 `ScrollMetrics` 快照判断范围，再由应用调用 `ScrollTo`。坐标与滚动偏移的单位不同，滚动偏移使用逻辑像素。

## 宿主输入与平台范围

打开 headless 窗口后，使用 `ui_host_drag`、`App::hostDrag` 或 `HostedSurface.Drag`。按次序传入 `Enter`、零到多次 `Move`，最后传 `Drop` 或 `Leave`。预览阶段传一种数据类型和允许的效果位，只有 `Drop` 传实际数据。取消时无需数据。C 的 `UI_OK` 配合 `UI_DROP_EFFECT_NONE` 表示目标拒绝，调用参数错误和过期会话另有错误码。

```cpp
ui_drop_data data{UI_DROP_TEXT, "sample"};
const auto preview = app.hostDrag(UI_DRAG_ENTER, x, y, data.kind);
if (preview == UI_DROP_EFFECT_COPY) {
    const auto result = app.hostDrag(UI_DRAG_DROP, x, y, data.kind, UI_DROP_EFFECT_COPY, &data);
    (void)result;
} else {
    app.hostDrag(UI_DRAG_LEAVE, 0, 0, data.kind);
}
```

- Windows OLE 目标根据来源支持的效果反馈复制、移动或链接。读取 `CF_UNICODETEXT` 和 `CF_HDROP`。已有原生拖出接口继续只声明复制，同应用对象令牌只在发起拖动的应用内有效。
- X11 的 XDND 和 macOS 的 AppKit 接收路径只请求复制。X11 接收 UTF-8 文本和本地文件 URI，AppKit 接收文本和本地文件 URL。这两条路径仍需在目标平台实机验收。
- 源码中的 `tests/drag_feedback.cpp` 验证宿主事件顺序、跨控件、拒绝、旧回调和清理。`tests/win32_drop.cpp` 使用真实 HWND 和 OLE 数据对象驱动 `IDropTarget`，不依赖手动拖动。
