# 独立模态窗口

用同一个 App 创建独立的 Window。打开前可以设置 Owner，框架拒绝跨应用、循环或打开后改动所有者。模态窗口会阻止所有者及其浮动 Dock 窗口接收输入，其他独立窗口继续工作。页内的 Dialog 仍由原有弹层机制处理。

```cpp
auto owner = app.currentWindow();
auto confirm = app.createWindow();
confirm.withContext([&] { app.loadFleck(confirmPage); });
confirm.beginDialog(owner);
// 在确认按钮的操作中调用 confirm.endDialog(true)。
// 继续轮询 App，关闭确认通过后读取 confirm.dialogResult()。
```

```csharp
var confirm = app.CreateWindow();
confirm.Owner = app.CurrentWindow;
confirm.WithContext(current => current.LoadFleck(confirmPage));
confirm.BeginDialog();
// 在取消操作中调用 confirm.EndDialog(false)。
// 下一帧起可用 confirm.DialogResult 判断结果，未关闭时为 null。
```

- `beginDialog` / `BeginDialog` 使用已有事件循环，适用于命令和异步交互。若需要在操作中创建窗口，请预先准备窗口会话，避免在 Poll 回调内修改会话集合。
- `showDialog(owner)` / `ShowDialog(owner)` 从事件循环外调用，驱动同一个 App 的 Poll 直到对话框关闭并返回布尔结果。不可在 Poll 或窗口回调中递归使用。
- 关闭按钮默认返回取消。关闭处理器可以取消或延迟 `EndDialog`，只有批准并完成关闭后结果才生效。嵌套对话框按顺序恢复直接所有者的输入和焦点。
- C 接口为 `ui_window_set_owner`、`ui_window_get_owner`、`ui_window_begin_dialog`、`ui_window_show_dialog`、`ui_window_end_dialog` 和 `ui_window_get_dialog_result`。无窗口模式可验证状态机。Web 沿用独立窗口创建限制。
