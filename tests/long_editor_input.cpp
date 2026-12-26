#include <sunfleck/ui.hpp>
#include "../src/ui_tree.h"
#include "../src/input/hosted_text.h"
#include "../src/input/text_navigation.h"
#include <iostream>

static void check(bool ok, const char* message)
{
    if (!ok) throw std::runtime_error(message);
}

static std::vector<uint8_t> pixels(ui_app* app, int x, int y, int width, int height)
{
    uint32_t w = 0, h = 0;
    const auto* frame = ui_app_pixels(app, &w, &h);
    check(frame && x >= 0 && y >= 0 && x + width <= int(w) && y + height <= int(h), "Visible software pixels");
    std::vector<uint8_t> result;
    for (int row = y; row < y + height; ++row) {
        const auto* start = frame + 4 * (row * w + x);
        result.insert(result.end(), start, start + 4 * width);
    }
    return result;
}

static void exercise(unsigned dpi)
{
    // Every record spans two visual lines at the editor's own width, three if
    // incorrectly wrapped at the narrower outer viewport. Indices are UTF-16.
    std::string log;
    for (int i = 0; i < 540; ++i) {
        log += "row-" + std::to_string(1000 + i);
        for (int word = 0; word < 28; ++word) log += " " + std::string(4, char('A' + i % 26));
        log += '\n';
    }
    log += "final row";
    const auto stride = uint32_t(log.find('\n') + 1);
    const auto base = 200 * stride;
    const int line = 24 * dpi / 96;
    sunfleck::App window(UI_SOFTWARE, true);
    window.loadFleck("<Window xmlns='urn:sunfleck:v1' Width='520' Height='260'>"
                     "<ScrollView Id='outer' HorizontalScrollBarVisibility='Auto'>"
                     "<TextBox Id='editor' Width='740' Height='640' FontFamily='Consolas' FontSize='14' "
                     "LineHeight='24' AcceptsReturn='true' TextWrapping='Wrap'/></ScrollView></Window>");
    auto* app = window.nativeHandle();
    auto* outer = window.findFleckNode("outer").nativeHandle();
    auto* editor = window.findFleckNode("editor").nativeHandle();
    const auto frame = [&] {
        check(ui_app_poll(app, 0) == UI_OK, "Render editor frame");
        ui_host_text_state state{};
        state.struct_size = sizeof(state);
        state.version = 1;
        check(ui_host_text_read(app, &state) == UI_OK && state.active && state.multiline, "Active editor session");
        return state;
    };
    const auto stop = [&](uint32_t index, bool trailing = false) {
        const auto* at = text_navigation::locate(editor->text_stops, {index, trailing});
        check(at != nullptr, "Visible stop uses the original text index");
        return *at;
    };
    const auto reference = log.substr(base, 10 * stride);
    check(ui_node_set_text(editor, reference.c_str()) == UI_OK, "Set short reference");
    window.openWindow();
    check(ui_host_resize(app, 520 * dpi / 96, 260 * dpi / 96, dpi) == UI_OK, "Resize and set DPI");
    check(ui_scroll_to(outer, 24, 100) == UI_OK && ui_app_poll(app, 0) == UI_OK, "Clip top and left");
    check(ui_host_semantic_action(app, editor->debug_id, 0) == UI_OK, "Focus editor");
    auto state = frame();
    check(state.text_left < state.clip_left && state.text_top < state.clip_top &&
          state.text_right > state.clip_right && state.text_bottom > state.clip_bottom, "Four-sided external clip");
    const auto update = [&](const std::string& value, uint32_t index) {
        check(ui_host_text_update(app, state.session, state.revision, value.data(), uint32_t(value.size()),
                                  index, index, 0) == UI_OK, "Commit text and move caret");
        state = frame();
    };
    const auto hit = [&](TextStop at) {
        uint32_t offset = 0;
        check(ui_host_text_hit_test(app, state.session, state.revision, at.x, at.y + line / 2, &offset) == UI_OK &&
              offset == at.index, "Hit testing returns a global UTF-16 offset");
    };
    const auto sample = stop(3 * stride + 12);
    const auto leading = sample.y - state.text_top - 6 * line;
    check(leading >= 0 && leading < line / 2 && stop(3 * stride + 120).y == sample.y + line, "Full wrapping width");
    const auto expected = pixels(app, sample.x, sample.y, 200, 3 * line);
    check(*std::min_element(expected.begin(), expected.end()) != *std::max_element(expected.begin(), expected.end()),
          "Reference contains visible glyphs");

    update(log, 0);
    check(ui_host_text_scroll(app, state.session, state.revision, 0, 400 * line) == UI_OK, "Scroll inside editor");
    state = frame();
    const auto first = base + 3 * stride + 12, last = base + 4 * stride + 24;
    const auto a = stop(first), b = stop(last), wrap = stop(base + 3 * stride + 120);
    check(state.scroll_y == 400 * line && a.x == sample.x && a.y == sample.y && b.y == a.y + 2 * line &&
          wrap.y == a.y + line, "External and internal scroll are each applied once");
    check(pixels(app, a.x, a.y, 200, 3 * line) == expected, "Scrolled glyphs match the short reference");
    hit(a);
    hit(wrap);
    hit(b);
    const auto pointer = [&](ui_pointer_action action, TextStop at) {
        check(ui_host_pointer(app, action, at.x, at.y + line / 2) == UI_OK, "Pointer input");
    };
    pointer(UI_POINTER_DOWN, wrap);
    pointer(UI_POINTER_UP, wrap);
    state = frame();
    check(editor->caret == wrap.index && state.caret_x == wrap.x && state.caret_y == wrap.y, "Click on wrapped line");
    pointer(UI_POINTER_DOWN, b);
    pointer(UI_POINTER_MOVE, a);
    pointer(UI_POINTER_UP, a);
    state = frame();
    check(state.selection_start == first && state.selection_end == last && state.selection_backward &&
          state.caret_x == a.x && state.caret_y == a.y, "Backward drag across soft and hard breaks");
    check(hosted_text::encode(editor->selected_text()) == log.substr(first, last - first),
          "Copy range contains the original newline and no soft break");
    const auto selected = pixels(app, a.x + 4, a.y + 1, 1, 1);
    check(selected != pixels(app, a.x - 4, a.y + 1, 1, 1) && selected == pixels(app, b.x - 4, b.y + 1, 1, 1) &&
          selected != pixels(app, b.x + 4, b.y + 1, 1, 1), "Selection spans exactly the dragged columns");

    auto changed = log;
    changed.replace(first, last - first, "\xe4\xb8\xad\xe6\x96\x87"); // Two UTF-16 units.
    const ui_host_composition_range range{sizeof(range), 1, first + 2, first + 2, 0, first, first + 2};
    const auto revision = state.revision;
    check(ui_host_text_preview(app, state.session, revision, changed.data(), uint32_t(changed.size()), &range) == UI_OK,
          "Preview IME replacement");
    state = frame();
    const auto draft = stop(first + 2);
    check(state.revision == revision && std::string_view(state.text, state.text_size) == log &&
          state.caret_x == draft.x && state.caret_y == draft.y && draft.x > a.x && draft.y == a.y,
          "IME preview positions the caret without changing committed text");
    hit(draft);
    const auto underline = pixels(app, a.x, a.y - leading, draft.x - a.x, line);
    update(changed, first + 2);
    // The trailing CJK cluster may have different ascent from the following Latin text.
    const auto committed = stop(first + 2, true);
    check(std::string_view(state.text, state.text_size) == changed && !editor->hosted_editor.composing &&
          state.caret_x == draft.x && state.caret_y == committed.y &&
          pixels(app, a.x, a.y - leading, draft.x - a.x, line) != underline, "Commit removes IME underline in place");

    check(ui_scroll_to(outer, 0, 1e8) == UI_OK, "Show bottom edge of editor");
    const auto final = uint32_t(editor->text.size());
    update(changed, final);
    const auto tail = stop(final);
    check(state.scroll_y > 400 * line && state.caret_y == tail.y && tail.y < state.text_bottom && tail.y >= state.text_bottom - line &&
          state.text_bottom <= state.clip_bottom, "Auto-scroll reveals final row");
    hit(tail);
    check(ui_scroll_to(outer, 0, 0) == UI_OK, "Show top edge of editor");
    update(changed, 0);
    check(state.scroll_y >= 0 && state.scroll_y <= leading && state.caret_y >= state.text_top &&
          state.caret_y + state.scroll_y == state.text_top + leading && state.caret_x == state.text_left,
          "Auto-scroll returns to the first row");
    hit(stop(0));
}

int main()
{
    try {
        for (auto dpi : {96u, 144u}) exercise(dpi);
        std::cout << "Long editor scrolling, selection, hit testing and IME passed\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
