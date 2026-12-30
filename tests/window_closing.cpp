#include <sunfleck/ui.hpp>
#include <cstdio>
#include <stdexcept>
#include <thread>
#ifdef _WIN32
#include "../src/dock.h"
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif

namespace {
#define CHECK(expr) do { if (!(expr)) throw std::runtime_error(#expr); } while (false)

struct Confirmation {
    ui_app* app;
    ui_close_decision decision = UI_CLOSE_CANCEL;
    ui_close_reason reason = UI_CLOSE_PROGRAMMATIC;
    uint64_t request = 0;
    unsigned calls = 0;
    bool valid = true;

    static ui_close_decision handle(ui_window* window, ui_close_reason reason, uint64_t request, void* context)
    {
        auto& state = *static_cast<Confirmation*>(context);
        ++state.calls;
        ui_window* current = nullptr;
        state.valid &= request && request != state.request &&
            ui_app_get_current_window(state.app, &current) == UI_OK && current == window &&
            ui_window_complete_close(window, request, UI_CLOSE_ALLOW) == UI_ERROR_INVALID_STATE &&
            ui_window_set_closing_handler(window, nullptr, nullptr) == UI_ERROR_INVALID_STATE &&
            ui_app_poll(state.app, 0) == UI_ERROR_INVALID_STATE &&
            ui_window_request_close(window) == UI_OK && ui_app_request_close(state.app) == UI_OK;
        state.request = request;
        state.reason = reason;
        return state.decision;
    }
};

void headless()
{
    sunfleck::App app(UI_SOFTWARE, true);
    auto* raw = app.nativeHandle();
    auto primary = app.currentWindow();
    auto second = app.createWindow();
    Confirmation first{raw}, other{raw, UI_CLOSE_DEFER};
    primary.setClosingHandler(Confirmation::handle, &first);
    second.setClosingHandler(Confirmation::handle, &other);
    CHECK(ui_window_request_close(primary.nativeHandle()) == UI_ERROR_INVALID_STATE && !first.calls);
    CHECK(ui_window_set_closing_handler(nullptr, nullptr, nullptr) == UI_ERROR_INVALID_ARGUMENT);
    app.loadFleck("<Window xmlns='urn:sunfleck:v1'><TextBox Id='draft'/></Window>");
    second.withContext([&] {
        app.loadFleck("<Window xmlns='urn:sunfleck:v1'><TextBlock Text='Second'/></Window>");
    });
    app.openWindow();
    second.open();
    CHECK(ui_host_resize(raw, 480, 240, 96) == UI_OK);
    CHECK(ui_host_focus(raw, 1) == UI_OK);
    app.poll(0);
    auto editor = app.findFleckNode("draft");
    editor.focus();
    app.poll(0);
    ui_host_text_state edit{};
    edit.struct_size = sizeof(edit);
    edit.version = 1;
    CHECK(ui_host_text_read(raw, &edit) == UI_OK && edit.active);
    CHECK(ui_host_text_update(raw, edit.session, edit.revision, "1e-", 3, 1, 3, 0) == UI_OK);
    CHECK(ui_host_text_read(raw, &edit) == UI_OK && edit.active);
    const auto original = edit;
    app.requestClose();
    CHECK(first.calls == 1 && first.valid && first.reason == UI_CLOSE_PROGRAMMATIC);
    CHECK(app.poll(0) != UI_EXITED && editor.text() == "1e-");
    CHECK(ui_host_text_read(raw, &edit) == UI_OK && edit.active && edit.session == original.session &&
          edit.selection_start == original.selection_start && edit.selection_end == original.selection_end);

    first.decision = UI_CLOSE_DEFER;
    primary.requestClose();
    app.requestClose();
    second.requestClose();
    second.requestClose();
    CHECK(app.poll(0) != UI_EXITED && first.calls == 2 && other.calls == 1 && first.valid && other.valid);
    CHECK(ui_window_complete_close(second.nativeHandle(), first.request, UI_CLOSE_ALLOW) == UI_ERROR_INVALID_STATE);
    CHECK(ui_window_complete_close(primary.nativeHandle(), first.request, UI_CLOSE_DEFER) == UI_ERROR_INVALID_ARGUMENT);
    const auto stale = first.request;
    primary.completeClose(stale, UI_CLOSE_CANCEL);
    app.requestClose();
    CHECK(first.calls == 3 && first.request != stale);
    CHECK(ui_window_complete_close(primary.nativeHandle(), stale, UI_CLOSE_ALLOW) == UI_ERROR_INVALID_STATE);
    primary.setClosingHandler(nullptr);
    CHECK(ui_window_complete_close(primary.nativeHandle(), first.request, UI_CLOSE_ALLOW) == UI_ERROR_INVALID_STATE);

    ui_result thread_status = UI_OK;
    std::thread worker([&] {
        thread_status = ui_window_complete_close(second.nativeHandle(), other.request, UI_CLOSE_ALLOW);
        app.post([&] { second.completeClose(other.request, UI_CLOSE_ALLOW); });
    });
    worker.join();
    CHECK(thread_status == UI_ERROR_WRONG_THREAD);
    CHECK(app.poll(0) != UI_EXITED && editor.text() == "1e-");
    CHECK(ui_window_complete_close(second.nativeHandle(), other.request, UI_CLOSE_ALLOW) == UI_ERROR_INVALID_STATE);
    second.requestClose();
    CHECK(other.calls == 1 && app.poll(0) != UI_EXITED);
    primary.setClosingHandler(Confirmation::handle, &first);
    first.decision = UI_CLOSE_ALLOW;
    primary.requestClose();
    app.requestClose();
    CHECK(first.calls == 4 && first.valid && app.poll(0) == UI_EXITED);
    CHECK(app.poll(0) == UI_EXITED && first.calls == 4);
}

#ifdef _WIN32
void desktop()
{
    sunfleck::App app(UI_SOFTWARE);
    auto main = app.currentWindow();
    Confirmation state{app.nativeHandle()};
    main.setClosingHandler(Confirmation::handle, &state);
    const auto title = "Closing test " + std::to_string(GetCurrentProcessId());
    app.loadFleck("<Window xmlns='urn:sunfleck:v1' Title='" + title + "' Width='440' Height='300'>"
        "<DockHost Id='dock'><DockGroup><DockDocument Id='doc' Title='Draft'><TextBox Id='draft'/>"
        "</DockDocument></DockGroup></DockHost></Window>");
    app.openWindow();
    app.poll(0);
    const auto hwnd = FindWindowA("SunfleckPreview", title.c_str());
    CHECK(hwnd);
    SendMessageW(hwnd, WM_CLOSE, 0, 0);
    CHECK(state.valid && state.calls == 1 && state.reason == UI_CLOSE_SYSTEM);
    CHECK(app.poll(0) != UI_EXITED && IsWindow(hwnd));
    state.decision = UI_CLOSE_DEFER;
    RECT client{};
    CHECK(GetClientRect(hwnd, &client));
    const auto frame = docking::window_frame(dock_app_theme(app.nativeHandle()), client.right, GetDpiForWindow(hwnd));
    const auto point = MAKELPARAM((frame.close.left + frame.close.right) / 2, frame.height / 2);
    SendMessageW(hwnd, WM_LBUTTONDOWN, MK_LBUTTON, point);
    SendMessageW(hwnd, WM_LBUTTONUP, 0, point);
    CHECK(state.calls == 2 && state.reason == UI_CLOSE_CAPTION);
    SendMessageW(hwnd, WM_CLOSE, 0, 0);
    main.requestClose();
    CHECK(app.poll(0) != UI_EXITED && state.calls == 2 && IsWindow(hwnd));
    auto editor = app.findFleckNode("draft");
    editor.focus();
    SendMessageW(hwnd, WM_CHAR, 'a', 0);
    CHECK(editor.text() == "a");
    main.completeClose(state.request, UI_CLOSE_ALLOW);
    // The HWND is still live until Poll. A queued character or IME commit
    // must not mutate the final editor value after approval.
    SendMessageW(hwnd, WM_CHAR, 'b', 0);
    SendMessageW(hwnd, WM_IME_CHAR, 'c', 0);
    CHECK(editor.text() == "a");
    CHECK(app.poll(0) == UI_EXITED && !IsWindow(hwnd) && state.calls == 2);
}
#endif
}

int main(int argc, char**)
try {
#ifdef _WIN32
    if (argc > 1) desktop();
    else
#else
    (void)argc;
#endif
    headless();
    return 0;
} catch (const std::exception& error) {
    std::fprintf(stderr, "Closing test failed: %s\n", error.what());
    return 1;
}
