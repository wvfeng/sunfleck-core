#include <sunfleck/ui.hpp>
#include <cstdio>
#include <stdexcept>
#include <thread>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif

namespace {
#define CHECK(expr) do { if (!(expr)) throw std::runtime_error(#expr); } while (false)

void headless()
{
    sunfleck::App app(UI_SOFTWARE, true);
    const auto window = app.currentWindow();
    auto* handle = window.nativeHandle();
    void* native = handle;
    ui_window_state state{};
    CHECK(ui_window_get_state(handle, &state) == UI_ERROR_INVALID_ARGUMENT);
    state.struct_size = sizeof(state);
    state.version = 1;
    CHECK(ui_window_get_native_handle(nullptr, &native) == UI_ERROR_INVALID_ARGUMENT && !native);
    CHECK(ui_window_get_native_handle(handle, nullptr) == UI_ERROR_INVALID_ARGUMENT);
    CHECK(ui_window_get_native_handle(handle, &native) == UI_ERROR_UNSUPPORTED && !native);
    CHECK(ui_window_get_state(handle, &state) == UI_ERROR_UNSUPPORTED);
    CHECK(ui_window_set_state_handler(handle, nullptr, nullptr) == UI_ERROR_UNSUPPORTED);
    CHECK(ui_window_create_hidden(handle) == UI_ERROR_UNSUPPORTED);
    CHECK(ui_window_show(handle) == UI_ERROR_UNSUPPORTED);
    CHECK(ui_window_set_position(handle, 0, 0) == UI_ERROR_UNSUPPORTED);
    CHECK(ui_window_set_client_size(handle, 400, 300) == UI_ERROR_UNSUPPORTED);
    CHECK(ui_window_set_minimum_size(handle, 250, 150) == UI_ERROR_UNSUPPORTED);
    CHECK(ui_window_activate(handle) == UI_ERROR_UNSUPPORTED);
    CHECK(ui_window_set_display_state(handle, UI_WINDOW_MAXIMIZED) == UI_ERROR_UNSUPPORTED);
    ui_result status = UI_OK;
    std::thread worker([&] { status = ui_window_get_native_handle(handle, &native); });
    worker.join();
    CHECK(status == UI_ERROR_WRONG_THREAD && !native);
    app.loadFleck("<Window xmlns='urn:sunfleck:v1'><TextBox/></Window>");
    window.open();
    try {
        (void)window.nativeWindowHandle();
        CHECK(false);
    } catch (const sunfleck::Error& error) {
        CHECK(error.result() == UI_ERROR_UNSUPPORTED);
    }
    window.requestClose();
    CHECK(app.poll(0) == UI_EXITED);
}

#ifdef _WIN32
struct Observer {
    sunfleck::App& app;
    ui_window* window;
    unsigned created = 0, shown = 0, closed = 0;
    uint32_t flags = 0;
    bool valid = true;
    ui_window_state last{};

    static void observe(ui_window* sender, uint32_t changes, const ui_window_state* state, void* context)
    {
        auto& self = *static_cast<Observer*>(context);
        self.valid &= sender == self.window && self.app.currentWindow().nativeHandle() == sender &&
            changes && state && state->struct_size == sizeof(*state) && state->version == 1 &&
            ui_window_set_position(sender, 0, 0) == UI_ERROR_INVALID_STATE &&
            ui_app_poll(self.app.nativeHandle(), 0) == UI_ERROR_INVALID_STATE;
        if (!state) return;
        if (changes & UI_WINDOW_CREATED) {
            ++self.created;
            self.valid &= !state->visible && !self.shown;
        }
        if (changes & UI_WINDOW_FIRST_SHOWN) {
            ++self.shown;
            self.valid &= state->visible && self.created == 1;
        }
        if (changes & UI_WINDOW_CLOSED) {
            ++self.closed;
            self.valid &= !state->visible && !state->active;
        }
        self.last = *state;
        self.flags |= changes;
    }
};

void desktop()
{
    sunfleck::App app(UI_SOFTWARE);
    auto primary = app.currentWindow();
    auto other = app.createWindow();
    Observer first{app, primary.nativeHandle()}, second{app, other.nativeHandle()};
    primary.setStateHandler(Observer::observe, &first);
    other.setStateHandler(Observer::observe, &second);
    void* borrowed = nullptr;
    CHECK(ui_window_get_native_handle(primary.nativeHandle(), &borrowed) == UI_ERROR_INVALID_STATE && !borrowed);
    CHECK(ui_window_show(primary.nativeHandle()) == UI_ERROR_INVALID_STATE);
    CHECK(ui_window_set_minimum_size(primary.nativeHandle(), 0, 100) == UI_ERROR_INVALID_ARGUMENT);
    primary.setMinimumSize(200, 120);
    app.loadFleck("<Window xmlns='urn:sunfleck:v1' Width='480' Height='300'><TextBox/></Window>");
    primary.createHidden();
    const auto hwnd = static_cast<HWND>(primary.nativeWindowHandle());
    CHECK(hwnd && IsWindow(hwnd) && !IsWindowVisible(hwnd));
    CHECK(first.valid && first.created == 1 && !first.shown && !second.created);
    CHECK(ui_window_create_hidden(primary.nativeHandle()) == UI_ERROR_INVALID_STATE);
    CHECK(ui_window_activate(primary.nativeHandle()) == UI_ERROR_INVALID_STATE);
    CHECK(ui_window_set_client_size(primary.nativeHandle(), 0, 2) == UI_ERROR_INVALID_ARGUMENT);
    primary.setPosition(80, 76);
    primary.setClientSize(580, 360);
    auto state = primary.state();
    CHECK(!state.visible && state.x == 80 && state.y == 76 && state.client_width == 580 && state.client_height == 360);
    CHECK(state.dpi == GetDpiForWindow(hwnd) && first.last.client_width == 580);
    primary.setClientSize(80, 50);
    state = primary.state();
    CHECK(state.client_width >= static_cast<unsigned>(MulDiv(200, state.dpi, 96)) &&
          state.client_height >= static_cast<unsigned>(MulDiv(120, state.dpi, 96)));
    MINMAXINFO limits{};
    SendMessageW(hwnd, WM_GETMINMAXINFO, 0, reinterpret_cast<LPARAM>(&limits));
    CHECK(limits.ptMinTrackSize.x >= MulDiv(200, state.dpi, 96));
    primary.setMinimumSize(0, 0);
    primary.setClientSize(470, 280);
    primary.show();
    primary.show();
    CHECK(first.shown == 1 && primary.state().visible && IsWindowVisible(hwnd));
    other.withContext([&] { app.loadFleck("<Window xmlns='urn:sunfleck:v1'><Button/></Window>"); });
    other.open();
    CHECK(second.created == 1 && second.shown == 1 && other.nativeWindowHandle() != hwnd);
    other.activate();
    app.poll(0);
    CHECK(other.state().active && !primary.state().active);
    primary.activate();
    app.poll(0);
    CHECK(primary.state().active && !other.state().active && !second.last.active);
    primary.setDisplayState(UI_WINDOW_MAXIMIZED);
    CHECK(primary.state().display == UI_WINDOW_MAXIMIZED && IsZoomed(hwnd));
    primary.setDisplayState(UI_WINDOW_NORMAL);
    CHECK(primary.state().display == UI_WINDOW_NORMAL && !IsZoomed(hwnd));
    primary.setDisplayState(UI_WINDOW_MINIMIZED);
    CHECK(primary.state().display == UI_WINDOW_MINIMIZED && IsIconic(hwnd));
    primary.setDisplayState(UI_WINDOW_NORMAL);
    CHECK(primary.state().display == UI_WINDOW_NORMAL && first.shown == 1);
    CHECK((first.flags & UI_WINDOW_RESIZED) && (first.flags & UI_WINDOW_ACTIVATION_CHANGED) &&
          (first.flags & UI_WINDOW_DISPLAY_CHANGED) && (first.flags & UI_WINDOW_VISIBILITY_CHANGED));
    first.flags = 0;
    CHECK(SetWindowPos(hwnd, nullptr, 123, 124, 0, 0, SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOZORDER));
    app.poll(0);
    CHECK((first.flags & UI_WINDOW_MOVED) && first.last.x == primary.state().x && first.last.y == primary.state().y);
    primary.requestClose();
    CHECK(ui_window_get_native_handle(primary.nativeHandle(), &borrowed) == UI_ERROR_INVALID_STATE && !borrowed);
    CHECK(app.poll(0) != UI_EXITED && !IsWindow(hwnd) && first.closed == 1 && !second.closed);
    other.requestClose();
    CHECK(app.poll(0) == UI_EXITED && second.closed == 1 && first.closed == 1 && first.valid && second.valid);
}
#endif
}

int main(int argc, char** argv)
try {
    if (argc > 1 && std::string_view(argv[1]) == "--desktop") {
#ifdef _WIN32
        desktop();
#else
        return 77;
#endif
    } else {
        headless();
    }
    return 0;
} catch (const std::exception& error) {
    std::fprintf(stderr, "Window state test failed: %s\n", error.what());
    return 1;
}
