// Opt-in, visible Windows desktop benchmark. One fresh process per sample.
// Only public Sunfleck 1.2.x APIs. Instrument this thread's own window so the
// benchmark never has to poll the screen, send input, or use an SDK hook.
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <dwmapi.h>
#include <sunfleck/ui.hpp>
#include <chrono>
#include <iostream>
#include <stdexcept>
#include <string_view>

namespace {
using Clock = std::chrono::steady_clock;
constexpr std::string_view page = R"(<Window xmlns="urn:sunfleck:v1" Title="Sunfleck startup" Width="1280" Height="800">
    <StackPanel Padding="24" Spacing="12">
      <TextBlock Text="服务管理 / Services" FontSize="24" FontWeight="SemiBold"/>
      <StackPanel Orientation="Horizontal" Spacing="8">
        <Button Content="新建服务"/><Button Content="Start"/><Button Content="停止"/>
        <Button Content="刷新"/><Button Content="Export" IsEnabled="false"/><ToggleButton Text="固定" Value="true"/>
      </StackPanel>
      <ListView Height="210">
        <ListItem Text="网关服务 / Gateway"/>
        <ListItem Text="后台任务 / Worker"/>
        <ListItem Text="网络代理 / Proxy"/>
        <ListItem Text="日志存储 / Logs"/>
      </ListView>
      <TextBlock Text="详情 / Details" FontSize="18" FontWeight="SemiBold"/>
      <TextBlock Text="服务已启动，正在等待请求。"/>
      <TextBox PlaceholderText="服务名称" Width="343"/>
      <StackPanel Orientation="Horizontal" Spacing="8">
        <Button Content="查看日志"/><Button Content="Open configuration folder"/>
      </StackPanel>
      <Flex Width="300" Spacing="8"><Button Content="取消"/><Button Content="Save"/></Flex>
    </StackPanel>
</Window>)";

HWND target = nullptr;
WNDPROC original = nullptr;
Clock::time_point submitted{};
bool activated = false, flushed = false;

// ui_app_open_window uses SW_SHOW. In this one-window process, opt out of
// activation before ShowWindow runs, including when the launcher overrides it.
LRESULT CALLBACK no_activate(int code, WPARAM wparam, LPARAM lparam)
{
    if (code == HCBT_CREATEWND) {
        auto* create = reinterpret_cast<CBT_CREATEWNDW*>(lparam)->lpcs;
        if (!create->hwndParent && !(create->style & WS_CHILD) &&
            !IS_INTRESOURCE(create->lpszClass) && std::wstring_view(create->lpszClass) == L"SunfleckPreview") {
            target = reinterpret_cast<HWND>(wparam);
            create->dwExStyle |= WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW;
        }
    }
    if (code == HCBT_ACTIVATE && reinterpret_cast<HWND>(wparam) == target) return 1;
    return CallNextHookEx(nullptr,code,wparam,lparam);
}

struct LocalHook {
    HHOOK handle = SetWindowsHookExW(WH_CBT,no_activate,nullptr,GetCurrentThreadId());
    ~LocalHook() { if (handle) UnhookWindowsHookEx(handle); }
};

LRESULT CALLBACK observe_paint(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
    const bool first = message == WM_PAINT && submitted == Clock::time_point{} && GetUpdateRect(window,nullptr,FALSE);
    if (message == WM_ACTIVATE && LOWORD(wparam) != WA_INACTIVE) activated = true;
    const auto result = CallWindowProcW(original,window,message,wparam,lparam);
    if (first && submitted == Clock::time_point{}) {
        flushed = GdiFlush() != FALSE;
        submitted = Clock::now();
    }
    return result;
}

double ms(Clock::time_point start, Clock::time_point end)
{
    return std::chrono::duration<double,std::milli>(end-start).count();
}
}

int main(int argc, char** argv)
{
    try {
        if (argc != 2 || std::string_view(argv[1]) != "0") throw std::invalid_argument("Expected scenario 0");
        LocalHook hook;
        if (!hook.handle) throw std::runtime_error("Could not suppress activation on this UI thread");
        const auto start = Clock::now();
        sunfleck::App app(UI_SOFTWARE,false);
        app.setTheme(UI_BUILTIN_FLUENT_2);
        app.loadFleck(page);
        app.openWindow();
        if (!target || GetWindowThreadProcessId(target,nullptr) != GetCurrentThreadId())
            throw std::runtime_error("Could not identify this benchmark's own Sunfleck window");
        if (!IsWindowVisible(target)) ShowWindow(target,SW_SHOWNOACTIVATE);
        activated = GetForegroundWindow() == target || GetActiveWindow() == target;
        if (activated || !IsWindowVisible(target) || IsIconic(target))
            throw std::runtime_error("Expected a visible non-activating desktop window");
        // Sunfleck marks the window opened at the end of openWindow(). Its
        // first client DIB is rendered during the following message pump.
        original = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(target,GWLP_WNDPROC,
            reinterpret_cast<LONG_PTR>(observe_paint)));
        if (!original) throw std::runtime_error("Cannot observe WM_PAINT on this window");
        if (app.poll(0) == UI_EXITED || !flushed || activated)
            throw std::runtime_error("No confirmed first GDI frame in the opening poll");
        const auto polled = Clock::now();
        const auto result = DwmFlush();
        const auto composed = Clock::now();
        if (FAILED(result)) throw std::runtime_error("DwmFlush unavailable for this desktop");
        RECT client{};
        const auto previous = SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        const bool measured = GetClientRect(target,&client) != FALSE;
        const auto dpi = GetDpiForWindow(target);
        if (previous) SetThreadDpiAwarenessContext(previous);
        SetWindowLongPtrW(target,GWLP_WNDPROC,reinterpret_cast<LONG_PTR>(original));
        app.requestClose();
        app.poll(0);
        if (!measured || !dpi || client.right <= 0 || client.bottom <= 0)
            throw std::runtime_error("Unmeasurable client area");
        std::cout << "{\"scenario\":0,\"viewport\":[" << client.right << ',' << client.bottom
                  << "],\"dpi\":" << dpi << ",\"activated\":false,\"startupMs\":" << ms(start,submitted)
                  << ",\"pollMs\":" << ms(start,polled) << ",\"dwmFlushMs\":" << ms(start,composed)
                  << ",\"dwmWaitMs\":" << ms(polled,composed)
                  << ",\"method\":\"App to first WM_PAINT return and GdiFlush, then DwmFlush after poll. "
                     "Visible 1280x800 DIP software window. Excludes process load and physical scanout.\"}\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
