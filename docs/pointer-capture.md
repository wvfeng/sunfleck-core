# 指针捕获

当用户拖动自定义控件时，按下时的目标可以捕获指针。此后即使指针移出控件或客户区，移动和抬起事件仍沿捕获节点所在的路径传递。抬起时框架自动释放，也允许提前释放。

| 操作 | C | C++ `Node` | C# `Node` |
|---|---|---|---|
| 捕获 | `ui_node_capture_pointer(node)` | `capturePointer()` | `CapturePointer()` |
| 释放 | `ui_node_release_pointer(node)` | `releasePointer()` | `ReleasePointer()` |
| 查询 | `ui_node_has_pointer_capture(node, &captured)` | `hasPointerCapture()` | `HasPointerCapture` |
| 订阅丢失 | `ui_node_set_pointer_handler` 配合 `UI_POINTER_CAPTURE_LOST` | `setPointerHandler` 配合同一枚举 | `SetPointerHandler` 配合 `PointerAction.CaptureLost` |

C 的查询输出是 `int`，持有捕获时为 1。捕获仅适用于已打开窗口中可接受输入的节点。重复捕获同一节点或释放其他节点持有的捕获均安全。所有操作都在所属应用的 UI 线程执行。

## 拖动示例

下面的 C# 示例在按下时保存起点，移出控件后继续报告水平位移。取消时撤销预览，正常抬起才提交。

```csharp
var grip = app.FindFleckNode("grip");
int start = 0;
bool dragging = false;
grip.SetPointerHandler(PointerAction.Down, EventPhase.Direct, (sender, source, x, y) =>
{
    sender.CapturePointer();
    start = x;
    dragging = true;
    return true;
});
grip.SetPointerHandler(PointerAction.Move, EventPhase.Direct, (sender, source, x, y) =>
{
    if (dragging)
    {
        Console.WriteLine($"预览位移 {x - start}");
    }
    return dragging;
});
grip.SetPointerHandler(PointerAction.Up, EventPhase.Direct, (sender, source, x, y) =>
{
    if (dragging)
    {
        Console.WriteLine($"提交位移 {x - start}");
    }
    return dragging;
});
grip.SetPointerHandler(PointerAction.Cancel, EventPhase.Direct, (sender, source, x, y) =>
{
    Console.WriteLine("撤销预览");
    return true;
});
grip.SetPointerHandler(PointerAction.CaptureLost, EventPhase.Direct, (sender, source, x, y) =>
{
    dragging = false;
    return false;
});
```

事件沿用预览、直接、冒泡三阶段，坐标仍相对于当前窗口客户区，允许负值。回调返回真可停止后续路由。捕获本身会阻止同一手势再启动默认拖动，或抬起时误触其他控件。使用内置滑块、文本选择、滚动条或 Dock 拖动行为时，保留它们原有的输入处理即可。

## 时序与生命周期

| 情况 | 捕获节点收到的事件 |
|---|---|
| 正常结束 | `Up`，随后 `CaptureLost` |
| 主动释放或被同窗口其他节点替换 | 原持有者收到一次 `CaptureLost` |
| 系统取消、外部抢占、窗口失活、目标禁用或移除、窗口关闭 | `Cancel`，随后 `CaptureLost` |

进入 `CaptureLost` 时原节点已不再持有捕获。取消和丢失回调中重新申请捕获会得到 `UI_ERROR_INVALID_STATE`，如需重新开始请等待下一次按下。C 和 C++ 回调上下文应在订阅期间保持有效，包括节点退役与应用销毁期间。可在销毁上下文前先释放捕获，并传空回调取消订阅。

## 平台与测试

捕获状态按窗口保存，包含浮动 Dock 窗口。Windows 使用 `SetCapture` 与 `ReleaseCapture`，同一线程的原生窗口会按系统规则转移捕获。X11 使用 `XGrabPointer` 与 `XUngrabPointer`。托管宿主需要继续传入越界移动、抬起，丢失输入时发送 `UI_POINTER_CANCEL` 或 `ui_host_focus(app, 0)`。`UI_POINTER_CAPTURE_LOST` 只供订阅，不能作为宿主输入注入。

回归入口见 源码中的 `core/tests/pointer_capture.cpp`。`pointer_capture` 覆盖无窗口路由、替换与释放、跨窗口隔离、禁用、刷新移除和销毁。`pointer_capture_desktop` 在 Windows x64 上以 `--window` 检查原生捕获、负坐标、取消、失焦和跨窗口抢占。其他桌面后端尚未进行本轮实机验证。
