#include <sunfleck/property_model.hpp>
#include <cstdio>
#include <stdexcept>
#include <vector>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif

using namespace sunfleck;
#define CHECK(expr) do { if (!(expr)) throw std::runtime_error(#expr); } while (false)

namespace {
struct Trace {
    ui_node* root;
    ui_node* editor;
    std::vector<int> route;
    std::vector<ui_node*> gains, losses;
    unsigned consume = 0, last = 0, modifiers = 0;
    int stop = -1;
    bool repeat = false;
    unsigned submissions = 0;

    static int key(ui_node* sender, ui_node* source, ui_event_phase phase, unsigned key,
                   unsigned mods, uint32_t repeat, void* raw) {
        auto& t = *static_cast<Trace*>(raw);
        const int stage = int(phase) * 10 + (sender == t.root ? 1 : 2);
        t.route.push_back(source == t.editor ? stage : -stage);
        t.last = key;
        t.modifiers = mods;
        t.repeat = repeat != 0;
        return key == t.consume && t.stop == stage;
    }
    static int focus(ui_node*, ui_node*, ui_focus_action action, ui_event_phase, ui_node* other, void* raw) {
        auto& t = *static_cast<Trace*>(raw);
        (action == UI_FOCUS_GAINED ? t.gains : t.losses).push_back(other);
        return 0;
    }
    static void submit(ui_node*, void* raw) { ++static_cast<Trace*>(raw)->submissions; }
};

void headless()
{
    App app(UI_SOFTWARE, true);
    auto* native = app.nativeHandle();
    app.loadFleck(R"(<Window xmlns="urn:sunfleck:v1" Width="440" Height="320"><StackPanel Id="panel">
        <TextBox Id="field"/><Button Id="next" Content="Next"/>
        <Dialog Id="first"><Button Content="First"/></Dialog>
        <Dialog Id="second"><Button Content="Second"/></Dialog>
    </StackPanel></Window>)");
    auto root = app.findFleckNode("panel"), editor = app.findFleckNode("field"), next = app.findFleckNode("next");
    auto* node = editor.nativeHandle();
    Trace t{root.nativeHandle(), node};
    int writes = 0;
    std::string text = "start";
    PropertyModel model(app);
    model.property("Text", [&] { return text; }, [&](std::string v) { ++writes; text = v; });
    model.bind(editor, UI_PROPERTY_TEXT, "Text", UI_BIND_TWO_WAY, UI_UPDATE_LOST_FOCUS);
    CHECK(ui_node_set_action(node, Trace::submit, &t) == UI_OK);
    for (auto phase : {UI_EVENT_PREVIEW, UI_EVENT_DIRECT, UI_EVENT_BUBBLE}) {
        root.setKeyHandler(phase, Trace::key, &t);
        editor.setKeyHandler(phase, Trace::key, &t);
    }
    for (auto action : {UI_FOCUS_GAINED, UI_FOCUS_LOST})
        editor.setFocusHandler(action, UI_EVENT_DIRECT, Trace::focus, &t);
    app.openWindow();
    CHECK(ui_host_resize(native, 440, 320, 96) == UI_OK);
    CHECK(ui_host_focus(native, 1) == UI_OK);
    app.poll(0);
    editor.focus();
    editor.focus();
    CHECK(editor.hasFocus() && !next.hasFocus() && t.gains.size() == 1 && !t.gains.front());
    uint32_t handled = 55;
    CHECK(ui_host_key_down(native, 0, 0, 0, &handled) == UI_ERROR_INVALID_ARGUMENT);
    CHECK(ui_host_key_down(native, 'A', 8, 0, &handled) == UI_ERROR_INVALID_ARGUMENT);
    CHECK(ui_host_key_down(native, 'A', 0, 2, &handled) == UI_ERROR_INVALID_ARGUMENT);
    CHECK(ui_host_key_down(native, 'A', 0, 0, nullptr) == UI_ERROR_INVALID_ARGUMENT);
    CHECK(!app.hostKeyDown('a', UI_KEY_SHIFT, true));
    CHECK(t.route == std::vector<int>({1, 2, 12, 22, 21}) && t.last == 'A' && t.repeat && t.modifiers == UI_KEY_SHIFT);
    CHECK(editor.text() == "start");
    t.route.clear();
    t.consume = UI_KEY_TAB;
    t.stop = 1;
    CHECK(ui_host_key_event(native, UI_HOST_TAB, 0) == UI_OK && editor.hasFocus() && t.route == std::vector<int>({1}));
    t.route.clear();
    t.consume = UI_KEY_ENTER;
    t.stop = 12;
    CHECK(app.hostKeyDown(UI_KEY_ENTER) && t.submissions == 0 && t.route == std::vector<int>({1, 2, 12}));
    t.route.clear();
    CHECK(app.hostKeyDown('A', UI_KEY_CTRL) && editor.textSelection().end == 5);
    CHECK(t.route == std::vector<int>({1, 2, 12}));
    CHECK(app.hostKeyDown(UI_KEY_RIGHT) && editor.caretIndex() == 5);
    t.consume = 'Q';
    t.stop = 21;
    CHECK(app.hostKeyDown('Q'));
    root.setKeyHandler(UI_EVENT_BUBBLE, nullptr);
    CHECK(!app.hostKeyDown('Q'));
    ui_host_text_state state{};
    state.struct_size = sizeof(state);
    state.version = 1;
    CHECK(ui_host_text_read(native, &state) == UI_OK && state.active);
    const ui_host_composition_range preview{sizeof(preview), 1, 5, 5, 0, 0, 5};
    CHECK(ui_host_text_preview(native, state.session, state.revision, "draft", 5, &preview) == UI_OK);
    t.route.clear();
    CHECK(app.hostKeyDown(UI_KEY_ENTER) && app.hostKeyDown(UI_KEY_ESCAPE));
    CHECK(ui_host_key_gesture(native, UI_KEY_F8, 0, &handled) == UI_OK && handled);
    CHECK(ui_host_key_event(native, UI_HOST_TAB, 0) == UI_OK && editor.hasFocus());
    CHECK(t.route.empty() && t.submissions == 0 && writes == 0);
    CHECK(ui_host_text_update(native, state.session, state.revision, "done", 4, 4, 4, 0) == UI_OK);
    CHECK(app.hostKeyDown(UI_KEY_TAB));
    app.poll(0);
    app.poll(0);
    CHECK(next.hasFocus() && t.losses.size() == 1 && t.losses.back() == next.nativeHandle());
    CHECK(text == "done" && writes == 1);
    CHECK(app.hostKeyDown(UI_KEY_TAB, UI_KEY_SHIFT) && editor.hasFocus());
    CHECK(t.gains.size() == 2 && t.gains.back() == next.nativeHandle());
    CHECK(ui_host_focus(native, 0) == UI_OK && !editor.hasFocus());
    CHECK(ui_host_focus(native, 0) == UI_OK && t.losses.size() == 2 && !t.losses.back());
    CHECK(ui_host_focus(native, 1) == UI_OK && t.gains.size() == 3 && editor.hasFocus());
    CHECK(app.hostKeyDown(UI_KEY_ENTER) && t.submissions == 1);
    auto lower = app.findFleckNode("first"), upper = app.findFleckNode("second");
    lower.setValue(1);
    upper.setValue(1);
    app.poll(0);
    t.route.clear();
    CHECK(app.hostKeyDown(UI_KEY_ESCAPE) && !upper.value() && lower.value());
    CHECK(app.hostKeyDown(UI_KEY_ESCAPE, 0, true) && lower.value());
    CHECK(app.hostKeyDown(UI_KEY_ESCAPE) && !lower.value() && t.route.empty());
}

void refresh()
{
    App app(UI_SOFTWARE, true);
    const std::string page = "<Window xmlns='urn:sunfleck:v1'><StackPanel Id='root'>"
        "<TextBox Id='editor'/><Button Id='next'/></StackPanel></Window>";
    app.loadFleck(page);
    auto root = app.findFleckNode("root"), field = app.findFleckNode("editor");
    Trace t{root.nativeHandle(), field.nativeHandle()};
    t.consume = UI_KEY_ESCAPE;
    t.stop = 1;
    root.setKeyHandler(UI_EVENT_PREVIEW, Trace::key, &t);
    field.setFocusHandler(UI_FOCUS_GAINED, UI_EVENT_DIRECT, Trace::focus, &t);
    app.openWindow();
    CHECK(ui_host_focus(app.nativeHandle(), 1) == UI_OK);
    app.poll(0);
    app.refreshFleck(page);
    app.poll(0);
    app.findFleckNode("editor").focus();
    CHECK(t.gains.size() == 1 && app.hostKeyDown(UI_KEY_ESCAPE));
    CHECK(t.route == std::vector<int>({1}));
}

#ifdef _WIN32
void desktop()
{
    App app(UI_SOFTWARE);
    const auto title = "Sunfleck key route " + std::to_string(GetCurrentProcessId());
    app.loadFleck("<Window xmlns='urn:sunfleck:v1' Title='" + title +
        "' Width='420' Height='220'><StackPanel Id='panel'><TextBox Id='field'/>"
        "<Button Content='Next'/></StackPanel></Window>");
    auto root = app.findFleckNode("panel"), editor = app.findFleckNode("field");
    Trace t{root.nativeHandle(), editor.nativeHandle()};
    root.setKeyHandler(UI_EVENT_PREVIEW, Trace::key, &t);
    CHECK(ui_node_set_action(t.editor, Trace::submit, &t) == UI_OK);
    app.openWindow();
    app.poll(0);
    auto hwnd = FindWindowA("SunfleckPreview", title.c_str());
    CHECK(hwnd);
    SetFocus(hwnd);
    editor.focus();
    CHECK(editor.hasFocus());
    const auto post = [&](unsigned vk) {
        const auto down = LPARAM(1) | (LPARAM(MapVirtualKeyW(vk, MAPVK_VK_TO_VSC)) << 16);
        CHECK(PostMessageW(hwnd, WM_KEYDOWN, vk, down));
        CHECK(PostMessageW(hwnd, WM_KEYUP, vk, down | LPARAM(0xc0000000u)));
        for (int tick = 0; tick < 4; ++tick) app.poll(0);
    };
    t.consume = 'X';
    t.stop = 1;
    post('X');
    CHECK(t.last == 'X');
    CHECK(editor.text().empty());
    post('Y');
    CHECK(t.last == 'Y');
    CHECK(editor.text().size() == 1);
    t.route.clear();
    SendMessageW(hwnd, WM_IME_STARTCOMPOSITION, 0, 0);
    SendMessageW(hwnd, WM_KEYDOWN, VK_RETURN, 1);
    SendMessageW(hwnd, WM_IME_ENDCOMPOSITION, 0, 0);
    SendMessageW(hwnd, WM_KEYUP, VK_RETURN, LPARAM(0xc0000001u));
    CHECK(t.route.empty() && t.submissions == 0 && editor.hasFocus());
    post(VK_RETURN);
    CHECK(t.submissions == 1);
}
#endif
}

int main(int argc, char**) try {
#ifdef _WIN32
    if (argc > 1) desktop();
    else
#else
    (void)argc;
#endif
    {
        headless();
        refresh();
    }
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr, "Keyboard test failed: %s\n", e.what());
    return 1;
}
