#include <sunfleck/ui.hpp>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include "../src/ui_tree.h"
#endif
#include <cmath>
#include <cstdio>
#include <limits>
#include <memory>
#include <stdexcept>
#include <thread>
#include <type_traits>

using namespace sunfleck;
#define CHECK(expr) do { if (!(expr)) throw std::runtime_error(std::to_string(__LINE__) + ": " #expr); } while (false)

static_assert(std::is_move_constructible_v<Adorner> && !std::is_copy_constructible_v<Adorner>);
constexpr ui_color red{0xffff0000}, green{0xff00ff00}, blue{0xff0000ff};

static uint32_t pixel(App& app, Node target, ui_point local, unsigned dpi = 96)
{
    const auto point = target.toWindow(local);
    const auto x = std::lround(point.x * dpi / 96), y = std::lround(point.y * dpi / 96);
    uint32_t width = 0, height = 0;
    const auto* pixels = ui_host_pixels(app.nativeHandle(), &width, &height);
    CHECK(pixels && x >= 0 && y >= 0 && uint32_t(x) < width && uint32_t(y) < height);
    const auto* p = pixels + 4 * (size_t(y) * width + x);
    return (uint32_t(p[3]) << 24) | (uint32_t(p[0]) << 16) | (uint32_t(p[1]) << 8) | p[2];
}

static void send(App& app, Node target, ui_pointer_action action, ui_point local, unsigned dpi)
{
    auto p = target.toWindow(local);
    CHECK(ui_host_pointer(app.nativeHandle(), action, int32_t(std::lround(p.x*dpi/96)), int32_t(std::lround(p.y*dpi/96))) == UI_OK);
}

static void stacking()
{
    App app(UI_SOFTWARE, true);
    app.loadFleck(R"(<Window xmlns="urn:sunfleck:v1"><Canvas>
        <Canvas Id="back" Width="240" Height="140"/>
        <Canvas Id="front" Width="240" Height="140"/>
        <Border Id="anchor" Width="200" Height="20"/>
        <Border Width="240" Height="140" Background="#112233"/>
        <Popup Id="popup" Anchor="anchor"><Border Id="cover" Width="160" Height="44" Background="#abcdef"/></Popup>
    </Canvas></Window>)");
    auto back = app.findFleckNode("back"), front = app.findFleckNode("front");
    // Register in reverse target order. Both adorners must paint above the last ordinary sibling.
    auto ink = green;
    auto first = AdornerLayer::add(front, [&](DrawingContext& draw) { draw.fillRectangle({0,0,120,140}, ink); });
    auto lower = AdornerLayer::add(back, [](DrawingContext& draw) { draw.fillRectangle({0,0,240,140}, red); });
    auto last = AdornerLayer::add(front, [](DrawingContext& draw) { draw.fillRectangle({0,0,32,24}, blue); });
    app.openWindow();
    CHECK(ui_host_resize(app.nativeHandle(), 360, 240, 96) == UI_OK);
    app.poll(0);
    CHECK(pixel(app, front, {12,12}) == blue.argb);
    CHECK(pixel(app, front, {60,12}) == green.argb);
    CHECK(pixel(app, front, {180,12}) == red.argb);
    last.reset();
    app.poll(0);
    CHECK(pixel(app, front, {12,12}) == green.argb);
    ink = blue;
    first.invalidate();
    app.poll(0);
    CHECK(pixel(app, front, {12,12}) == blue.argb);
    app.findFleckNode("popup").setValue(1);
    app.poll(0);
    CHECK(pixel(app, app.findFleckNode("cover"), {16,16}) == 0xffabcdef);
    app.findFleckNode("popup").setValue(0);
    first.reset();
    lower.reset();
    app.poll(0);
    CHECK(pixel(app, front, {12,12}) == 0xff112233);
}

static void coordinates()
{
    App app(UI_SOFTWARE, true);
    app.loadFleck(R"(<Window xmlns="urn:sunfleck:v1"><Canvas>
        <Canvas Canvas.Left="16" Canvas.Top="12" Width="92" Height="72" ClipToBounds="true">
            <Canvas Canvas.Left="4" Canvas.Top="8" Width="100" Height="44" ClipToBounds="true">
                <Canvas Id="target" Canvas.Left="12" Canvas.Top="6" Width="65" Height="40"/>
            </Canvas>
        </Canvas>
    </Canvas></Window>)");
    auto target = app.findFleckNode("target");
    target.setRenderTransform({1,0,0,1,8,0});
    ui_size size{};
    unsigned density = 0, hits = 0;
    auto token = AdornerLayer::add(target, [&](DrawingContext& draw) {
        size = draw.size();
        density = draw.dpi();
        draw.fillRectangle({-16,-16,100,80}, red);
        draw.pushClip({4,4,12,12});
        draw.fillRectangle({0,0,64,40}, green);
        draw.popClip();
    }, [&](ui_pointer_action action, ui_point) {
        if (action == UI_POINTER_DOWN) ++hits;
        return true;
    }, 8);
    app.openWindow();
    for (unsigned dpi : {96u, 144u, 192u}) {
        CHECK(ui_host_resize(app.nativeHandle(), 480, 320, dpi) == UI_OK);
        app.poll(0);
        CHECK(density == dpi && size.width == 65 && size.height == 40);
        CHECK(pixel(app, target, {8,8}, dpi) == green.argb);
        CHECK(pixel(app, target, {-6,8}, dpi) == red.argb);
        CHECK(pixel(app, target, {-10,8}, dpi) != red.argb); // outset
        CHECK(pixel(app, target, {66,8}, dpi) == red.argb);
        CHECK(pixel(app, target, {70,8}, dpi) != red.argb); // outer clip
        CHECK(pixel(app, target, {8,36}, dpi) == red.argb);
        CHECK(pixel(app, target, {8,40}, dpi) != red.argb); // inner clip
        auto click = [&](ui_point point) {
            send(app, target, UI_POINTER_DOWN, point, dpi);
            send(app, target, UI_POINTER_UP, point, dpi);
        };
        hits = 0;
        click({70,8});
        click({8,40});
        click({-10,8});
        CHECK(!hits);
        click({-6,8});
        CHECK(hits == 1);
    }
}

static void scrolling()
{
    App app(UI_SOFTWARE, true);
    app.loadFleck(R"(<Window xmlns="urn:sunfleck:v1"><Canvas>
        <ScrollView Id="scroll" Canvas.Left="12" Canvas.Top="32" Width="140" Height="64">
            <Canvas Id="target" Height="300"/>
        </ScrollView>
    </Canvas></Window>)");
    auto target = app.findFleckNode("target");
    auto token = AdornerLayer::add(target, [](DrawingContext& draw) {
        draw.fillRectangle({0,0,80,300}, red);
        draw.fillRectangle({0,80,80,16}, blue);
    });
    app.openWindow();
    CHECK(ui_host_resize(app.nativeHandle(), 320, 220, 96) == UI_OK);
    app.poll(0);
    const auto start = target.toWindow({12,12});
    CHECK(pixel(app, target, {12,12}) == red.argb);
    app.findFleckNode("scroll").scrollTo(0,76);
    app.poll(0);
    CHECK(target.toWindow({12,88}).y == start.y);
    CHECK(pixel(app, target, {12,88}) == blue.argb);
    CHECK(pixel(app, target, {12,54}) != red.argb);
}

static void pointer()
{
    App app(UI_SOFTWARE, true);
    app.loadFleck(R"(<Window xmlns="urn:sunfleck:v1"><Canvas>
        <Button Id="button" Canvas.Left="24" Canvas.Top="16" Width="80" Height="40" Content="Go"/>
    </Canvas></Window>)");
    auto button = app.findFleckNode("button");
    button.setRenderTransform({2,0,0,1,8,0});
    unsigned clicks = 0, downs = 0, moves = 0, ups = 0;
    button.setAction([](ui_node*, void* data) noexcept { ++*static_cast<unsigned*>(data); }, &clicks);
    auto paint = [](DrawingContext& draw) { draw.fillRectangle({0,0,80,40}, red); };
    auto passive = AdornerLayer::add(button, paint);
    app.openWindow();
    CHECK(ui_host_resize(app.nativeHandle(), 520, 320, 144) == UI_OK);
    app.poll(0);
    auto click = [&] {
        send(app, button, UI_POINTER_DOWN, {12,12}, 144);
        send(app, button, UI_POINTER_UP, {12,12}, 144);
    };
    click();
    CHECK(clicks == 1);
    ui_point down{}, move{}, up{};
    auto drag = AdornerLayer::add(button, paint, [&](ui_pointer_action action, ui_point p) {
        if (action == UI_POINTER_DOWN) { ++downs; down = p; }
        if (action == UI_POINTER_MOVE) { ++moves; move = p; }
        if (action == UI_POINTER_UP) { ++ups; up = p; }
        return action == UI_POINTER_DOWN;
    });
    app.poll(0);
    send(app, button, UI_POINTER_DOWN, {12,12}, 144);
    send(app, button, UI_POINTER_MOVE, {100,80}, 144);
    send(app, button, UI_POINTER_UP, {110,84}, 144);
    auto matches = [](ui_point p, double x, double y) { return std::abs(p.x-x) < 0.5 && std::abs(p.y-y) < 0.5; };
    CHECK(downs == 1 && moves == 1 && ups == 1 && clicks == 1);
    CHECK(matches(down,12,12) && matches(move,100,80) && matches(up,110,84));
    send(app, button, UI_POINTER_MOVE, {110,86}, 144);
    CHECK(moves == 1);

    Adorner self;
    unsigned removed = 0;
    self = AdornerLayer::add(button, paint, [&](ui_pointer_action action, ui_point) {
        if (action == UI_POINTER_DOWN) { ++removed; self.reset(); }
        return true;
    });
    app.poll(0);
    click();
    CHECK(!self.isAttached() && removed == 1 && downs == 1 && clicks == 1);
    drag.reset();
    click();
    CHECK(clicks == 2 && removed == 1);
}

static void reentrant_input()
{
    App app(UI_SOFTWARE,true);
    app.loadFleck(R"(<Window xmlns="urn:sunfleck:v1"><StackPanel>
        <Button Id="target" Content="Drag"/>
        <Dialog Id="modal"><Button Content="OK"/></Dialog>
    </StackPanel></Window>)");
    auto node = app.findFleckNode("target"), dialog = app.findFleckNode("modal");
    auto* native = app.nativeHandle();
    bool fail = false, open = false;
    unsigned downs = 0, moves = 0, cancels = 0, lost = 0, late = 0;
    auto paint = [](DrawingContext&) {};
    auto grip = AdornerLayer::add(node, [&](DrawingContext& draw) {
        if (std::exchange(fail,false)) throw std::runtime_error("single paint failure");
        draw.fillRectangle({0,0,18,18},blue);
    }, [&](ui_pointer_action action,ui_point) {
        if (action == UI_POINTER_DOWN) {
            ++downs;
            if (open) dialog.setValue(1);
        }
        if (action == UI_POINTER_MOVE) ++moves;
        if (action == UI_POINTER_CANCEL) ++cancels;
        if (action == UI_POINTER_CAPTURE_LOST) ++lost;
        return true;
    });
    std::vector<Adorner> more;
    auto first = AdornerLayer::add(node, paint, [&](ui_pointer_action action,ui_point) {
        if (action == UI_POINTER_DOWN && more.empty()) {
            for (int i = 0; i < 32; ++i) {
                more.push_back(AdornerLayer::add(node, paint, [&](ui_pointer_action,ui_point) {
                    ++late;
                    return true;
                }));
            }
            node.bringIntoView(); // Rebuilds the hit list while dispatch is using it.
        }
        return false;
    });
    app.openWindow();
    CHECK(ui_host_resize(native,360,240,96) == UI_OK);
    app.poll(0);
    auto event = [&](ui_pointer_action action) { send(app,node,action,{10,10},96); };
    event(UI_POINTER_DOWN);
    CHECK(downs == 1 && !late && node.hasPointerCapture());
    more.clear();
    first.reset();
    // A failed repaint before Up must not leave the gesture captured.
    fail = true;
    grip.invalidate();
    const auto p = node.toWindow({10,10});
    CHECK(ui_host_pointer(native,UI_POINTER_UP,int(p.x),int(p.y)) == UI_ERROR_INVALID_STATE);
    CHECK(!node.hasPointerCapture() && cancels == 1 && lost == 1);
    grip.invalidate();
    event(UI_POINTER_DOWN);
    CHECK(node.hasPointerCapture() && downs == 2);
    dialog.setValue(1);
    event(UI_POINTER_MOVE);
    CHECK(!moves && !node.hasPointerCapture() && cancels == 2 && lost == 2);
    event(UI_POINTER_UP);
    dialog.setValue(0);
    open = true;
    event(UI_POINTER_DOWN);
    CHECK(!node.hasPointerCapture() && downs == 3);
    event(UI_POINTER_UP);
}

static void remove_during_paint()
{
    App app(UI_SOFTWARE,true);
    app.loadFleck(R"(<Window xmlns="urn:sunfleck:v1"><Border Id="target" Background="#112233"/></Window>)");
    auto node = app.findFleckNode("target");
    auto first = AdornerLayer::add(node, [](DrawingContext& draw) {
        draw.fillRectangle({0,0,40,40},red);
    });
    unsigned calls = 0;
    auto second = AdornerLayer::add(node, [&](DrawingContext&) {
        ++calls;
        first.reset();
    });
    app.openWindow();
    CHECK(ui_host_resize(app.nativeHandle(),320,200,96) == UI_OK);
    app.poll(0);
    app.poll(0);
    CHECK(calls >= 2 && !first.isAttached() && pixel(app,node,{12,12}) == 0xff112233);
    const auto count = calls;
    app.poll(0);
    CHECK(calls == count);
}

static void failures()
{
    App app(UI_SOFTWARE, true);
    app.loadFleck(R"(<Window xmlns="urn:sunfleck:v1"><Border Id="target" Background="#112233"/></Window>)");
    auto target = app.findFleckNode("target");
    auto lower = AdornerLayer::add(target, [](DrawingContext& draw) { draw.fillRectangle({0,0,24,24}, green); });
    app.openWindow();
    CHECK(ui_host_resize(app.nativeHandle(), 320, 220, 96) == UI_OK);
    app.poll(0);
    for (bool unbalanced : {false, true}) {
        auto failing = AdornerLayer::add(target, [=](DrawingContext& draw) {
            draw.fillRectangle({0,0,64,24}, red);
            if (unbalanced) draw.pushClip({0,0,10,10});
            else throw std::runtime_error("paint");
        });
        CHECK(ui_app_poll(app.nativeHandle(), 0) == UI_ERROR_INVALID_STATE);
        CHECK(pixel(app, target, {12,12}) == green.argb);
        CHECK(pixel(app, target, {40,12}) == 0xff112233);
    }
    lower.invalidate();
    app.poll(0);
    CHECK(pixel(app, target, {12,12}) == green.argb);
}

static void native_lifetime()
{
    unsigned released = 0;
    App app(UI_SOFTWARE, true);
    auto root = app.createNode(UI_GRID), a = app.createNode(UI_GRID), b = app.createNode(UI_GRID);
    auto target = app.createNode(UI_BORDER);
    root.append(a);
    root.append(b);
    a.append(target);
    app.setRoot(root);
    ui_render_callback callback{};
    callback.struct_size = sizeof(callback);
    callback.version = 1;
    callback.render = [](void*, ui_drawing_context*, ui_size, uint32_t) { return UI_OK; };
    callback.context = &released;
    callback.release = [](void* data) { ++*static_cast<unsigned*>(data); };
    ui_adorner* token = nullptr;
    auto add = [&](double outset) { return ui_adorner_layer_add(target.nativeHandle(), &callback, outset, nullptr, &token); };
    for (double invalid : {-1., 4097., std::numeric_limits<double>::quiet_NaN()})
        CHECK(add(invalid) == UI_ERROR_INVALID_ARGUMENT && !token && !released);
    CHECK(add(4096) == UI_OK && token);
#if !defined(__EMSCRIPTEN__) || defined(__EMSCRIPTEN_PTHREADS__)
    ui_result invalidate = UI_OK, destroy = UI_OK;
    std::thread worker([&] {
        invalidate = ui_adorner_invalidate(token);
        destroy = ui_adorner_destroy(token);
    });
    worker.join();
    CHECK(invalidate == UI_ERROR_WRONG_THREAD && destroy == UI_ERROR_WRONG_THREAD && !released);
#endif
    target.moveTo(b);
    uint32_t attached = 0;
    CHECK(ui_adorner_is_attached(token, &attached) == UI_OK && attached && !released);
    CHECK(ui_adorner_invalidate(token) == UI_OK);
    b.remove(target);
    CHECK(ui_adorner_is_attached(token, &attached) == UI_OK && !attached && released == 1);
    CHECK(ui_adorner_invalidate(token) == UI_ERROR_INVALID_STATE);
    CHECK(ui_adorner_destroy(token) == UI_OK && released == 1);
    a.append(target);
    CHECK(add(0) == UI_OK);
    target.detach();
    CHECK(released == 2 && ui_adorner_destroy(token) == UI_OK && released == 2);
}

static void refresh()
{
    Adorner survivor;
    std::weak_ptr<int> retained;
    {
        App app(UI_SOFTWARE, true);
        app.loadFleck(R"(<Window xmlns="urn:sunfleck:v1"><Grid><Button Id="item"/></Grid></Window>)");
        auto item = app.findFleckNode("item");
        auto state = std::make_shared<int>(0);
        retained = state;
        auto token = AdornerLayer::add(item, [state](DrawingContext&) { ++*state; });
        state.reset();
        app.openWindow();
        app.poll(0);
        CHECK(token.isAttached() && !retained.expired() && *retained.lock() > 0);
        const int before = *retained.lock();
        app.refreshFleck(R"(<Window xmlns="urn:sunfleck:v1"><Grid><Button Id="item" Content="Save"/></Grid></Window>)");
        app.poll(0);
        CHECK(token.isAttached() && !retained.expired() && *retained.lock() > before);
        app.refreshFleck(R"(<Window xmlns="urn:sunfleck:v1"><Grid><TextBlock Id="item" Text="Saved"/></Grid></Window>)");
        CHECK(!token.isAttached() && retained.expired());
        state = std::make_shared<int>(0);
        retained = state;
        survivor = AdornerLayer::add(app.findFleckNode("item"), [state](DrawingContext&) { ++*state; });
        state.reset();
        CHECK(survivor.isAttached() && !retained.expired());
    }
    CHECK(retained.expired());
    survivor.reset();
}

#ifdef _WIN32
static void desktop()
{
    App app(UI_SOFTWARE);
    app.loadFleck(R"(<Window xmlns="urn:sunfleck:v1" Title="Sunfleck AdornerLayer" Width="320" Height="180">
        <Canvas><Button Id="target" Width="80" Height="40" Content="Drag"/></Canvas>
    </Window>)");
    auto node = app.findFleckNode("target");
    std::vector<ui_pointer_action> events;
    auto grip = AdornerLayer::add(node, [](DrawingContext& draw) {
        draw.drawRectangle({-2,-2,84,44}, blue, 2);
    }, [&](ui_pointer_action action, ui_point) {
        events.push_back(action);
        return action == UI_POINTER_DOWN;
    }, 2);
    app.openWindow();
    app.poll(0);
    const auto window = static_cast<HWND>(app.currentWindow().nativeWindowHandle());
    const auto box = node.nativeHandle()->visible;
    auto press = [&] {
        events.clear();
        SendMessageW(window, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(box.left+8,box.top+8));
        CHECK(node.hasPointerCapture() && GetCapture() == window);
    };
    press();
    SendMessageW(window, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(-30,300));
    SendMessageW(window, WM_LBUTTONUP, 0, MAKELPARAM(-30,300));
    CHECK(!node.hasPointerCapture() && GetCapture() != window);
    CHECK((events == std::vector<ui_pointer_action>{UI_POINTER_DOWN, UI_POINTER_MOVE, UI_POINTER_UP, UI_POINTER_CAPTURE_LOST}));
    press();
    SendMessageW(window, WM_CANCELMODE, 0, 0);
    CHECK((events == std::vector<ui_pointer_action>{UI_POINTER_DOWN, UI_POINTER_CANCEL, UI_POINTER_CAPTURE_LOST}));
    CHECK(!node.hasPointerCapture());
    press();
    grip.reset();
    CHECK(!node.hasPointerCapture() && GetCapture() != window);
    CHECK(events.size() == 1);
}
#endif

int main(int argc, char** argv) try {
#ifdef _WIN32
    if (argc == 2 && std::string_view(argv[1]) == "--window") {
        desktop();
        return 0;
    }
#else
    (void)argc;
    (void)argv;
#endif
    stacking();
    coordinates();
    scrolling();
    pointer();
    reentrant_input();
    remove_during_paint();
    failures();
    native_lifetime();
    refresh();
    return 0;
} catch (const std::exception& error) {
    std::fprintf(stderr, "Adorner layer: %s\n", error.what());
    return 1;
}
