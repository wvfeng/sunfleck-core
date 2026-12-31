#include <sunfleck/ui.hpp>
#ifdef SUNFLECK_TEST_D3D11
#include "../src/ui_tree.h"
#include "../src/d3d11_surface.h"
#endif
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <memory>
#include <stdexcept>
#include <thread>
#include <type_traits>

using namespace sunfleck;
#define CHECK(expr) do { if (!(expr)) throw std::runtime_error(std::to_string(__LINE__) + ": " #expr); } while (false)

static_assert(!std::is_copy_constructible_v<DrawingContext> && !std::is_move_constructible_v<DrawingContext>);
constexpr ui_color red{0xffff0000}, blue{0xff0000ff}, green{0xff00ff00}, white{0xffffffff};

static uint32_t pixel(App& app, Node node, ui_point local, unsigned dpi = 96)
{
    const auto point = node.toWindow(local);
    const auto x = std::lround(point.x * dpi / 96), y = std::lround(point.y * dpi / 96);
    uint32_t width = 0, height = 0;
    const auto* pixels = ui_host_pixels(app.nativeHandle(), &width, &height);
    CHECK(pixels && x >= 0 && y >= 0 && uint32_t(x) < width && uint32_t(y) < height);
    const auto* p = pixels + 4 * (size_t(y) * width + x);
    return (uint32_t(p[3]) << 24) | (uint32_t(p[0]) << 16) | (uint32_t(p[1]) << 8) | p[2];
}

static void primitives()
{
    App app(UI_SOFTWARE, true);
    app.loadFleck(R"(<Window xmlns="urn:sunfleck:v1"><Canvas>
        <Canvas Id="frame" Canvas.Left="16" Canvas.Top="8" Width="100" Height="68" ClipToBounds="true">
            <Canvas Id="surface" Canvas.Left="8" Canvas.Top="2" Width="96" Height="64">
                <Border Width="96" Height="64" Background="#112233"/>
            </Canvas>
        </Canvas>
    </Canvas></Window>)");
    auto frame = app.findFleckNode("frame"), surface = app.findFleckNode("surface");
    surface.setRenderTransform({1,0,0,1,8,0});
    ui_size measured{};
    unsigned density = 0;
    auto ink = red;
    surface.setRenderCallback([&](DrawingContext& draw) {
        measured = draw.size();
        density = draw.dpi();
        draw.fillRectangle({-10,0,120,16}, ink);
        draw.pushClip({6,2,14,12});
        draw.fillRectangle({0,0,48,16}, blue);
        draw.popClip();
        draw.fillEllipse({24,18,12,12}, green);
        draw.drawRectangle({38,18,18,12}, white, 2, 2);
        draw.drawEllipse({60,18,18,12}, white, 2);
        draw.drawLine({8,40}, {44,40}, white, 4);
        const uint8_t rgba[] = {255,255,0,255, 0,255,255,255};
        draw.drawImage({56,36,16,8}, rgba, 2, 1);
        draw.drawText({4,46,68,16}, "OK", white);
    });
    app.openWindow();
    for (unsigned dpi : {96u, 144u, 192u}) {
        CHECK(ui_host_resize(app.nativeHandle(), 400, 300, dpi) == UI_OK);
        app.poll(0);
        CHECK(density == dpi && measured.width == 96 && measured.height == 64);
        CHECK(std::abs(surface.toWindow({}).x - frame.toWindow({}).x - 16) < 1e-6);
        CHECK(pixel(app, surface, {12,8}, dpi) == blue.argb);
        CHECK(pixel(app, surface, {24,8}, dpi) == red.argb);
        CHECK(pixel(app, surface, {-4,8}, dpi) != red.argb); // node clip
        CHECK(pixel(app, surface, {90,8}, dpi) != red.argb); // ancestor clip
        CHECK(pixel(app, surface, {30,24}, dpi) == green.argb);
        CHECK(pixel(app, surface, {20,40}, dpi) == white.argb);
        CHECK(pixel(app, surface, {60,40}, dpi) == 0xffffff00);
        CHECK(pixel(app, surface, {68,40}, dpi) == 0xff00ffff);
        CHECK(pixel(app, surface, {39,24}, dpi) == white.argb);
        CHECK(pixel(app, surface, {48,24}, dpi) == 0xff112233);
        CHECK(pixel(app, surface, {69,19}, dpi) == white.argb);
        CHECK(pixel(app, surface, {69,24}, dpi) == 0xff112233);
#ifdef _WIN32
        // Test the ink's location without assuming exact DirectWrite coverage.
        bool text = false;
        for (int y = 46; y < 62; ++y) {
            for (int x = 28; x < 48; ++x) {
                if (pixel(app, surface, {double(x),double(y)}, dpi) != 0xff112233) text = true;
            }
        }
        CHECK(text && pixel(app, surface, {6,54}, dpi) == 0xff112233);
#endif
    }
    ink = green;
    surface.invalidateVisual();
    app.poll(0);
    CHECK(pixel(app, surface, {24,8}, 192) == green.argb);
    surface.clearRenderCallback();
    app.poll(0);
    CHECK(pixel(app, surface, {24,8}, 192) == 0xff112233);
}

static void fractional_layout()
{
    App app(UI_SOFTWARE, true);
    app.loadFleck(R"(<Window xmlns="urn:sunfleck:v1"><Canvas Id="parent">
        <Canvas Id="target" Canvas.Left="1" Canvas.Top="3" Width="101" Height="47"/>
    </Canvas></Window>)");
    auto node = app.findFleckNode("target"), parent = app.findFleckNode("parent");
    ui_size size{};
    unsigned calls = 0;
    node.setRenderCallback([&](DrawingContext& draw) {
        ++calls;
        size = draw.size();
        draw.pushClip({1,1,50,30});
        draw.pushClip({0,0,9,10});
        draw.fillRectangle({0,0,100,40}, red);
        draw.popClip();
        draw.popClip();
    });
    app.openWindow();
    auto* native = app.nativeHandle();
    CHECK(ui_host_resize(native, 480, 320, 144) == UI_OK);
    app.poll(0);
    CHECK(calls && size.width == 101 && size.height == 47);
    CHECK(pixel(app, node, {1,1}, 144) == red.argb);
    CHECK(pixel(app, node, {10,5}, 144) != red.argb);
    auto painted = calls;
    parent.remove(node);
    node.invalidateVisual();
    app.poll(0);
    CHECK(calls == painted);
    parent.append(node);
    node.setCanvasPosition(2,4);
    app.poll(0);
    CHECK(calls > painted && size.width == 101 && size.height == 47);
    CHECK(pixel(app, node, {1,1}, 144) == red.argb);
    CHECK(ui_host_set_render_mode(native, 1) == UI_OK);
    app.poll(0);
    const uint8_t* stream = nullptr;
    uint32_t bytes = 0;
    CHECK(ui_host_draw_commands(native, &stream, &bytes) == UI_OK && stream && bytes % 20 == 0);
    bool found = false;
    for (uint32_t i = 0; i < bytes; i += 20) {
        const auto* p = stream + i + 16;
        if (p[0] == 255 && !p[1] && !p[2] && p[3] == 255) found = true;
    }
    CHECK(found && pixel(app, node, {1,1}, 144) == red.argb);
}

static void lines()
{
    App app(UI_SOFTWARE, true);
    app.loadFleck(R"(<Window xmlns="urn:sunfleck:v1"><Border Id="target" Background="#000000"/></Window>)");
    auto node = app.findFleckNode("target");
    node.setRenderCallback([](DrawingContext& draw) {
        draw.drawLine({-500,-500}, {500,500}, red, 4);
        draw.drawLine({20,80}, {80,20}, blue, 4);
        draw.drawLine({120,60}, {120,10}, green, 6);
        draw.drawLine({156,34}, {156,34}, white, 8);
    });
    app.openWindow();
    CHECK(ui_host_resize(app.nativeHandle(), 320, 220, 96) == UI_OK);
    app.poll(0);
    CHECK(pixel(app, node, {12,12}) == red.argb);
    CHECK(pixel(app, node, {16,12}) == 0xff000000);
    CHECK(pixel(app, node, {50,50}) == blue.argb);
    CHECK(pixel(app, node, {20,79}) == blue.argb);
    CHECK(pixel(app, node, {120,8}) == green.argb);
    CHECK(pixel(app, node, {120,65}) == 0xff000000);
    CHECK(pixel(app, node, {156,34}) == white.argb);
}

static void window_scale()
{
    App app(UI_SOFTWARE, true);
    app.loadFleck(R"(<Window xmlns="urn:sunfleck:v1"><Canvas/></Window>)");
    auto second = app.createWindow();
    ui_node* other = nullptr;
    unsigned density = 0;
    second.withContext([&] {
        app.loadFleck(R"(<Window xmlns="urn:sunfleck:v1"><Canvas>
            <Canvas Id="other" Canvas.Left="11" Canvas.Top="9" Width="101" Height="47"/>
        </Canvas></Window>)");
        auto node = app.findFleckNode("other");
        other = node.nativeHandle();
        node.setRenderCallback([&](DrawingContext& draw) {
            density = draw.dpi();
            draw.fillRectangle({0,0,60,40}, green);
        });
    });
    app.openWindow();
    second.open();
    CHECK(ui_host_resize(app.nativeHandle(), 600, 400, 144) == UI_OK);
    app.poll(0);
    ui_point inside{}, outside{}, local{};
    second.withContext([&] { CHECK(ui_node_to_window(other, {8,4}, &inside) == UI_OK); });
    CHECK(density == 96);
    CHECK(ui_node_to_window(other, {8,4}, &outside) == UI_OK);
    CHECK(inside.x == outside.x && inside.y == outside.y);
    CHECK(ui_node_from_window(other, inside, &local) == UI_OK && local.x == 8 && local.y == 4);
}

static void scroll_view()
{
    App app(UI_SOFTWARE, true);
    app.loadFleck(R"(<Window xmlns="urn:sunfleck:v1"><Canvas>
        <ScrollView Id="scroll" Canvas.Left="12" Canvas.Top="32" Width="140" Height="64">
            <Canvas Id="surface" Height="300"/>
        </ScrollView>
    </Canvas></Window>)");
    auto scroll = app.findFleckNode("scroll"), surface = app.findFleckNode("surface");
    surface.setRenderCallback([](DrawingContext& draw) {
        draw.fillRectangle({0,0,80,300}, red);
        draw.fillRectangle({0,80,80,16}, blue);
    });
    app.openWindow();
    CHECK(ui_host_resize(app.nativeHandle(), 320, 220, 96) == UI_OK);
    app.poll(0);
    auto start = surface.toWindow({12,12});
    CHECK(pixel(app, surface, {12,12}) == red.argb);
    scroll.scrollTo(0, 76);
    app.poll(0);
    CHECK(surface.toWindow({12,88}).y == start.y);
    CHECK(pixel(app, surface, {12,88}) == blue.argb);
    CHECK(pixel(app, surface, {12,54}) != red.argb);
}

#ifdef SUNFLECK_TEST_D3D11
// Exercise both the GPU rectangle path and the reference-composited upload
// used for mixed scenes. Read the swap chain instead of sampling the desktop.
static void compare_d3d11()
{
    struct CaptureWindow {
        HWND handle = CreateWindowExW(0,L"STATIC",L"Sunfleck drawing regression",WS_OVERLAPPEDWINDOW,
            0,0,320,180,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
        ~CaptureWindow() { if (handle) DestroyWindow(handle); }
    } window;
    D3d11Surface gpu;
    CHECK(window.handle && gpu.open(window.handle));
    App app(UI_SOFTWARE, true);
    auto node = app.createNode(UI_CANVAS);
    app.setRoot(node);
    for (bool mixed : {false, true}) {
        node.setRenderCallback([mixed](DrawingContext& draw) {
            draw.fillRectangle({0,0,160,80}, white);
            draw.pushClip({4,6,50,25});
            draw.fillRectangle({0,0,80,30}, blue);
            draw.popClip();
            if (!mixed) return;
            draw.fillEllipse({72,10,38,36}, red);
            draw.drawLine({0,80}, {120,22}, green, 3);
            draw.drawText({16,44,64,24}, "GPU", blue);
            const uint8_t rgba[] = {255,215,0,150};
            draw.drawImage({112,18,32,30}, rgba, 1, 1);
        });
        auto mark = AdornerLayer::add(node, [](DrawingContext& draw) {
            draw.fillRectangle({20,10,10,10}, red);
        });
        std::vector<FillRectCommand> commands;
        std::vector<ui_node*> hits, scroll;
        render_tree(*node.nativeHandle(), {0,0,160,80}, builtin_palette(UI_BUILTIN_FLUENT_2,false,false),
            builtin_themes[0].shape, 96, nullptr, false, false, nullptr, nullptr, commands, hits, scroll);
        CHECK(std::any_of(commands.begin(), commands.end(), [](const auto& c) { return c.software_layer; }) == mixed);
        std::vector<uint8_t> pixels;
        rasterize(pixels, 160, 80, commands);
        CHECK(pixels.size() == 160 * 80 * 4 && pixels[(12*160+10)*4] == 0 && pixels[(12*160+10)*4+2] == 255);
        CHECK(pixels[(12*160+24)*4] == 255 && pixels[(12*160+24)*4+2] == 0);
        CHECK(gpu.present(160, 80, commands));
        CHECK(gpu.captured == pixels);
    }
}
#endif

static void desktop(ui_renderer renderer)
{
    unsigned calls = 0;
    App app(renderer);
    app.loadFleck(R"(<Window xmlns="urn:sunfleck:v1" Title="Sunfleck DrawingContext" Width="320" Height="180">
        <Canvas Id="surface"/></Window>)");
    auto node = app.findFleckNode("surface");
    node.setRenderCallback([&](DrawingContext& draw) {
        ++calls;
        draw.fillRectangle({4,4,160,60}, blue);
        draw.drawText({4,4,160,60}, "Sunfleck", white);
        draw.drawLine({4,78},{164,98}, green, 3);
    });
    app.openWindow();
    app.poll(0);
    auto first = calls;
    node.invalidateVisual();
    app.poll(0);
    CHECK(first && calls > first);
    auto second = calls;
    node.clearRenderCallback();
    app.poll(0);
    CHECK(calls == second);
}

static void visibility()
{
    App app(UI_SOFTWARE, true);
    app.loadFleck(R"(<Window xmlns="urn:sunfleck:v1"><Border Background="#000000">
        <Border Id="target" Background="#112233" Opacity="0.5"/>
    </Border></Window>)");
    auto node = app.findFleckNode("target");
    unsigned calls = 0;
    node.setRenderCallback([&](DrawingContext& draw) {
        ++calls;
        draw.fillRectangle({0,0,30,30}, red);
    });
    app.openWindow();
    CHECK(ui_host_resize(app.nativeHandle(), 320, 200, 96) == UI_OK);
    app.poll(0);
    const auto painted = calls;
    CHECK(painted > 0);
    const auto color = pixel(app, node, {12,12});
    CHECK(color == 0xff800000 || color == 0xff7f0000); // one opacity layer over black
    app.poll(0);
    CHECK(calls == painted);
    ui_binding_value state{};
    state.kind = UI_VALUE_ENUM;
    for (auto mode : {UI_HIDDEN, UI_COLLAPSED}) {
        state.integer = mode;
        node.setPropertyValue(UI_PROPERTY_VISIBILITY, state);
        node.invalidateVisual();
        app.poll(0);
        CHECK(calls == painted);
    }
    node.clearProperty(UI_PROPERTY_VISIBILITY);
    app.poll(0);
    CHECK(calls > painted && pixel(app, node, {12,12}) == color);
}

static void failures()
{
    App app(UI_SOFTWARE, true);
    app.loadFleck(R"(<Window xmlns="urn:sunfleck:v1"><Border Id="target" Background="#112233"/></Window>)");
    auto node = app.findFleckNode("target");
    auto* native = app.nativeHandle();
    app.openWindow();
    CHECK(ui_host_resize(native, 320, 200, 96) == UI_OK);
    app.poll(0);
    const auto original = pixel(app, node, {12,12});
    auto rejected = [&](auto fail, ui_result expected) {
        node.setRenderCallback([fail](DrawingContext& draw) {
            draw.fillRectangle({0,0,30,30}, red);
            fail(draw);
        });
        CHECK(ui_app_poll(native, 0) == expected);
        CHECK(pixel(app, node, {12,12}) == original);
    };
    rejected([](DrawingContext& draw) { draw.pushClip({0,0,10,10}); }, UI_ERROR_INVALID_STATE);
    rejected([](DrawingContext& draw) { draw.popClip(); }, UI_ERROR_INVALID_STATE);
    rejected([](DrawingContext& draw) {
        for (int i = 0; i < 65; ++i) draw.pushClip({0,0,10,10});
    }, UI_ERROR_INVALID_STATE);
    rejected([](DrawingContext& draw) { draw.drawLine({},{},red,0); }, UI_ERROR_INVALID_ARGUMENT);
    rejected([](DrawingContext& draw) { draw.drawText({0,0,5,5},"\xff",red); }, UI_ERROR_INVALID_ARGUMENT);
    rejected([](DrawingContext& draw) {
        const uint8_t truncated[] = {0,0,0};
        draw.drawImage({0,0,10,10}, truncated, 1, 1);
    }, UI_ERROR_INVALID_ARGUMENT);
    rejected([](DrawingContext& draw) {
        draw.fillRectangle({0,0,std::numeric_limits<double>::quiet_NaN(),10}, red);
    }, UI_ERROR_INVALID_ARGUMENT);
    rejected([](DrawingContext&) { throw std::runtime_error("paint"); }, UI_ERROR_INVALID_STATE);

    ui_result workerResult = UI_OK;
    ui_render_callback callback{};
    callback.struct_size = sizeof(callback);
    callback.version = 1;
    callback.context = &workerResult;
    callback.render = [](void* context, ui_drawing_context* draw, ui_size, uint32_t) {
        std::thread worker([&] {
            *static_cast<ui_result*>(context) = ui_drawing_fill_rectangle(draw, {0,0,30,30}, blue, 0);
        });
        worker.join();
        ui_drawing_fill_rectangle(draw, {0,0,30,30}, red, 0);
        return UI_EXITED;
    };
    CHECK(ui_node_set_render_callback(node.nativeHandle(), &callback) == UI_OK);
    CHECK(ui_app_poll(native, 0) == UI_ERROR_INVALID_STATE);
    CHECK(workerResult == UI_ERROR_WRONG_THREAD && pixel(app, node, {12,12}) == original);

    ui_result clear = UI_OK, invalidate = UI_OK, poll = UI_OK;
    node.setRenderCallback([&](DrawingContext& draw) {
        clear = ui_node_set_render_callback(node.nativeHandle(), nullptr);
        invalidate = ui_node_invalidate_visual(node.nativeHandle());
        poll = ui_app_poll(native, 0);
        draw.fillRectangle({0,0,30,30}, green);
    });
    app.poll(0);
    CHECK(clear == UI_ERROR_INVALID_STATE && invalidate == UI_ERROR_INVALID_STATE && poll == UI_ERROR_INVALID_STATE);
    CHECK(pixel(app, node, {12,12}) == green.argb);
}

static void lifetime()
{
    int released = 0, calls = 0;
    ui_render_callback callback{};
    callback.struct_size = sizeof(callback);
    callback.version = 1;
    callback.render = [](void*, ui_drawing_context*, ui_size, uint32_t) { return UI_OK; };
    callback.context = &released;
    callback.release = [](void* context) { ++*static_cast<int*>(context); };
    {
        App app(UI_SOFTWARE, true);
        constexpr auto initial = R"(<Window xmlns="urn:sunfleck:v1"><Grid><Button Id="item"/></Grid></Window>)";
        app.loadFleck(initial);
        auto node = app.findFleckNode("item");
        auto* handle = node.nativeHandle();
        for (auto kind : {UI_POPUP, UI_DIALOG, UI_TAB_ITEM, UI_RUN, UI_SPAN}) {
            auto special = app.createNode(kind);
            CHECK(ui_node_set_render_callback(special.nativeHandle(), &callback) == UI_ERROR_UNSUPPORTED);
        }
        CHECK(released == 0);
        auto invalid = callback;
        invalid.version = 2;
        CHECK(ui_node_set_render_callback(handle, &invalid) == UI_ERROR_VERSION_MISMATCH);
        invalid = callback;
        invalid.render = nullptr;
        CHECK(ui_node_set_render_callback(handle, &invalid) == UI_ERROR_INVALID_ARGUMENT && released == 0);
        CHECK(ui_node_set_render_callback(handle, &callback) == UI_OK);
        node.clearRenderCallback();
        node.clearRenderCallback();
        CHECK(released == 1);
        CHECK(ui_node_set_render_callback(handle, &callback) == UI_OK);
        auto state = std::make_shared<int>(0);
        std::weak_ptr<int> retained = state;
        node.setRenderCallback([state](DrawingContext&) { ++*state; });
        state.reset();
        CHECK(released == 2 && !retained.expired());
        app.openWindow();
        app.poll(0);
        CHECK(!retained.expired());
        calls = *retained.lock();
        CHECK(calls > 0);
        app.refreshFleck(R"(<Window xmlns="urn:sunfleck:v1"><Grid><Button Id="item" Content="Save"/></Grid></Window>)");
        app.poll(0);
        CHECK(app.findFleckNode("item").nativeHandle() == handle && !retained.expired() && *retained.lock() > calls);
        app.refreshFleck(R"(<Window xmlns="urn:sunfleck:v1"><Grid><TextBlock Id="item" Text="Saved"/></Grid></Window>)");
        CHECK(retained.expired());
        CHECK(ui_node_set_render_callback(app.findFleckNode("item").nativeHandle(), &callback) == UI_OK);
    }
    CHECK(released == 3);
}

int main(int argc, char** argv) try {
    if (argc == 2) {
        const bool gpu = std::string(argv[1]) == "--d3d11";
        desktop(gpu ? UI_D3D11 : UI_SOFTWARE);
#ifdef SUNFLECK_TEST_D3D11
        if (gpu) compare_d3d11();
#endif
        return 0;
    }
    primitives();
    fractional_layout();
    lines();
    window_scale();
    scroll_view();
    visibility();
    failures();
    lifetime();
    return 0;
} catch (const std::exception& error) {
    std::fprintf(stderr, "Drawing context: %s\n", error.what());
    return 1;
}
