#include <sunfleck/ui.hpp>
#include "../src/ui_tree.h"
#include "../src/dwrite_text.h"
#include "../src/input/hosted_text.h"
#include "../src/input/text_navigation.h"
#include <algorithm>
#include <array>
#include <iostream>
#include <stdexcept>

static void check(bool ok, const char* message)
{
    if (!ok) throw std::runtime_error(message);
}

// Compare only text pixels, away from the blinking caret at either edge.
static std::vector<uint8_t> ink(ui_app* app, const ui_host_text_state& view)
{
    uint32_t w, h;
    const auto* data = ui_app_pixels(app, &w, &h);
    const int left = view.text_left + 16, right = view.text_right - 16;
    check(data && left >= 0 && right <= int(w) && left < right && view.text_top >= 0 &&
          view.text_bottom <= int(h) && view.text_top < view.text_bottom, "Visible software frame");
    std::vector<uint8_t> pixels;
    for (int y = view.text_top; y < view.text_bottom; ++y) {
        const auto* row = data + size_t(y) * w * 4;
        pixels.insert(pixels.end(), row + left * 4, row + right * 4);
    }
    return pixels;
}

static void exercise(unsigned dpi, bool multiline, bool wrap)
{
    constexpr uint32_t count = 81920, middle = count / 2;
    // Unique records prevent a cache of identical chunks from masking a full reflow.
    // Include an uninterrupted word to force emergency wrapping at visual line ends.
    std::string text;
    for (int i = 0; i < 5120; ++i) {
        text += std::to_string(10000 + i);
        text += multiline && !wrap ? " abcde fgh " : "ABCDEFGHIJK";
    }
    check(text.size() == count, "Synthetic paragraph length");
    sunfleck::App window(UI_SOFTWARE, true);
    window.loadFleck(std::string("<Window xmlns='urn:sunfleck:v1' Width='580' Height='180'>"
                                "<TextBox Id='editor' FontFamily='Consolas' FontSize='14' LineHeight='20' ") +
                     (multiline ? "Height='160' AcceptsReturn='true' " : "Height='44' ") +
                     (wrap ? "TextWrapping='Wrap'" : "TextWrapping='NoWrap'") + "/></Window>");
    auto* editor = window.findFleckNode("editor").nativeHandle();
    auto* app = window.nativeHandle();
    ui_host_text_state state{};
    state.struct_size = sizeof(state);
    state.version = 1;
    const auto frame = [&] {
        check(ui_app_poll(app, 0) == UI_OK, "Draw paragraph");
        check(ui_host_text_read(app, &state) == UI_OK && state.active && bool(state.multiline) == multiline,
              "Read active editor");
    };
    const auto hit = [&](int x, int y, uint32_t index) {
        uint32_t offset = UINT32_MAX;
        check(ui_host_text_hit_test(app, state.session, state.revision, x, y + int(state.line_height) / 2,
                                    &offset) == UI_OK && offset == index, "Hit returns original UTF-16 position");
    };
    const auto update = [&](uint32_t first, uint32_t last, bool backward = false) {
        check(ui_host_text_update(app, state.session, state.revision, text.data(), uint32_t(text.size()),
                                  first, last, backward) == UI_OK, "Move caret or commit edit");
        frame();
        check(std::string_view(state.text, state.text_size) == text && state.selection_start == first &&
              state.selection_end == last && bool(state.selection_backward) == backward, "Full text and selection");
        check(state.caret_x >= state.text_left && state.caret_x <= state.text_right &&
              state.caret_y >= state.text_top && state.caret_y < state.text_bottom, "Caret revealed");
        hit(state.caret_x, state.caret_y, backward ? first : last);
    };
    const auto resize = [&](unsigned width) {
        check(ui_host_resize(app, width * dpi / 96, 180 * dpi / 96, dpi) == UI_OK, "Resize paragraph");
    };
    const auto scroll = [&] { return wrap ? state.scroll_y : state.scroll_x; };
    const auto prefix = text.substr(0, 960);
    check(ui_node_set_text(editor, prefix.c_str()) == UI_OK, "Set single-layout reference");
    window.openWindow();
    resize(580);
    check(ui_app_poll(app, 0) == UI_OK && ui_host_focus(app, 1) == UI_OK &&
          ui_host_key_event(app, UI_HOST_TAB, 0) == UI_OK, "Focus editor");
    frame();
    check(ui_host_text_update(app, state.session, state.revision, prefix.data(), uint32_t(prefix.size()),
                              0, 0, 0) == UI_OK, "Show reference head");
    frame();
    const auto reference = ink(app, state);
    const auto initial_scroll = scroll(); // Line spacing can offset the first caret.
    check(*std::min_element(reference.begin(), reference.end()) != *std::max_element(reference.begin(), reference.end()),
          "Reference glyphs present");
    windows_text::reset_layout_stats();
    update(0, 0);
    const auto initial = windows_text::layout_stats();
    std::cout << (wrap ? "wrap" : multiline ? "multiline-nowrap" : "single") << " dpi=" << dpi
              << " length=" << count << " layouts=" << initial.layouts << " max=" << initial.max_units
              << " total=" << initial.total_units << '\n';
    check(initial.layouts && initial.max_units < 16384 && initial.total_units < count / 2, "First frame must not shape the entire paragraph");
    check(scroll() == initial_scroll && ink(app, state) == reference, "Head matches single-layout pixels");

    update(middle, middle);
    const int middle_scroll = scroll();
    const auto center = ink(app, state);
    check(middle_scroll > 1000 && center != reference, "Middle glyphs visible");
    const auto* previous = text_navigation::locate(editor->text_stops, {middle - 1, false});
    check(previous, "Previous character retained at middle");
    hit(previous->x, previous->y, middle - 1);
    if (wrap) {
        const auto next = text_navigation::move(editor->text_stops, {middle, true}, 0, -1, false);
        check(next && next->index < middle && middle - next->index < 120, "Navigate to preceding visual line");
    } else {
        check(editor->editor_pages->partial_line(), "Middle does not shape the unseen suffix");
        update(count, count);
        update(middle, middle);
        const auto start = text_navigation::move(editor->text_stops, {middle, true}, -1, 0, false, true);
        const auto end = text_navigation::move(editor->text_stops, {middle, true}, 1, 0, false, true);
        check(start && end && !start->index && end->index == count, "Home and End span the entire line");
    }

    update(middle - 18000, middle, false);
    check(ink(app, state) != center, "Selection paints visible part of a long range");
    update(middle - 18000, middle, true);
    check(hosted_text::encode(editor->selected_text()) == text.substr(middle - 18000, 18000),
          "Backward selection crosses chunks without inserted breaks");
    text.replace(middle - 18000, 18000, "replacement");
    update(middle - 18000 + 11, middle - 18000 + 11);

    // Put a combining sequence across a common chunk boundary.
    constexpr uint32_t edge = 32768;
    text.replace(edge - 1, 2, "e\xcc\x81");
    check(ui_host_text_update(app, state.session, state.revision, text.data(), uint32_t(text.size()),
                              edge, edge, 0) == UI_ERROR_INVALID_ARGUMENT, "Reject a caret inside a grapheme");
    update(edge + 1, edge + 1);
    auto end = uint32_t(editor->text.size());
    update(end, end);
    const auto tail = ink(app, state);
    const int limit = scroll();
    check(limit > middle_scroll && tail != center, "Scroll to end of edited paragraph");
    resize(400);
    frame();
    update(end, end);
    check(scroll() > limit, "Narrower viewport recomputes the scroll range");
    check(windows_text::layout_stats().max_units < 16384, "Bound shaping during edits, navigation and resize");

    for (int i = 0; i < 3; ++i) {
        const auto before = ink(app, state);
        windows_text::reset_layout_stats();
        text += "APPENDED";
        end += 8;
        update(end, end);
        const auto added = windows_text::layout_stats();
        check(added.max_units < 16384 && added.total_units < end, "Append reuses unaffected prefix");
        check(before != ink(app, state), "Append changes displayed text");
        if (!i) std::cout << "append max=" << added.max_units << " total=" << added.total_units << '\n';
    }
    update(0, 0);
    check(scroll() == initial_scroll, "Return to first character");
}

// Use one full DirectWrite layout solely as a geometry oracle. Its original
// coordinates should agree with every viewport, regardless of scrolling.
static void compare_paragraph(bool wrap, int64_t alignment)
{
    TextFormat format;
    format.size = 16;
    format.line_height = 24;
    format.wrapping = wrap ? UI_TEXT_WRAP : UI_TEXT_NO_WRAP;
    format.alignment = alignment;
    TextFormatScope scope(format);
    constexpr size_t accent = 2047, emoji = 4093;
    std::wstring text(accent, L'M');
    text += L"e\u0301";
    text.resize(emoji, L'\u6587');
    text += L"\U0001f469\u200d\U0001f4bb ABC \u4e2d\u6587 ";
    const auto rtl = text.size();
    for (int i = 0; i < 720; ++i) text += L"\u05d0\u05d1\u05d2";
    text += L" end \u5c3e";

    const layout::Box box{0, 0, 356, 120};
    const layout::Rect bounds = box;
    std::vector<FillRectCommand> commands;
    std::vector<TextStop> full, visible;
    EditorGeometry reference{full, 0, false};
    windows_text::append(commands, bounds, bounds, {0, 0, 0, 255}, 96, text.c_str(), false, &reference, 0, &box);
    std::vector<std::array<const TextStop*, 2>> edges(text.size() + 1);
    for (const auto& stop : full) edges.at(stop.index)[stop.trailing] = &stop;
    check(!edges[accent + 1][0] && !edges[emoji + 2][0] && !edges[emoji + 3][0],
          "DirectWrite reference respects grapheme boundaries");

    EditorPages pages;
    const auto compare = [&](size_t index, bool trailing) {
        const auto* anchor = edges.at(index)[trailing];
        check(anchor, "Expected reference caret");
        HostedEditor view;
        view.first = view.last = view.caret = index;
        view.reveal = false;
        view.scroll_x = wrap ? 0 : anchor->x - bounds.right / 2;
        view.scroll_y = wrap ? anchor->y - 48 : 0;
        EditorGeometry editor{visible, index, true, &view};
        editor.trailing = trailing;
        commands.clear();
        pages.draw(text, 96, box, bounds, commands, {0, 0, 0, 255}, editor);
        const auto matches = [&](const TextStop& expected, int x, int y) {
            return std::abs(x + view.scroll_x - expected.x) <= 1 && std::abs(y + view.scroll_y - expected.y) <= 1;
        };
        if (commands.empty() || !matches(*anchor, view.caret_x, view.caret_y)) {
            std::cerr << "wrap=" << wrap << " alignment=" << alignment << " index=" << index
                      << " trailing=" << trailing << " expected=" << anchor->x << ',' << anchor->y
                      << " got=" << view.caret_x + view.scroll_x << ',' << view.caret_y + view.scroll_y << '\n';
            throw std::runtime_error("Paged caret differs from full layout");
        }
        for (const auto& stop : visible)
            check(edges.at(stop.index)[stop.trailing], "No synthetic stop inside a grapheme");
        size_t checked = 0;
        for (const auto& stop : full) {
            const auto x = stop.x - view.scroll_x, y = stop.y - view.scroll_y;
            if (x < 1 || x >= bounds.right - 1 || y < 0 || y >= bounds.bottom) continue;
            const auto* found = text_navigation::locate(visible, {stop.index, stop.trailing});
            if (!found || found->trailing != stop.trailing || found->rtl != stop.rtl ||
                !matches(stop, found->x, found->y)) {
                std::cerr << "wrap=" << wrap << " alignment=" << alignment << " caret=" << index
                          << " stop=" << stop.index << " trailing=" << stop.trailing << " expected=" << x << ',' << y;
                if (found) std::cerr << " got=" << found->x << ',' << found->y;
                std::cerr << '\n';
                throw std::runtime_error("Visible UTF-16 edge differs from full layout");
            }
            ++checked;
        }
        check(checked > 0, "Compared visible glyphs");
    };
    compare(0, false);
    compare(accent, false);
    compare(emoji + 5, true);
    compare(rtl, false);
    compare(rtl, true);
    compare(rtl + 2048, false);
    compare(text.size(), true);
    if (wrap) {
        check(pages.pages.size() > 2, "Several wrapped pages");
        const auto boundary = pages.pages[1].start;
        const auto& pair = edges.at(boundary);
        check(pair[0] && pair[1] && pair[0]->y > pair[1]->y, "Page begins at an actual soft break");
        compare(boundary, true);
        compare(boundary, false);
    }
}

static void manual_scroll_and_append()
{
    TextFormat format;
    format.wrapping = UI_TEXT_NO_WRAP;
    TextFormatScope scope(format);
    std::wstring text;
    for (int i = 0; i < 10000; ++i)
        text += L"\u6587" + std::to_wstring(10000 + i) + L"ab";
    const layout::Box box{0, 0, 500, 80};
    std::vector<FillRectCommand> commands;
    std::vector<TextStop> stops;
    HostedEditor view;
    EditorGeometry editor{stops, 0, true, &view};
    EditorPages pages;
    const auto draw = [&] {
        commands.clear();
        pages.draw(text, 96, box, box, commands, {0,0,0,255}, editor);
        check(!commands.empty(), "Draw mixed-script line");
    };
    draw();
    check(pages.partial_line(), "Defer unseen CJK suffix");
    const auto edge = pages.pages.front().tiles.front().end;
    view.scroll_x = 32000;
    view.reveal = false;
    draw();
    const auto* sample = text_navigation::nearest(stops, 250, 8, 16);
    check(view.scroll_x == 32000 && sample && sample->index > edge, "Scroll extends the partial line");
    editor.index = edge;
    view.scroll_x = 180000;
    draw();
    const auto left = text_navigation::move(stops, {edge,false}, -1, 0, false);
    const auto right = text_navigation::move(stops, {edge,false}, 1, 0, false);
    check(left && right && left->index == edge - 1 && right->index == edge + 1,
          "Offscreen arrows traverse adjacent tiles");
    editor.index = text.size();
    view.reveal = true;
    draw();
    check(!pages.partial_line(), "Explicit jump measures the tail");
    windows_text::reset_layout_stats();
    text += L"\u5c3e";
    editor.index = text.size();
    view.reveal = true;
    draw();
    check(windows_text::layout_stats().total_units < 16384, "Retain non-ASCII horizontal prefix");
}

int main()
{
    try {
        manual_scroll_and_append();
        compare_paragraph(false, UI_TEXT_ALIGN_RIGHT);
        compare_paragraph(false, UI_TEXT_ALIGN_CENTER);
        compare_paragraph(true, UI_TEXT_ALIGN_CENTER);
        for (unsigned dpi : {96u, 144u}) {
            exercise(dpi, false, false);
            exercise(dpi, true, false);
            exercise(dpi, true, true);
        }
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
