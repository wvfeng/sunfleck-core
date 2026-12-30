#include <sunfleck/ui.hpp>
#include "../src/ui_tree.h"
#include <cstdio>
#include <stdexcept>
#include <thread>
#include <vector>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif

using namespace sunfleck;

namespace {
#define CHECK(expr) do { if (!(expr)) throw std::runtime_error(#expr); } while (false)

constexpr auto page = R"(<Window xmlns="urn:sunfleck:v1" Width="400" Height="240">
    <StackPanel Id="panel">
        <Button Id="a" Height="48" Content="Drag"/>
        <Button Id="b" Height="48" Content="Other"/>
    </StackPanel>
</Window>)";

struct Trace {
    ui_node* owner{};
    std::vector<ui_pointer_action> events;
    std::vector<ui_event_phase> moves;
    bool valid = true;
    int x{}, y{}, clicks{};

    static int pointer(ui_node* sender, ui_node* source, ui_pointer_action action, ui_event_phase phase,
                       int32_t x, int32_t y, void* context)
    {
        auto& t = *static_cast<Trace*>(context);
        t.valid &= source == t.owner;
        if (action == UI_POINTER_MOVE) t.moves.push_back(phase);
        if (phase != UI_EVENT_DIRECT) return 0;
        t.valid &= sender == source;
        t.events.push_back(action);
        t.x = x;
        t.y = y;
        if (action == UI_POINTER_DOWN) t.valid &= ui_node_capture_pointer(source) == UI_OK;
        int captured = -1;
        t.valid &= ui_node_has_pointer_capture(source, &captured) == UI_OK;
        t.valid &= captured == (action != UI_POINTER_CAPTURE_LOST);
        if (action == UI_POINTER_CAPTURE_LOST) {
            t.valid &= ui_node_capture_pointer(source) == UI_ERROR_INVALID_STATE;
            t.valid &= ui_node_release_pointer(source) == UI_OK;
        }
        // Capture must work independently of marking the event handled.
        return 0;
    }

    void watch(Node node)
    {
        owner = node.nativeHandle();
        for (auto action : {UI_POINTER_DOWN, UI_POINTER_MOVE, UI_POINTER_UP, UI_POINTER_CANCEL, UI_POINTER_CAPTURE_LOST})
            node.setPointerHandler(action, UI_EVENT_DIRECT, pointer, this);
        CHECK(ui_node_set_action(owner, [](ui_node*, void* p){ ++static_cast<Trace*>(p)->clicks; }, this) == UI_OK);
    }

    void expect(std::initializer_list<ui_pointer_action> expected)
    {
        CHECK(valid && !clicks && events == std::vector<ui_pointer_action>(expected));
        events.clear();
    }
};

void headless()
{
    Trace first, second;
    App app(UI_SOFTWARE, true);
    app.loadFleck(page);
    auto* host = app.nativeHandle();
    auto panel = app.findFleckNode("panel"), a = app.findFleckNode("a"), b = app.findFleckNode("b");
    first.watch(a);
    second.watch(b);
    panel.setPointerHandler(UI_POINTER_MOVE, UI_EVENT_PREVIEW, Trace::pointer, &first);
    panel.setPointerHandler(UI_POINTER_MOVE, UI_EVENT_BUBBLE, Trace::pointer, &first);
    CHECK(ui_node_capture_pointer(nullptr) == UI_ERROR_INVALID_ARGUMENT);
    CHECK(ui_node_release_pointer(nullptr) == UI_ERROR_INVALID_ARGUMENT);
    CHECK(ui_node_has_pointer_capture(first.owner, nullptr) == UI_ERROR_INVALID_ARGUMENT);
    CHECK(ui_node_capture_pointer(first.owner) == UI_ERROR_INVALID_STATE);
    app.openWindow();
    CHECK(ui_host_resize(host, 400, 240, 96) == UI_OK);
    CHECK(ui_host_focus(host, 1) == UI_OK);
    app.poll(0);
    CHECK(ui_host_pointer(host, UI_POINTER_CAPTURE_LOST, 0, 0) == UI_ERROR_INVALID_ARGUMENT);
    auto detached = app.createNode(UI_BUTTON);
    CHECK(ui_node_capture_pointer(detached.nativeHandle()) == UI_ERROR_INVALID_STATE);
#if !defined(__EMSCRIPTEN__) || defined(__EMSCRIPTEN_PTHREADS__)
    ui_result foreign{};
    std::thread worker([&]{ foreign = ui_node_capture_pointer(first.owner); });
    worker.join();
    CHECK(foreign == UI_ERROR_WRONG_THREAD);
#endif

    auto down = [&] {
        const auto r = first.owner->visible;
        CHECK(ui_host_pointer(host, UI_POINTER_DOWN, (r.left + r.right) / 2, (r.top + r.bottom) / 2) == UI_OK);
        CHECK(a.hasPointerCapture() && !b.hasPointerCapture());
    };
    down();
    a.capturePointer();
    b.releasePointer();
    CHECK(ui_host_pointer(host, UI_POINTER_MOVE, -23, 270) == UI_OK);
    CHECK(first.x == -23 && first.y == 270);
    CHECK((first.moves == std::vector<ui_event_phase>{UI_EVENT_PREVIEW, UI_EVENT_DIRECT, UI_EVENT_BUBBLE}));
    const auto target = second.owner->visible;
    CHECK(ui_host_pointer(host, UI_POINTER_UP, target.left + 8, target.top + 8) == UI_OK);
    CHECK(!a.hasPointerCapture());
    first.expect({UI_POINTER_DOWN, UI_POINTER_MOVE, UI_POINTER_UP, UI_POINTER_CAPTURE_LOST});
    second.expect({});

    down();
    b.capturePointer();
    CHECK(!a.hasPointerCapture() && b.hasPointerCapture());
    first.expect({UI_POINTER_DOWN, UI_POINTER_CAPTURE_LOST});
    CHECK(ui_host_pointer(host, UI_POINTER_UP, -10, -10) == UI_OK);
    second.expect({UI_POINTER_UP, UI_POINTER_CAPTURE_LOST});

    a.capturePointer();
    a.releasePointer();
    a.releasePointer();
    first.expect({UI_POINTER_CAPTURE_LOST});
    down();
    CHECK(ui_host_pointer(host, UI_POINTER_CANCEL, -2, -3) == UI_OK);
    CHECK(ui_host_pointer(host, UI_POINTER_CANCEL, 0, 0) == UI_OK);
    first.expect({UI_POINTER_DOWN, UI_POINTER_CANCEL, UI_POINTER_CAPTURE_LOST});
    down();
    CHECK(ui_host_focus(host, 0) == UI_OK);
    first.expect({UI_POINTER_DOWN, UI_POINTER_CANCEL, UI_POINTER_CAPTURE_LOST});
    CHECK(ui_host_focus(host, 1) == UI_OK);
    a.capturePointer();
    panel.setEnabled(false);
    CHECK(!a.hasPointerCapture() && ui_node_capture_pointer(first.owner) == UI_ERROR_INVALID_STATE);
    first.expect({UI_POINTER_CANCEL, UI_POINTER_CAPTURE_LOST});
    panel.setEnabled(true);
    a.capturePointer();
    const auto id = a.debugId();
    app.refreshFleck("<Window xmlns='urn:sunfleck:v1'><Button Id='replacement'/></Window>");
    first.expect({UI_POINTER_CANCEL, UI_POINTER_CAPTURE_LOST});
    ui_node* retired = nullptr;
    CHECK(ui_app_find_debug_node(host, id, &retired) == UI_ERROR_INVALID_ARGUMENT);
    CHECK(!app.findFleckNode("replacement").hasPointerCapture());
}

void independent()
{
    Trace one;
#ifndef __EMSCRIPTEN__
    Trace two;
#endif
    App app(UI_SOFTWARE, true);
    app.loadFleck(page);
    auto primary = app.currentWindow();
#ifndef __EMSCRIPTEN__
    auto peer = app.createWindow();
#endif
    auto a = app.findFleckNode("a");
    one.watch(a);
    primary.open();
#ifdef __EMSCRIPTEN__
    // A rejected secondary window must not disrupt the single hosted view.
    a.capturePointer();
    ui_window* peer = nullptr;
    CHECK(ui_app_create_window(app.nativeHandle(), &peer) == UI_ERROR_UNSUPPORTED && !peer);
#else
    peer.withContext([&] {
        app.loadFleck(page);
        two.watch(app.findFleckNode("a"));
    });
    peer.open();
    a.capturePointer();
    CHECK(ui_node_capture_pointer(two.owner) == UI_OK);
    int peerCaptured = 0;
    CHECK(ui_node_has_pointer_capture(two.owner, &peerCaptured) == UI_OK && peerCaptured && a.hasPointerCapture());
    peer.requestClose();
    two.expect({UI_POINTER_CANCEL, UI_POINTER_CAPTURE_LOST});
#endif
    CHECK(a.hasPointerCapture());
    primary.requestClose();
    one.expect({UI_POINTER_CANCEL, UI_POINTER_CAPTURE_LOST});
}

void teardown()
{
    Trace trace;
    {
        App app(UI_SOFTWARE, true);
        app.loadFleck(page);
        app.openWindow();
        auto button = app.findFleckNode("a");
        trace.watch(button);
        button.capturePointer();
        app.setRoot(app.createNode(UI_BUTTON));
        trace.expect({UI_POINTER_CANCEL, UI_POINTER_CAPTURE_LOST});
        CHECK(!button.hasPointerCapture());
        auto replacement = app.createNode(UI_BUTTON);
        app.setRoot(replacement);
        trace.watch(replacement);
        replacement.capturePointer();
    }
    trace.expect({UI_POINTER_CANCEL, UI_POINTER_CAPTURE_LOST});
}

#ifdef _WIN32
void desktop()
{
    Trace first, second;
    App app(UI_SOFTWARE);
    app.loadFleck(page);
    auto a = app.findFleckNode("a"), b = app.findFleckNode("b");
    app.openWindow();
    app.poll(0);
    auto hwnd = static_cast<HWND>(app.currentWindow().nativeWindowHandle());
    SetFocus(hwnd);
    first.watch(a);
    second.watch(b);
    auto down = [&] {
        const auto r = first.owner->visible;
        SendMessageW(hwnd, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(r.left + 8, r.top + 8));
        CHECK(GetCapture() == hwnd && a.hasPointerCapture());
    };
    down();
    SendMessageW(hwnd, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(-32, 409));
    CHECK(first.x == -32 && first.y == 409);
    SendMessageW(hwnd, WM_LBUTTONUP, 0, MAKELPARAM(-32, 409));
    CHECK(!GetCapture() && !a.hasPointerCapture());
    first.expect({UI_POINTER_DOWN, UI_POINTER_MOVE, UI_POINTER_UP, UI_POINTER_CAPTURE_LOST});
    down();
    b.capturePointer();
    CHECK(GetCapture() == hwnd && b.hasPointerCapture());
    first.expect({UI_POINTER_DOWN, UI_POINTER_CAPTURE_LOST});
    CHECK(ReleaseCapture());
    CHECK(!b.hasPointerCapture());
    second.expect({UI_POINTER_CANCEL, UI_POINTER_CAPTURE_LOST});
    down();
    SendMessageW(hwnd, WM_CANCELMODE, 0, 0);
    CHECK(!GetCapture() && !a.hasPointerCapture());
    first.expect({UI_POINTER_DOWN, UI_POINTER_CANCEL, UI_POINTER_CAPTURE_LOST});
    down();
    SetFocus(nullptr);
    CHECK(!GetCapture() && !a.hasPointerCapture());
    first.expect({UI_POINTER_DOWN, UI_POINTER_CANCEL, UI_POINTER_CAPTURE_LOST});
    a.capturePointer();
    a.releasePointer();
    CHECK(GetCapture() != hwnd);
    first.expect({UI_POINTER_CAPTURE_LOST});
    auto other = app.createWindow();
    other.withContext([&] { app.loadFleck(page); });
    other.open();
    auto peer = static_cast<HWND>(other.nativeWindowHandle());
    SetFocus(hwnd);
    a.capturePointer();
    SetCapture(peer);
    CHECK(GetCapture() == peer && !a.hasPointerCapture());
    first.expect({UI_POINTER_CANCEL, UI_POINTER_CAPTURE_LOST});
    CHECK(ReleaseCapture());
    other.requestClose();
    app.requestClose();
}
#endif
}

int main(int argc, char** argv) try
{
    if (argc == 2 && std::string_view(argv[1]) == "--window") {
#ifdef _WIN32
        desktop();
#else
        return 1;
#endif
    } else {
        headless();
        independent();
        teardown();
    }
    return 0;
} catch (const std::exception& error) {
    std::fprintf(stderr, "Pointer capture: %s\n", error.what());
    return 1;
}
