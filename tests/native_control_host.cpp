#include <sunfleck/ui.hpp>
#include <cmath>
#include <cstdio>
#include <stdexcept>
#include <string_view>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif

using namespace sunfleck;
#define CHECK(expr) do { if (!(expr)) throw std::runtime_error(std::to_string(__LINE__) + ": " #expr); } while (false)

static void headless()
{
    App app(UI_SOFTWARE, true);
    auto target = app.createNode(UI_CANVAS);
    app.setRoot(target);
    auto* node = target.nativeHandle();
    ui_native_control_backend backend = UI_NATIVE_CONTROL_WIN32_CHILD;
    void* handle = nullptr;
    CHECK(ui_app_get_native_control_backend(nullptr, &backend) == UI_ERROR_INVALID_ARGUMENT);
    CHECK(ui_app_get_native_control_backend(app.nativeHandle(), nullptr) == UI_ERROR_INVALID_ARGUMENT);
    CHECK(NativeControlHost::getBackend(app) == UI_NATIVE_CONTROL_NONE);
    CHECK(ui_node_attach_native_control(nullptr, node, UI_NATIVE_CONTROL_BORROWED) == UI_ERROR_INVALID_ARGUMENT);
    CHECK(ui_node_attach_native_control(node, nullptr, UI_NATIVE_CONTROL_BORROWED) == UI_ERROR_INVALID_ARGUMENT);
    CHECK(ui_node_detach_native_control(nullptr) == UI_ERROR_INVALID_ARGUMENT);
    CHECK(ui_node_get_native_control(nullptr, &handle) == UI_ERROR_INVALID_ARGUMENT);
    CHECK(ui_node_get_native_control(node, nullptr) == UI_ERROR_INVALID_ARGUMENT);
    CHECK(ui_node_attach_native_control(node, node, UI_NATIVE_CONTROL_BORROWED) == UI_ERROR_UNSUPPORTED);
    CHECK(ui_node_detach_native_control(node) == UI_ERROR_UNSUPPORTED);
    CHECK(ui_node_get_native_control(node, &handle) == UI_ERROR_UNSUPPORTED);
}

#ifdef _WIN32
static HWND create_edit(HWND parent)
{
    auto edit = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | ES_AUTOHSCROLL, 0, 0, 1, 1,
                                parent, nullptr, GetModuleHandleW(nullptr), nullptr);
    CHECK(edit);
    return edit;
}

static void geometry(HWND parent, HWND edit, Node target, double width, double height)
{
    CHECK(GetParent(edit) == parent && IsWindowVisible(edit));
    const auto dpi = GetDpiForWindow(parent);
    CHECK(dpi && GetDpiForWindow(edit) == dpi);
    auto px = [dpi](double dip) { return std::lround(dip * dpi / 96); };
    const auto start = target.toWindow({}), end = target.toWindow({width,height});
    RECT bounds{};
    CHECK(GetWindowRect(edit, &bounds));
    MapWindowPoints(nullptr, parent, reinterpret_cast<POINT*>(&bounds), 2);
    CHECK(bounds.left == px(start.x) && bounds.top == px(start.y));
    CHECK(bounds.right == px(end.x) && bounds.bottom == px(end.y));
}

static void clipping(HWND edit, bool scrolled)
{
    auto region = CreateRectRgn(0,0,0,0);
    CHECK(region);
    const auto dpi = GetDpiForWindow(edit);
    auto inside = [&](int x, int y) {
        return PtInRegion(region, MulDiv(x,dpi,96), MulDiv(y,dpi,96)) != 0;
    };
    CHECK(GetWindowRgn(edit, region) != ERROR);
    CHECK(inside(12,32) && !inside(136,32)); // The frame clips the right edge.
    CHECK(inside(12,4) == !scrolled); // The scroll viewport clips the top edge.
    DeleteObject(region);
}

static void desktop(ui_renderer renderer)
{
    App app(renderer);
    CHECK(NativeControlHost::getBackend(app) == UI_NATIVE_CONTROL_WIN32_CHILD);
    app.loadFleck(R"(<Window xmlns="urn:sunfleck:v1" Title="Sunfleck native control" Width="480" Height="260">
        <Canvas>
            <ScrollView Id="scroll" Canvas.Left="24" Canvas.Top="24" Width="204" Height="100">
                <Canvas Height="300">
                    <Canvas Id="frame" Canvas.Left="8" Canvas.Top="24" Width="132" Height="64" ClipToBounds="true">
                        <Border Id="target" Canvas.Left="12" Canvas.Top="8" Width="144" Height="48"/>
                    </Canvas>
                </Canvas>
            </ScrollView>
            <Canvas Id="other" Canvas.Left="260" Canvas.Top="56" Width="112" Height="84" ClipToBounds="true"/>
            <Button Id="next" Content="Next" Canvas.Left="260" Canvas.Top="150" Width="90"/>
            <Border Id="cover" Canvas.Left="80" Canvas.Top="60" Width="30" Height="24" Visibility="Hidden"/>
            <Dialog Id="modal" Width="220"><Button Content="Confirm"/></Dialog>
        </Canvas>
    </Window>)");
    auto target = app.findFleckNode("target"), frame = app.findFleckNode("frame");
    auto other = app.findFleckNode("other"), modal = app.findFleckNode("modal");
    auto scroll = app.findFleckNode("scroll");
    app.openWindow();
    app.poll(0);
    auto parent = static_cast<HWND>(app.currentWindow().nativeWindowHandle());
    CHECK(!NativeControlHost::getHandle(target));

    // A rejected ownership transfer must leave the caller's control alive.
    auto foreign = CreateWindowExW(0, L"STATIC", L"", WS_POPUP, 0, 0, 1, 1,
                                   nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    CHECK(foreign);
    auto wrong = create_edit(foreign);
    CHECK(ui_node_attach_native_control(target.nativeHandle(), wrong, UI_NATIVE_CONTROL_OWNED) != UI_OK);
    CHECK(IsWindow(wrong) && GetParent(wrong) == foreign && !NativeControlHost::getHandle(target));
    CHECK(DestroyWindow(foreign));

    auto edit = create_edit(parent);
    NativeControlHost::attach(target, edit);
    CHECK(ui_node_attach_native_control(target.nativeHandle(), edit, UI_NATIVE_CONTROL_BORROWED) == UI_ERROR_INVALID_STATE);
    CHECK(NativeControlHost::getHandle(target) == edit);
    app.poll(0);
    geometry(parent, edit, target, 144,48);
    clipping(edit, false);
    target.focus();
    app.poll(0);
    CHECK(target.hasFocus() && GetFocus() == edit);
    SendMessageW(edit, WM_CHAR, L'Z', 1);
    wchar_t text[8]{};
    CHECK(GetWindowTextW(edit, text, 8) == 1 && text[0] == L'Z');

    CHECK(PostMessageW(edit,WM_KEYDOWN,VK_TAB,0));
    app.poll(0);
    CHECK(GetFocus() == parent && app.findFleckNode("next").hasFocus());
    auto cover = app.findFleckNode("cover");
    ui_binding_value visible{};
    visible.kind = UI_VALUE_ENUM;
    visible.integer = UI_VISIBLE;
    cover.setPropertyValue(UI_PROPERTY_VISIBILITY,visible);
    app.poll(0);
    auto hole = CreateRectRgn(0,0,0,0);
    CHECK(hole && GetWindowRgn(edit,hole) != ERROR);
    CHECK(!PtInRegion(hole,MulDiv(48,GetDpiForWindow(edit),96),MulDiv(12,GetDpiForWindow(edit),96)));
    DeleteObject(hole);
    cover.clearProperty(UI_PROPERTY_VISIBILITY);
    frame.setEnabled(false);
    app.poll(0);
    CHECK(!IsWindowEnabled(edit));
    frame.setEnabled(true);
    ui_binding_value state{};
    state.kind = UI_VALUE_ENUM;
    state.integer = UI_HIDDEN;
    frame.setPropertyValue(UI_PROPERTY_VISIBILITY, state);
    app.poll(0);
    CHECK(!IsWindowVisible(edit));
    frame.clearProperty(UI_PROPERTY_VISIBILITY);
    app.poll(0);
    CHECK(IsWindowVisible(edit) && IsWindowEnabled(edit));
    modal.setValue(1);
    app.poll(0);
    CHECK(!IsWindowVisible(edit));
    modal.setValue(0);
    app.poll(0);
    CHECK(IsWindowVisible(edit));

    const auto before = target.toWindow({}).y;
    scroll.scrollTo(0, before - scroll.toWindow({}).y + 16);
    app.poll(0);
    CHECK(target.toWindow({}).y < before);
    geometry(parent, edit, target, 144,48);
    clipping(edit, true);
    target.moveTo(other);
    app.poll(0);
    CHECK(NativeControlHost::getHandle(target) == edit);
    geometry(parent, edit, target, 144,48);
    other.remove(target);
    app.poll(0);
    CHECK(!NativeControlHost::getHandle(target) && IsWindow(edit) && !IsWindowVisible(edit));
    auto region = CreateRectRgn(0,0,0,0);
    CHECK(region && GetWindowRgn(edit, region) == ERROR);
    DeleteObject(region);
    NativeControlHost::detach(target);
    other.append(target);
    NativeControlHost::attach(target, edit, UI_NATIVE_CONTROL_OWNED);
    app.poll(0);
    CHECK(IsWindowVisible(edit));
    target.detach();
    app.poll(0);
    CHECK(!IsWindow(edit) && !NativeControlHost::getHandle(target));

    // Keep the same renderer and window live while replacing the entire page.
    app.refreshFleck(R"(<Window xmlns="urn:sunfleck:v1" Width="360" Height="220">
        <Canvas><Canvas Id="mount" Width="120" Height="40"/></Canvas>
    </Window>)");
    app.poll(0);
    CHECK(parent == app.currentWindow().nativeWindowHandle());
    target = app.findFleckNode("mount");
    edit = create_edit(parent);
    NativeControlHost::attach(target, edit);
    app.poll(0);
    NativeControlHost::detach(target);
    NativeControlHost::detach(target);
    CHECK(IsWindow(edit) && !IsWindowVisible(edit) && !NativeControlHost::getHandle(target));
    NativeControlHost::attach(target, edit);
    app.poll(0);
    CHECK(DestroyWindow(edit));
    app.poll(0);
    CHECK(!NativeControlHost::getHandle(target));
    edit = create_edit(parent);
    NativeControlHost::attach(target, edit, UI_NATIVE_CONTROL_OWNED);
    app.refreshFleck(R"(<Window xmlns="urn:sunfleck:v1" Width="360" Height="220">
        <Canvas><Canvas Id="mount" Canvas.Left="20" Width="160" Height="44"/></Canvas>
    </Window>)");
    app.poll(0);
    target = app.findFleckNode("mount");
    CHECK(NativeControlHost::getHandle(target) == edit);
    geometry(parent, edit, target, 160,44);
    app.refreshFleck(R"(<Window xmlns="urn:sunfleck:v1" Width="360" Height="220">
        <Canvas><Border Id="mount" Width="160" Height="44"/></Canvas>
    </Window>)");
    app.poll(0);
    CHECK(!IsWindow(edit) && !NativeControlHost::getHandle(app.findFleckNode("mount")));
}
#endif

int main(int argc, char** argv) try {
    if (argc == 1) {
        headless();
        return 0;
    }
    const std::string_view mode = argv[1];
    CHECK(mode == "--window" || mode == "--d3d11");
#ifdef _WIN32
    CHECK(SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2));
    const auto renderer = mode == "--d3d11" ? UI_D3D11 : UI_SOFTWARE;
    desktop(renderer);
    return 0;
#else
    return 77;
#endif
} catch (const std::exception& error) {
    std::fprintf(stderr, "Native control host: %s\n", error.what());
    return 1;
}
