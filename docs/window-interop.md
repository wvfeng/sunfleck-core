# 原生窗口互操作与状态通知

适用范围为 Windows 桌面顶层窗口。以下新增接口在 headless、X11、macOS 和 Web 返回 `UI_ERROR_UNSUPPORTED`。普通的 `OpenWindow`、`Window.Open` 和 [窗口关闭确认](sdk.md#窗口关闭确认) 继续使用各自的平台实现。

## 原生子控件 NativeControlHost

先查询 `ui_app_get_native_control_backend`。Windows 桌面会话返回 `UI_NATIVE_CONTROL_WIN32_CHILD`，无窗口应用和其他平台返回 `UI_NATIVE_CONTROL_NONE`，后者挂接、查询子句柄和摘下均返回 `UI_ERROR_UNSUPPORTED`。

在 `CreateHidden` 或 `Open` 后，用该会话的 HWND 作父窗口，在同一 UI 线程创建带 `WS_CHILD` 的矩形子控件。选择树中的空 `Canvas`、`Border` 或 `Panel` 作为布局位置，指定尺寸。不要复用已有自定义区域的子窗口，也不要自行改变已挂接窗口的父级。

```cpp
if (sunfleck::NativeControlHost::getBackend(app) == UI_NATIVE_CONTROL_WIN32_CHILD) {
    auto parent = static_cast<HWND>(app.currentWindow().nativeWindowHandle());
    auto slot = app.findFleckNode("slot");
    auto edit = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | ES_AUTOHSCROLL,
                                0, 0, 1, 1, parent, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (edit) {
        try {
            sunfleck::NativeControlHost::attach(slot, edit, UI_NATIVE_CONTROL_OWNED);
        } catch (...) {
            DestroyWindow(edit);
            throw;
        }
    }
}
```

| 操作 | C | C++ 与 C# 的 `NativeControlHost` |
| --- | --- | --- |
| 查询后端 | `ui_app_get_native_control_backend` | `getBackend(app)` / `GetBackend(app)` |
| 挂接 | `ui_node_attach_native_control` | `attach(slot, handle)` / `Attach(slot, handle)` |
| 查询当前句柄 | `ui_node_get_native_control` | `getHandle(slot)` / `GetHandle(slot)` |
| 摘下 | `ui_node_detach_native_control` | `detach(slot)` / `Detach(slot)` |

- 默认借用。摘下时隐藏、清除宿主设置的裁剪区域并恢复原启用状态。父窗口关闭仍会销毁其 Win32 子窗口。显式选择 `UI_NATIVE_CONTROL_OWNED` 或 `NativeControlOwnership.Owned` 后，挂接成功才转移所有权。摘下、移除祖先、刷新替换节点会销毁已接管的控件，原子换父或复用同一节点则保留。重复摘下安全，外部销毁后句柄查询返回空。
- 在下一次布局同步像素位置、大小、滚动裁剪和可用状态。用节点焦点接口切换焦点，原生控件自行处理字符、输入法和控件内部导航。未请求保留 Tab 的直接子控件可通过 Tab 返回框架。
- 同窗矩形宿主受原生窗口层级限制。后绘制节点按可见矩形保守避让，模态框外的宿主隐藏。使用独立区域，避免重叠半透明内容、圆角裁剪、装饰层覆盖和浮动 Dock 跨窗迁移。旋转、镜像及倾斜时隐藏。WebView2、WinForms 等组件还需要应用管理其运行时及消息协议。

## 在首次显示前定位

先配置页面和标题，调用 `CreateHidden()` 建立隐藏的原生窗口。此时可以借用 HWND 作为系统对话框的所有者，或设置位置和尺寸。调用 `Show()` 首次显示。普通 `Open()` 会一次完成创建和显示。创建后不能重复创建，关闭后如需再次显示，请创建新的窗口会话。

```csharp
using Sunfleck;

using var app = new App(Renderer.Software);
app.LoadFleck("<Window xmlns='urn:sunfleck:v1'><TextBox/></Window>");
var window = app.CurrentWindow;
window.SetStateHandler((changes, state) =>
{
    if ((changes & WindowChange.FirstShown) != 0)
    {
        Console.WriteLine($"DPI {state.Dpi}, {state.ClientWidth} × {state.ClientHeight}");
    }
});
window.SetMinimumSize(320, 200);
window.CreateHidden();
window.SetPosition(100, 80);
window.SetClientSize(640, 400);
window.Show();
app.Run();
```

各语言均使用独立窗口对象操作，可通过 `ui_app_get_current_window`、`app.currentWindow()` 或 `app.CurrentWindow` 获取当前会话。操作均在应用所属 UI 线程执行。

| 目的 | C | C++ | C# |
|---|---|---|---|
| 分步创建和显示 | `ui_window_create_hidden`、`ui_window_show` | `createHidden()`、`show()` | `CreateHidden()`、`Show()` |
| 获取平台句柄 | `ui_window_get_native_handle` | `nativeWindowHandle()` | `NativeWindowHandle`、`GetNativeWindowHandle(out var handle)` |
| 查询和订阅 | `ui_window_get_state`、`ui_window_set_state_handler` | `state()`、`setStateHandler(...)` | `State`、`SetStateHandler(...)` |
| 定位及调整客户区 | `ui_window_set_position`、`ui_window_set_client_size` | `setPosition(x,y)`、`setClientSize(w,h)` | `SetPosition(x,y)`、`SetClientSize(w,h)` |
| 设置最小客户区 | `ui_window_set_minimum_size` | `setMinimumSize(w,h)` | `SetMinimumSize(w,h)` |
| 激活、最大化或恢复 | `ui_window_activate`、`ui_window_set_display_state` | `activate()`、`setDisplayState(...)` | `Activate()`、`SetDisplayState(...)` |

## 坐标、尺寸与所有权

- 位置是窗口**外框左上角**的屏幕物理像素坐标，可为负数。客户区大小以物理像素为单位，不含系统边框和标题栏。最小客户区使用 DIP，按所在显示器的 DPI 换算。`(0,0)` 清除应用指定的最小值，系统和 Dock 自身的最小尺寸仍生效。
- 普通状态可定位、调整大小。最大化或最小化后应先用 `UI_WINDOW_NORMAL` / `WindowDisplayState.Normal` 恢复。另两种状态为 `UI_WINDOW_MAXIMIZED`、`UI_WINDOW_MINIMIZED`。激活和修改显示状态需先显示窗口。激活针对应用 UI 线程内的窗口，不保证抢占其他进程的前台焦点。
- 句柄从创建成功起可用，确认允许关闭后失效。取消或延迟关闭不使其失效。请勿自行销毁、接管消息循环或跨线程保存并使用 HWND。C++ 的 `nativeHandle()` 仍返回框架的 `ui_window*` 会话。C 在不可用时将输出句柄清零。创建前及同意关闭后返回 `UI_ERROR_INVALID_STATE`，不支持原生互操作的平台返回 `UI_ERROR_UNSUPPORTED`。C# 的 `GetNativeWindowHandle` 可直接检查对应的 `Result`。

## 通知时序

C 将 `ui_window_state.struct_size` 初始化为结构大小，`version` 设为 1，再调用 `ui_window_get_state(window, &state)`。C 和 C++ 的处理函数签名为 `void handler(ui_window* window, uint32_t changes, const ui_window_state* state, void* context)`。状态指针只在本次回调内有效。调用方负责保证上下文在注册期间有效。可传入空处理函数取消订阅。

在创建前注册可依次观察 `Created` 和 `FirstShown`。首次显示只通知一次。移动、客户区大小、DPI、可见性、激活及显示状态变化使用可组合的位标记。通过 SDK 发起的变更在操作完成后同步通知，操作系统引起的变化在轮询时合并，以最终快照为准。回调中可读状态，需要修改窗口时使用 `App.Post` 排队。不同窗口的状态和订阅分别保存。

正常关闭完成后发送一次 `Closed`，回调保留最近的尺寸和位置，可见与激活标记已清零。此时不再提供 HWND。直接销毁应用时不发送常规关闭事件。

## 回归入口

无窗口测试 `window_state` 验证错误分类和原有打开路径。Windows x64 交互测试 `window_state_desktop` 验证隐藏定位、客户区和最小尺寸、双窗口激活、外部移动、最大化、最小化、恢复及句柄撤销。运行安装版 C# 示例时设定环境变量 `SUNFLECK_WINDOW_TEST_DESKTOP=1` 可额外验证真实窗口。跨显示器 DPI 切换需在配有不同缩放比例的显示器上单独验证。
