#include "multiline_editor.h"
#include <sunfleck/dock.hpp>
#include "../src/dock.h"
#include "../src/ui_tree.h"
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <thread>
#ifdef _WIN32
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <dwmapi.h>
#else
#include "x11_test_window.h"
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <dlfcn.h>
#endif

// The Win32 tests require an input desktop for real capture, focus and hit testing.
// Never switch desktops or move the user's cursor. Only a confirmed inactive
// desktop is a skip. A failed query must not mask a test failure.
static int desktop_status()
{
#ifdef _WIN32
    BOOL receiving_input = FALSE;
    if (!GetUserObjectInformationW(GetThreadDesktop(GetCurrentThreadId()), UOI_IO,
                                   &receiving_input, sizeof(receiving_input), nullptr)) {
        std::fprintf(stderr, "Cannot query input desktop (error %lu)\n", GetLastError());
        return 1;
    }
    if (!receiving_input) {
        std::fprintf(stderr, "Dock test skipped: thread desktop is not the input desktop (locked or switched).\n");
        return 77;
    }
#endif
    return 0;
}

#define CHECK(value) do { if (!(value)) { if (int status = desktop_status()) return status; \
    std::fprintf(stderr, "Dock desktop check failed at line %d: %s\n", __LINE__, #value); return 1; } } while (false)

namespace {
#ifdef _WIN32
using NativeWindow = HWND;

// Only instrument our own floating HWND, and only during the synthetic gesture.
struct CaptionTrace {
    HWND window;
    WNDPROC previous;
    static inline CaptionTrace* current = nullptr;
    struct Event { UINT message; HWND capture, foreground; LPARAM detail; };
    Event events[32]{};
    unsigned count = 0;
    bool passed = false;
    unsigned hover_messages = 0;
    explicit CaptionTrace(HWND hwnd) : window(hwnd), previous(reinterpret_cast<WNDPROC>(
        SetWindowLongPtrW(hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&dispatch)))) { current = this; }
    static LRESULT CALLBACK dispatch(HWND hwnd, UINT message, WPARAM w, LPARAM l)
    {
        auto& self = *current;
        switch (message) {
        case WM_NCLBUTTONDOWN: case WM_MOUSEMOVE: case WM_LBUTTONUP: case WM_CANCELMODE:
        case WM_CAPTURECHANGED: case WM_KILLFOCUS: case WM_ACTIVATE: case WM_KEYDOWN:
            self.events[self.count++ % 32] = {message, GetCapture(), GetForegroundWindow(), l};
        }
        // SetWindowPos can enqueue a hover at the physical cursor. It is not
        // part of this synthetic, left-button-held gesture. Keep capture loss,
        // cancellation, button releases and every actual drag event observable.
        if (message == WM_MOUSEMOVE && !(w & MK_LBUTTON)) {
            ++self.hover_messages;
            return 0;
        }
        return CallWindowProcW(self.previous, hwnd, message, w, l);
    }
    ~CaptionTrace() { detach(); }
    void detach()
    {
        if (!current) return;
        if (previous && IsWindow(window)) SetWindowLongPtrW(window, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(previous));
        current = nullptr;
        if (passed && !std::getenv("SUNFLECK_DOCK_TRACE")) return;
        for (unsigned i = count > 32 ? count - 32 : 0; i < count; ++i) {
            const auto& event = events[i % 32];
            std::fprintf(stderr, "Caption hwnd=%p msg=%04x capture=%p foreground=%p detail=%p\n",
                window, event.message, event.capture, event.foreground, reinterpret_cast<void*>(event.detail));
        }
    }
};
HWND named(const char* title, const char* window_class = "SunfleckPreview")
{
    HWND window = nullptr;
    while ((window = FindWindowExA(nullptr, window, window_class, title))) {
        if (GetWindowThreadProcessId(window, nullptr) == GetCurrentThreadId()) return window;
    }
    return nullptr;
}

// Native docking rejects covered targets. Probe the center zone before the move,
// while the floating HWND still exists. Never move a window owned by another app.
bool visible_drop(HWND main, const layout::Rect& target, POINT& point)
{
    const int width = target.right - target.left, height = target.bottom - target.top;
    for (int dy : {0, -1, 1}) {
        for (int dx : {0, -1, 1}) {
            point = {(target.left + target.right) / 2 + dx * width / 6,
                     (target.top + target.bottom) / 2 + dy * height / 6};
            if (!ClientToScreen(main, &point)) return false;
            const auto hit = WindowFromPoint(point);
            if (hit == main || IsChild(main, hit)) return true;
        }
    }
    std::fprintf(stderr, "No visible drop point: main=%p hit=%p foreground=%p capture=%p\n",
                 main, WindowFromPoint(point), GetForegroundWindow(), GetCapture());
    return false;
}
void close_window(NativeWindow window) { SendMessageW(window, WM_CLOSE, 0, 0); }
void click_editor(NativeWindow window)
{
    SetFocus(window);
    const int scale = static_cast<int>(GetDpiForWindow(window));
    const LPARAM point = MAKELPARAM(30 * scale / 96, 110 * scale / 96);
    SendMessageW(window, WM_LBUTTONDOWN, MK_LBUTTON, point); SendMessageW(window, WM_LBUTTONUP, 0, point);
    SendMessageW(window, WM_CHAR, L'Z', 0);
    SendMessageW(window, WM_IME_STARTCOMPOSITION, 0, 0);
    SendMessageW(window, WM_IME_CHAR, 0x4e2d, 0);
    SendMessageW(window, WM_IME_ENDCOMPOSITION, 0, 0);
}
void pointer(NativeWindow window, ui_pointer_action action, int x, int y)
{
    const UINT message = action == UI_POINTER_DOWN ? WM_LBUTTONDOWN : action == UI_POINTER_MOVE ? WM_MOUSEMOVE : action == UI_POINTER_UP ? WM_LBUTTONUP : WM_CANCELMODE;
    SendMessageW(window, message, action == UI_POINTER_UP ? 0 : MK_LBUTTON, MAKELPARAM(x, y));
}
bool exists(NativeWindow window) { return IsWindow(window) != 0; }
bool above(NativeWindow first, NativeWindow second)
{
    for (auto window = GetTopWindow(nullptr); window; window = GetWindow(window, GW_HWNDNEXT)) {
        if (window == first) { return true; }
        if (window == second) { return false; }
    }
    return false;
}
#else
Display* driver = nullptr;
void* xtst = nullptr;
using NativeWindow = Window;
Window named(const char* title)
{
    return x11_test::find_window(driver, title);
}
void close_window(NativeWindow window)
{
    XEvent event{}; event.xclient.type = ClientMessage; event.xclient.window = window;
    event.xclient.message_type = XInternAtom(driver, "WM_PROTOCOLS", False); event.xclient.format = 32;
    event.xclient.data.l[0] = static_cast<long>(XInternAtom(driver, "WM_DELETE_WINDOW", False));
    XSendEvent(driver, window, False, NoEventMask, &event); XSync(driver, False);
}
void pointer(NativeWindow window, ui_pointer_action action, int x, int y)
{
    XEvent event{};
    if (action == UI_POINTER_MOVE) {
        event.xmotion.type = MotionNotify; event.xmotion.window = window; event.xmotion.x = x; event.xmotion.y = y;
        XSendEvent(driver, window, False, PointerMotionMask, &event);
    } else {
        event.xbutton.type = action == UI_POINTER_DOWN ? ButtonPress : ButtonRelease;
        event.xbutton.window = window; event.xbutton.button = Button1; event.xbutton.x = x; event.xbutton.y = y;
        XSendEvent(driver, window, False, action == UI_POINTER_DOWN ? ButtonPressMask : ButtonReleaseMask, &event);
    }
    XFlush(driver);
}
void click_editor(NativeWindow window)
{
    XSetInputFocus(driver, window, RevertToParent, CurrentTime);
    pointer(window, UI_POINTER_DOWN, 30, 110); pointer(window, UI_POINTER_UP, 30, 110);
    XEvent event{}; event.xkey.type = KeyPress; event.xkey.window = window; event.xkey.display = driver;
    event.xkey.root = DefaultRootWindow(driver); event.xkey.keycode = XKeysymToKeycode(driver, XK_Z); event.xkey.state = ShiftMask;
    XSendEvent(driver, window, False, KeyPressMask, &event); XFlush(driver);
}
bool exists(NativeWindow window)
{
    return x11_test::find_window(driver, nullptr, window) != 0;
}
#endif
}

int main(int argc, char** argv)
{
#ifndef SUNFLECK_DOCK_GPU
#define SUNFLECK_DOCK_GPU UI_AUTO
#endif
    const ui_renderer renderer = argc > 1 && std::strcmp(argv[1], "gles3") == 0 ? UI_GLES3 :
        argc > 1 && std::strcmp(argv[1], "gpu") == 0 ? SUNFLECK_DOCK_GPU : UI_SOFTWARE;
#ifndef _WIN32
    // This test asserts literal editor input while exercising native Dock moves.
    if (setenv("XMODIFIERS", "@im=none", 1) != 0) { return 1; }
    driver = XOpenDisplay(nullptr); CHECK(driver);
#endif
    if (int status = desktop_status()) return status;
    try {
        sunfleck::App app(renderer);
        app.setWindowOptions("Dock desktop test", 900, 640);
        auto host = app.createNode(UI_DOCK_HOST); app.setRoot(host); sunfleck::Dock dock(host);
        auto content = make_multiline_editor(app); auto source = app.createTextSource("Before");
        sunfleck::detail::check(ui_node_bind_text(content.nativeHandle(), source.nativeHandle(), UI_BIND_TWO_WAY));
        auto editor = dock.add("editor", "Editor", content);
        auto peer = dock.add("peer", "Peer", make_multiline_editor(app));
        auto tool = dock.add("tool", "Tool", make_multiline_editor(app), UI_DOCK_TOOL_KIND);
        app.openWindow();
        const auto pump = [&] { for (unsigned i = 0; i < 12; ++i) { (void)app.poll(5); } };
        pump(); const auto main = named("Dock desktop test"); CHECK(main);
#ifdef _WIN32
        {
            const auto original_layout = dock.save();
            tool.move(&editor, UI_DOCK_POSITION_LEFT);
            pump();
            const auto& hits = dock.nativeHandle()->views.at(0).hits;
            const auto divider = std::find_if(hits.begin(), hits.end(), [](const auto& hit) {
                return hit.part == UI_DOCK_PART_SPLITTER;
            });
            CHECK(divider != hits.end());
            const int x = (divider->bounds.left + divider->bounds.right) / 2;
            const int y = (divider->bounds.top + divider->bounds.bottom) / 2;
            const auto layout_before_pick = dock.save();
            app.setDebugPicking(true);
            pointer(main, UI_POINTER_MOVE, x, y);
            pointer(main, UI_POINTER_DOWN, x, y);
            pointer(main, UI_POINTER_UP, x, y);
            pump();
            CHECK(app.debugSnapshot().find("\"selection\":\"" + std::to_string(host.debugId()) + "\"") != std::string::npos);
            CHECK(dock.save() == layout_before_pick);
            dock.restore(original_layout);
            pump();
        }
        // Exercise ordinary stacking; making the main window topmost would mask
        // the owned-window bug and change the floating window's stacking band.
        SetWindowPos(main, HWND_TOP, 16, 16, 0, 0, SWP_NOSIZE);
        const auto hit_at = [&](int x, int y) {
            POINT point{x, y}; ClientToScreen(main, &point);
            return SendMessageW(main, WM_NCHITTEST, 0, MAKELPARAM(point.x, point.y));
        };
        RECT client{}, outer{}; CHECK(GetClientRect(main, &client)); CHECK(GetWindowRect(main, &outer));
        CHECK(client.right == outer.right - outer.left && client.bottom == outer.bottom - outer.top);
        UINT thickness{};
        const bool native_border = SUCCEEDED(DwmGetWindowAttribute(main, 37, &thickness, sizeof(thickness))); // DWMWA_VISIBLE_FRAME_BORDER_THICKNESS
        const auto frame = docking::window_frame(dock_app_theme(app.nativeHandle()), client.right, GetDpiForWindow(main), native_border);
        CHECK(hit_at(100, frame.height / 2) == HTCAPTION); CHECK(hit_at(1, 1) == HTTOPLEFT);
        CHECK(hit_at((frame.close.left + frame.close.right) / 2, frame.height / 2) == HTCLIENT);
        const int mx = (frame.maximize.left + frame.maximize.right) / 2, my = frame.height / 2;
        pointer(main, UI_POINTER_DOWN, mx, my); pointer(main, UI_POINTER_UP, mx, my); pump(); CHECK(IsZoomed(main));
        RECT maximized_client{}; CHECK(GetClientRect(main, &maximized_client));
        // With no resize grip or client-side outline, the top row belongs to the caption.
        if (native_border) { CHECK(hit_at(100, 0) == HTCAPTION); }
        const auto maximized_frame = docking::window_frame(dock_app_theme(app.nativeHandle()), maximized_client.right, GetDpiForWindow(main), native_border);
        const int rx = (maximized_frame.maximize.left + maximized_frame.maximize.right) / 2;
        pointer(main, UI_POINTER_DOWN, rx, my); pointer(main, UI_POINTER_UP, rx, my); pump(); CHECK(!IsZoomed(main));
        CHECK(GetWindowRect(main, &outer)); CHECK(outer.right - outer.left == client.right && outer.bottom - outer.top == client.bottom);
#else
        // The WM is asked to omit native decorations; controls stay in the themed client surface.
        Atom actual = 0; int format = 0; unsigned long count = 0, remaining = 0; unsigned char* decorations = nullptr;
        const auto motif = XInternAtom(driver, "_MOTIF_WM_HINTS", False);
        CHECK(XGetWindowProperty(driver, main, motif, 0, 5, False, motif, &actual, &format, &count, &remaining, &decorations) == Success);
        CHECK(format == 32 && count == 5); CHECK(reinterpret_cast<unsigned long*>(decorations)[2] == 0); XFree(decorations);
        XWindowAttributes before_max{}; CHECK(XGetWindowAttributes(driver, main, &before_max));
        auto frame = docking::window_frame(dock_app_theme(app.nativeHandle()), before_max.width, 96);
        pointer(main, UI_POINTER_DOWN, (frame.maximize.left + frame.maximize.right) / 2, frame.height / 2);
        pointer(main, UI_POINTER_UP, (frame.maximize.left + frame.maximize.right) / 2, frame.height / 2); pump();
        XWindowAttributes after_max{}; CHECK(XGetWindowAttributes(driver, main, &after_max)); CHECK(after_max.width > before_max.width);
        frame = docking::window_frame(dock_app_theme(app.nativeHandle()), after_max.width, 96);
        pointer(main, UI_POINTER_DOWN, (frame.maximize.left + frame.maximize.right) / 2, frame.height / 2);
        pointer(main, UI_POINTER_UP, (frame.maximize.left + frame.maximize.right) / 2, frame.height / 2); pump();
        CHECK(XGetWindowAttributes(driver, main, &after_max)); CHECK(before_max.width == after_max.width && before_max.height == after_max.height);
#endif
        editor.floatWindow({180, 160, 420, 320}); pump();
        const auto floating = named("Sunfleck Dock"); CHECK(floating); CHECK(exists(floating));
#ifdef _WIN32
        CHECK(!GetWindow(floating, GW_OWNER));
        CHECK(!(GetWindowLongPtrW(floating, GWL_EXSTYLE) & WS_EX_TOPMOST));
        CHECK(BringWindowToTop(main)); pump(); CHECK(above(main, floating));
        CHECK(BringWindowToTop(floating)); pump(); CHECK(above(floating, main));
        {
            // An unrelated top-level window can also cover the floating editor.
            struct Probe { HWND window; ~Probe() { if (window) { DestroyWindow(window); } } } probe{
                CreateWindowExW(0, L"STATIC", L"Dock stacking probe", WS_OVERLAPPEDWINDOW,
                    180, 160, 420, 320, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr)};
            CHECK(probe.window); ShowWindow(probe.window, SW_SHOW);
            CHECK(BringWindowToTop(probe.window)); pump(); CHECK(above(probe.window, floating));
        }
        CHECK(BringWindowToTop(floating)); pump();
        RECT floating_client{}; CHECK(GetClientRect(floating, &floating_client));
        const auto area = dock.nativeHandle()->views.at(dock.windows().front()).area;
        const int padding = MulDiv(4, GetDpiForWindow(floating), 96);
        CHECK(area.left == padding && area.right == floating_client.right - padding);
        CHECK(area.bottom == floating_client.bottom - padding);
        CHECK(area.top == docking::window_frame(dock_app_theme(app.nativeHandle()), floating_client.right, GetDpiForWindow(floating)).height + padding);
        app.setDebugPicking(true);
        pump();
        const auto pick_bounds = content.nativeHandle()->visible;
        CHECK(pick_bounds.right > pick_bounds.left && pick_bounds.bottom > pick_bounds.top);
        const int pick_x = (pick_bounds.left + pick_bounds.right) / 2;
        const int pick_y = (pick_bounds.top + pick_bounds.bottom) / 2;
        pointer(floating, UI_POINTER_MOVE, pick_x, pick_y);
        pump();
        pointer(floating, UI_POINTER_DOWN, pick_x, pick_y);
        pointer(floating, UI_POINTER_UP, pick_x, pick_y);
        pump();
        CHECK(app.debugSnapshot().find("\"selection\":\"" + std::to_string(content.debugId()) + "\"") != std::string::npos);
        CHECK(app.debugSnapshot().find("\"picking\":false") != std::string::npos);
        CHECK(app.debugSnapshot().find("\"object\":\"" + std::to_string(content.debugId()) +
            "\",\"window\":" + std::to_string(dock.windows().front())) != std::string::npos);
        CHECK(content.text() == "Before");
        const auto& hits = dock.nativeHandle()->views.at(dock.windows().front()).hits;
        const auto title = std::find_if(hits.begin(), hits.end(), [](const auto& hit) {
            return hit.part == UI_DOCK_PART_TITLE && hit.item == "editor";
        });
        CHECK(title != hits.end());
        const int title_x = title->bounds.left + 8, title_y = (title->bounds.top + title->bounds.bottom) / 2;
        app.setDebugPicking(true);
        pump();
        pointer(floating, UI_POINTER_UP, title_x, title_y);
        CHECK(app.debugSnapshot().find("\"selection\":\"" + std::to_string(content.debugId()) + "\"") != std::string::npos);
#else
        Window transient = 0; CHECK(!XGetTransientForHint(driver, floating, &transient));
        auto* hints = XGetWMHints(driver, floating); CHECK(hints);
        const bool grouped = (hints->flags & WindowGroupHint) && hints->window_group == main;
        XFree(hints); CHECK(grouped);
#endif
        click_editor(floating); pump(); CHECK(content.text().find('Z') != std::string::npos);
#ifdef _WIN32
        CHECK(content.text().find("\xe4\xb8\xad") != std::string::npos);
        POINT caret{}; CHECK(GetCaretPos(&caret));
        const auto editor_bounds = content.nativeHandle()->visible;
        CHECK(caret.x >= editor_bounds.left && caret.x < editor_bounds.right && caret.y >= editor_bounds.top && caret.y < editor_bounds.bottom);
#endif
        source.set("Changed through binding"); pump(); CHECK(content.text() == "Changed through binding");
        const auto window_id = dock.windows().front();
        const auto view = dock.nativeHandle()->views.at(window_id);
        const auto tab = std::find_if(view.hits.begin(), view.hits.end(), [](const auto& hit) { return hit.part == UI_DOCK_PART_TAB; }); CHECK(tab != view.hits.end());
        // Exercise native drag capture and a return to the primary window.
        const auto saved = dock.save();
        pointer(floating, UI_POINTER_DOWN, tab->bounds.left + 8, tab->bounds.top + 8);
#ifdef _WIN32
        pointer(floating, UI_POINTER_MOVE, -50, -50); pointer(floating, UI_POINTER_CANCEL, -50, -50); pump(); CHECK(dock.save() == saved);
        pointer(floating, UI_POINTER_DOWN, tab->bounds.left + 8, tab->bounds.top + 8);
#endif
        const auto target = dock.nativeHandle()->views.at(0).groups.at(docking::group_of(dock.nativeHandle()->layout, "peer"));
        int x = (target.left + target.right) / 2, y = (target.top + target.bottom) / 2;
#ifdef _WIN32
        CHECK(SetWindowPos(main, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE));
        POINT point{};
        CHECK(visible_drop(main, target, point));
        CHECK(GetCapture() == floating);
        const auto hit_window = WindowFromPoint(point);
        const auto captured = GetCapture();
        RECT main_rect{}, float_rect{};
        CHECK(GetWindowRect(main, &main_rect)); CHECK(GetWindowRect(floating, &float_rect));
        CHECK(ScreenToClient(floating, &point)); x = point.x; y = point.y;
#else
        Window child = 0; XTranslateCoordinates(driver, main, floating, x, y, &x, &y, &child);
#endif
        pointer(floating, UI_POINTER_MOVE, x, y);
        const auto drag_diagnostic = dock.nativeHandle()->drag;
        pointer(floating, UI_POINTER_UP, x, y); pump();
        if (editor.state() != UI_DOCK_DOCKED) {
            std::fprintf(stderr, "Drag source=(%d,%d), active=%u prepared=%u target_window=%u group=%u target=%s preview=(%d,%d,%d,%d)\n",
                x, y, drag_diagnostic.active, drag_diagnostic.prepared, drag_diagnostic.target_window, drag_diagnostic.group, drag_diagnostic.target.c_str(),
                drag_diagnostic.preview.left, drag_diagnostic.preview.top, drag_diagnostic.preview.right, drag_diagnostic.preview.bottom);
#ifdef _WIN32
            std::fprintf(stderr, "WindowFromPoint=%p main=%p float=%p\n", hit_window, main, floating);
            std::fprintf(stderr, "Main=(%ld,%ld,%ld,%ld), Float=(%ld,%ld,%ld,%ld), captured=%p\n", main_rect.left, main_rect.top, main_rect.right, main_rect.bottom,
                float_rect.left, float_rect.top, float_rect.right, float_rect.bottom, captured);
#endif
        }
        CHECK(editor.state() == UI_DOCK_DOCKED); CHECK(content.text() == "Changed through binding");
#ifdef _WIN32
        // The moving editor keeps focus; an IME commit reaches it without another click.
        SendMessageW(main, WM_IME_CHAR, 0x4e2d, 0); pump();
        CHECK(content.text().find("\xe4\xb8\xad") != std::string::npos);
        // Drag the operating system caption while the floating window covers the target.
        editor.floatWindow({180, 160, 420, 320}); pump();
        const auto caption_window = named("Sunfleck Dock"); CHECK(caption_window);
        RECT floating_rect{}; CHECK(GetWindowRect(caption_window, &floating_rect));
        CaptionTrace trace(caption_window); CHECK(trace.previous);
        const auto begin_caption = [&] {
            SendMessageW(caption_window, WM_NCLBUTTONDOWN, HTCAPTION, MAKELPARAM(floating_rect.left + 100, floating_rect.top + 12));
        };
        begin_caption();
        CHECK(GetCapture() == caption_window && dock.nativeHandle()->drag.window_move);
        SetCapture(main); // A lost capture cancels even if there is no button-up.
        CHECK(GetCapture() == main && !dock.nativeHandle()->drag.window_move);
        ReleaseCapture();
        begin_caption();
        CHECK(GetCapture() == caption_window && dock.nativeHandle()->drag.window_move);
        const auto destination = dock.nativeHandle()->views.at(0).groups.at(docking::group_of(dock.nativeHandle()->layout, "peer"));
        const auto move_to = [&](int main_x, int main_y) {
            POINT position{main_x, main_y}; ClientToScreen(main, &position); ScreenToClient(caption_window, &position);
            pointer(caption_window, UI_POINTER_MOVE, position.x, position.y);
        };
        move_to((destination.left + destination.right) / 2, (destination.top + destination.bottom) / 2);
        // Overlay synchronization runs at the end of poll. A second SendMessage
        // alone can restore the target but cannot recreate a dismissed overlay.
        CHECK(PostMessageW(caption_window, WM_MOUSEMOVE, 0, MAKELPARAM(-800, -800)));
        (void)app.poll(0);
        CHECK(trace.hover_messages > 0);
        if (dock.nativeHandle()->drag.target_window != 0 || !dock.nativeHandle()->drag.window_move ||
            !dock.nativeHandle()->drag.allowed || !IsWindowVisible(named(nullptr, "SunfleckDockOverlay"))) {
            POINT probe{(destination.left + destination.right) / 2, (destination.top + destination.bottom) / 2};
            ClientToScreen(main, &probe);
            const auto& drag = dock.nativeHandle()->drag;
            std::fprintf(stderr, "Caption drag active=%u prepared=%u window_move=%u allowed=%u target=%u source=%p main=%p hit=%p capture=%p probe=(%ld,%ld)\n",
                drag.active, drag.prepared, drag.window_move, drag.allowed, drag.target_window, caption_window, main, WindowFromPoint(probe), GetCapture(), probe.x, probe.y);
        }
        CHECK(dock.nativeHandle()->drag.target_window == 0);
        CHECK(dock.nativeHandle()->drag.window_move); CHECK(dock.nativeHandle()->drag.allowed);
        CHECK(GetCapture() == caption_window);
        const auto overlay = named(nullptr, "SunfleckDockOverlay"); CHECK(overlay); CHECK(IsWindowVisible(overlay));
        const auto directions = dock.nativeHandle()->views.at(0).targets; CHECK(directions.size() == 5);
        for (const auto& direction : directions) {
            // SendMessage updates the hit synchronously. Pumping first can
            // dispatch real cursor motion caused by moving the captured window.
            move_to((direction.bounds.left + direction.bounds.right) / 2, (direction.bounds.top + direction.bounds.bottom) / 2);
            const auto& drag = dock.nativeHandle()->drag;
            if (!drag.allowed || drag.position != direction.position || drag.target_window != 0) {
                std::fprintf(stderr, "Dock indicator expected=%d actual=%d allowed=%u target_window=%u group=%u source=%s target=%s dpi=%u bounds=(%d,%d,%d,%d)\n",
                    direction.position, drag.position, drag.allowed, drag.target_window, drag.group,
                    drag.source.item.c_str(), drag.target.c_str(), GetDpiForWindow(main),
                    direction.bounds.left, direction.bounds.top, direction.bounds.right, direction.bounds.bottom);
            }
            CHECK(drag.target_window == 0);
            CHECK(dock.nativeHandle()->drag.position == direction.position); CHECK(dock.nativeHandle()->drag.allowed);
        }
        move_to((destination.left + destination.right) / 2, (destination.top + destination.bottom) / 2);
        trace.passed = true;
        trace.detach();
        pointer(caption_window, UI_POINTER_UP, 100, -12); pump();
        CHECK(editor.state() == UI_DOCK_DOCKED); CHECK(!IsWindow(caption_window)); CHECK(!IsWindow(overlay));
        editor.floatWindow({180, 160, 420, 320}); pump();
        const auto cancelled_window = named("Sunfleck Dock"); CHECK(cancelled_window);
        RECT before_cancel{}; CHECK(GetWindowRect(cancelled_window, &before_cancel));
        SendMessageW(cancelled_window, WM_NCLBUTTONDOWN, HTCAPTION, MAKELPARAM(before_cancel.left + 100, before_cancel.top + 12));
        // Keep synthetic move and Escape together. Pumping a captured moving
        // window here can interleave unrelated OS cursor and focus messages.
        CHECK(GetCapture() == cancelled_window && GetFocus() == cancelled_window);
        pointer(cancelled_window, UI_POINTER_MOVE, 240, 120);
        const auto cancel_focus = GetFocus();
        const auto cancel_capture = GetCapture();
        RECT moved{}; CHECK(GetWindowRect(cancelled_window, &moved));
        CHECK(moved.left != before_cancel.left || moved.top != before_cancel.top);
        SendMessageW(cancelled_window, WM_KEYUP, VK_ESCAPE, 0); pump();
        RECT after_cancel{}; CHECK(GetWindowRect(cancelled_window, &after_cancel));
        if (before_cancel.left != after_cancel.left || before_cancel.top != after_cancel.top) {
            std::fprintf(stderr, "Cancel window=%p focus=%p capture=%p before=(%ld,%ld) moved=(%ld,%ld) after=(%ld,%ld) prepared=%d\n",
                cancelled_window, cancel_focus, cancel_capture, before_cancel.left, before_cancel.top, moved.left, moved.top,
                after_cancel.left, after_cancel.top, dock.nativeHandle()->drag.prepared);
        }
        CHECK(before_cancel.left == after_cancel.left && before_cancel.top == after_cancel.top);
        CHECK(editor.state() == UI_DOCK_FLOATING); CHECK(!dock.nativeHandle()->drag.prepared); CHECK(GetCapture() != cancelled_window);
        editor.move(&peer); pump();
#else
        // Simulate WM caption moves under Xvfb: a held server button and native ConfigureNotify.
        xtst = dlopen("libXtst.so.6", RTLD_NOW); CHECK(xtst);
        using FakeButton = int (*)(Display*, unsigned, Bool, unsigned long);
        using FakeMotion = int (*)(Display*, int, int, int, unsigned long);
        const auto button = reinterpret_cast<FakeButton>(dlsym(xtst, "XTestFakeButtonEvent")); CHECK(button);
        const auto key = reinterpret_cast<FakeButton>(dlsym(xtst, "XTestFakeKeyEvent")); CHECK(key);
        const auto motion = reinterpret_cast<FakeMotion>(dlsym(xtst, "XTestFakeMotionEvent")); CHECK(motion);
        editor.floatWindow({180, 160, 420, 320}); pump();
        const auto caption_window = named("Sunfleck Dock"); CHECK(caption_window);
        const auto destination = dock.nativeHandle()->views.at(0).groups.at(docking::group_of(dock.nativeHandle()->layout, "peer"));
        const auto move_to = [&](Window window, int main_x, int main_y) {
            Window child = 0; int sx = 0, sy = 0;
            XTranslateCoordinates(driver, main, DefaultRootWindow(driver), main_x, main_y, &sx, &sy, &child);
            XWarpPointer(driver, None, DefaultRootWindow(driver), 0, 0, 0, 0, sx, sy);
            XMoveWindow(driver, window, sx - 100, sy + 12); XSync(driver, False);
        };
        const auto press_in_main = [&] {
            Window child = 0; int sx = 0, sy = 0;
            XTranslateCoordinates(driver, main, DefaultRootWindow(driver),
                destination.left + 40, destination.top + 40, &sx, &sy, &child);
            motion(driver, DefaultScreen(driver), sx, sy, CurrentTime);
            XSync(driver, False);
            return button(driver, Button1, True, CurrentTime) != 0;
        };
        CHECK(press_in_main());
        move_to(caption_window, (destination.left + destination.right) / 2, (destination.top + destination.bottom) / 2); pump();
        CHECK(dock.nativeHandle()->drag.window_move); CHECK(dock.nativeHandle()->drag.target_window == 0); CHECK(dock.nativeHandle()->drag.allowed);
        const auto overlay = named("Sunfleck Dock Preview"); CHECK(overlay);
        const auto directions = dock.nativeHandle()->views.at(0).targets; CHECK(directions.size() == 5);
        for (const auto& direction : directions) {
            move_to(caption_window, (direction.bounds.left + direction.bounds.right) / 2, (direction.bounds.top + direction.bounds.bottom) / 2); pump();
            CHECK(dock.nativeHandle()->drag.position == direction.position); CHECK(dock.nativeHandle()->drag.allowed);
        }
        move_to(caption_window, (destination.left + destination.right) / 2, (destination.top + destination.bottom) / 2); pump();
        CHECK(button(driver, Button1, False, CurrentTime)); XSync(driver, False); pump();
        CHECK(editor.state() == UI_DOCK_DOCKED); CHECK(!exists(caption_window)); CHECK(!exists(overlay));
        editor.floatWindow({180, 160, 420, 320}); pump();
        const auto cancelled_window = named("Sunfleck Dock"); CHECK(cancelled_window);
        XWindowAttributes before_cancel{}; CHECK(XGetWindowAttributes(driver, cancelled_window, &before_cancel));
        CHECK(press_in_main());
        move_to(cancelled_window, destination.left + 40, destination.top + 40); pump();
        // A WM can own the keyboard grab, so cancellation also observes server key state.
        CHECK(key(driver, XKeysymToKeycode(driver, XK_Escape), True, CurrentTime)); XSync(driver, False); pump();
        XWindowAttributes after_cancel{}; CHECK(XGetWindowAttributes(driver, cancelled_window, &after_cancel));
        CHECK(before_cancel.x == after_cancel.x && before_cancel.y == after_cancel.y);
        CHECK(editor.state() == UI_DOCK_FLOATING); CHECK(!dock.nativeHandle()->drag.prepared);
        CHECK(!named("Sunfleck Dock Preview"));
        CHECK(key(driver, XKeysymToKeycode(driver, XK_Escape), False, CurrentTime));
        CHECK(button(driver, Button1, False, CurrentTime)); XSync(driver, False); pump();
        editor.move(&peer); pump();
        // Press the self-drawn caption in the client area and let the fallback move it.
        editor.floatWindow({180, 160, 420, 320}); pump();
        const auto custom_window = named("Sunfleck Dock"); CHECK(custom_window);
        const auto custom_frame = docking::window_frame(dock_app_theme(app.nativeHandle()), 420, 96);
        XWarpPointer(driver, None, custom_window, 0, 0, 0, 0, 100, custom_frame.height / 2);
        CHECK(button(driver, Button1, True, CurrentTime)); XSync(driver, False); pump();
        CHECK(dock.nativeHandle()->drag.window_move);
        const auto custom_destination = dock.nativeHandle()->views.at(0).groups.at(docking::group_of(dock.nativeHandle()->layout, "peer"));
        Window custom_child = 0; int custom_x = 0, custom_y = 0;
        XTranslateCoordinates(driver, main, DefaultRootWindow(driver), (custom_destination.left + custom_destination.right) / 2,
            (custom_destination.top + custom_destination.bottom) / 2, &custom_x, &custom_y, &custom_child);
        XWarpPointer(driver, None, DefaultRootWindow(driver), 0, 0, 0, 0, custom_x, custom_y); XSync(driver, False); pump();
        CHECK(dock.nativeHandle()->drag.allowed); CHECK(dock.nativeHandle()->drag.target_window == 0);
        CHECK(button(driver, Button1, False, CurrentTime)); XSync(driver, False); pump();
        CHECK(editor.state() == UI_DOCK_DOCKED); CHECK(!exists(custom_window));
#endif
        tool.floatWindow({220, 180, 400, 300}); pump();
        const auto tool_window = named("Sunfleck Dock"); CHECK(tool_window);
        bool veto = true;
        dock.setEvent([](ui_dock*, ui_dock_item*, ui_dock_event_kind event, void* context) -> uint32_t { return event == UI_DOCK_CLOSING && *static_cast<bool*>(context); }, &veto);
        close_window(tool_window); pump(); CHECK(tool.state() == UI_DOCK_FLOATING); CHECK(exists(tool_window));
        veto = false;
        const auto tool_surface = dock.nativeHandle()->views.at(dock.windows().front()).area;
        const auto tool_frame = docking::window_frame(dock_app_theme(app.nativeHandle()), tool_surface.right + tool_surface.left,
#ifdef _WIN32
            GetDpiForWindow(tool_window)
#else
            96
#endif
        );
        pointer(tool_window, UI_POINTER_DOWN, (tool_frame.close.left + tool_frame.close.right) / 2, tool_frame.height / 2);
        pointer(tool_window, UI_POINTER_UP, (tool_frame.close.left + tool_frame.close.right) / 2, tool_frame.height / 2);
        pump(); CHECK(tool.state() == UI_DOCK_HIDDEN); CHECK(exists(main));
        // Popup menus are drawn above Dock chrome and must also receive input first.
        auto root = app.createNode(UI_DOCK_PANEL);
        app.setRoot(root);
        auto combo = app.createNode(UI_COMBO_BOX);
        auto spacer = app.createNode(UI_TEXT_BLOCK);
        root.append(combo); root.append(spacer); root.append(host);
        sunfleck::detail::check(ui_node_set_dock(combo.nativeHandle(), UI_DOCK_TOP));
        sunfleck::detail::check(ui_node_set_dock(spacer.nativeHandle(), UI_DOCK_TOP));
        const char* themes[] = {"Fluent 2", "Material 3", "Radix", "Liquid Glass", "Sunfleck Lite"};
        combo.setItems(themes, 5); combo.setValue(4);
        struct ThemeSelection { ui_app* app; ui_result status; } selection{app.nativeHandle(), UI_ERROR_INVALID_STATE};
        combo.setAction([](ui_node* node, void* context) noexcept {
            auto& state = *static_cast<ThemeSelection*>(context);
            uint32_t value = 0;
            state.status = ui_node_get_value(node, &value);
            if (state.status == UI_OK) { state.status = ui_app_set_builtin_theme(state.app, static_cast<ui_builtin_theme>(value), 0, 0); }
        }, &selection);
        sunfleck::detail::check(ui_app_set_builtin_theme(app.nativeHandle(), UI_BUILTIN_SUNFLECK_LITE, 0, 0));
        pump();
        const auto combo_bounds = combo.nativeHandle()->visible;
        pointer(main, UI_POINTER_DOWN, combo_bounds.left + 20, combo_bounds.top + 12);
        pointer(main, UI_POINTER_UP, combo_bounds.left + 20, combo_bounds.top + 12); pump();
        CHECK(combo.nativeHandle()->expanded);
        const auto option = combo.nativeHandle()->children[1]->visible;
        const int option_x = (option.left + option.right) / 2, option_y = (option.top + option.bottom) / 2;
        CHECK(docking::consumes(*dock.nativeHandle(), 0, option_x, option_y));
        const auto before_selection = dock.save();
        pointer(main, UI_POINTER_DOWN, option_x, option_y);
        CHECK(!dock.nativeHandle()->drag.prepared);
        pointer(main, UI_POINTER_UP, option_x, option_y); pump();
        CHECK(combo.value() == 1); CHECK(!combo.nativeHandle()->expanded); CHECK(selection.status == UI_OK);
        CHECK(dock_app_theme(app.nativeHandle()).shape == builtin_themes[UI_BUILTIN_MATERIAL_3].shape);
        CHECK(dock.save() == before_selection);
        editor.floatWindow(); pump(); const auto final_float = named("Sunfleck Dock"); CHECK(final_float);
#ifdef _WIN32
        constexpr DWORD corner_preference = 33; // DWMWA_WINDOW_CORNER_PREFERENCE
        DWORD corner{};
        if (SUCCEEDED(DwmGetWindowAttribute(main, corner_preference, &corner, sizeof(corner)))) {
            CHECK(corner == 2); // DWMWCP_ROUND
            CHECK(SUCCEEDED(DwmGetWindowAttribute(final_float, corner_preference, &corner, sizeof(corner))));
            CHECK(corner == 2);
        }
#endif
        close_window(main); CHECK(app.poll(0) == UI_EXITED); CHECK(!exists(main)); CHECK(!exists(final_float));
#ifdef _WIN32
        sunfleck::App reload(renderer);
        reload.loadFleck("<Window xmlns='urn:sunfleck:v1'><DockHost Id='dock'><DockGroup><DockDocument Id='doc'><StackPanel><TextBox AcceptsReturn='true' Id='editor' Text='Initial'/><TextBlock Id='label' Text='Before'/></StackPanel></DockDocument></DockGroup></DockHost></Window>");
        sunfleck::Dock reload_dock(reload.findFleckNode("dock"));
        reload.openWindow();
        reload_dock.find("doc").floatWindow({180, 160, 420, 320});
        const auto reload_pump = [&] { for (int i = 0; i < 12; ++i) { (void)reload.poll(5); } };
        reload_pump();
        const auto live_window = named("Sunfleck Dock");
        CHECK(live_window);
        auto live_editor = reload.findFleckNode("editor");
        auto live_label = reload.findFleckNode("label");
        const auto reload_editor_bounds = live_editor.nativeHandle()->bounds;
        SetFocus(live_window);
        pointer(live_window, UI_POINTER_DOWN, reload_editor_bounds.left + 5, reload_editor_bounds.top + 5);
        pointer(live_window, UI_POINTER_UP, reload_editor_bounds.left + 5, reload_editor_bounds.top + 5);
        if (!binding_node_focused(live_editor.nativeHandle())) {
            const auto v=live_editor.nativeHandle()->visible, b=live_editor.nativeHandle()->bounds;
            std::fprintf(stderr,"Dock editor bounds %d,%d,%d,%d visible %d,%d,%d,%d focus=%d accepts=%d\n",b.left,b.top,b.right,b.bottom,v.left,v.top,v.right,v.bottom,GetFocus()==live_window,live_editor.nativeHandle()->accepts_input());
        }
        CHECK(binding_node_focused(live_editor.nativeHandle()));
        live_editor.setText("Draft");
        const auto layout_before = reload_dock.save();
        reload.refreshFleck("<Window xmlns='urn:sunfleck:v1'><DockHost Id='dock'><DockGroup><DockDocument Id='doc'><StackPanel><TextBox AcceptsReturn='true' Id='editor' Text='Initial'/><TextBlock Id='label' Text='After'/></StackPanel></DockDocument></DockGroup></DockHost></Window>");
        reload_pump();
        CHECK(exists(live_window) && named("Sunfleck Dock") == live_window && reload_dock.save() == layout_before);
        CHECK(live_editor.text() == "Draft" && live_label.text() == "After");
        CHECK(reload.findFleckNode("editor").nativeHandle() == live_editor.nativeHandle());
        CHECK(binding_node_focused(live_editor.nativeHandle()));
#endif
    } catch (const std::exception& error) {
        if (int status = desktop_status()) return status;
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
#ifndef _WIN32
    XCloseDisplay(driver);
    if (xtst) { dlclose(xtst); }
#endif
    return 0;
}
