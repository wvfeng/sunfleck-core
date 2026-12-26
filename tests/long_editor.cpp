#include <sunfleck/ui.hpp>
#include "../src/ui_tree.h"
#include "../src/dwrite_text.h"
#include "../src/input/text_navigation.h"
#include <iostream>

static void check(bool ok, const char* message)
{
    if (!ok) throw std::runtime_error(message);
}

static uint64_t frame(ui_app* app, const char* stage)
{
    const auto status = ui_app_poll(app, 0);
    if (status != UI_OK)
        throw std::runtime_error(std::string(stage) + " ui_app_poll error " + std::to_string(status));
    uint32_t width = 0, height = 0;
    const auto* data = ui_app_pixels(app, &width, &height);
    check(data && width && height, "Expected rendered pixels");
    uint64_t hash = 0;
    for (size_t i = 0; i < size_t(width) * height * 4; ++i) hash = hash * 31 + data[i];
    return hash;
}

static void visible(ui_node* node, bool show)
{
    ui_binding_value value{};
    value.kind = UI_VALUE_ENUM;
    value.integer = show ? UI_VISIBLE : UI_COLLAPSED;
    check(ui_node_set_property(node, UI_PROPERTY_VISIBILITY, &value) == UI_OK, "Change page");
}

static void nested(int rows)
{
    sunfleck::App app(UI_SOFTWARE, true);
    app.loadFleck("<Window xmlns='urn:sunfleck:v1' Width='1200' Height='300'>"
                  "<Grid Padding='0'><ScrollView Id='scroll'><Grid Padding='0' RowDefinitions='Auto'>"
                  "<TextBlock Id='measure' TextWrapping='Wrap' Opacity='0' FontSize='16'/>"
                  "<TextBox Id='editor' AcceptsReturn='true' TextWrapping='Wrap' FontSize='16'/>"
                  "</Grid></ScrollView><TextBlock Id='files' Text='Files' Visibility='Collapsed'/></Grid></Window>");
    auto* scroll = app.findFleckNode("scroll").nativeHandle();
    auto* block = app.findFleckNode("measure").nativeHandle();
    auto* editor = app.findFleckNode("editor").nativeHandle();
    auto* files = app.findFleckNode("files").nativeHandle();
    std::string log;
    for (int i = 0; i < rows; ++i) {
        const int count = rows == 500 ? 136 : (i % 4 ? 48 : 170);
        log += "row " + std::to_string(i) + " synthetic message " + std::string(count, 'm') + "\r\n";
    }
    log += "END";
    check(ui_node_set_text(block, log.c_str()) == UI_OK && ui_node_set_text(editor, log.c_str()) == UI_OK, "Set log");
    app.openWindow();
    auto* host = app.nativeHandle();
    for (unsigned dpi : {96u, 144u}) {
        if (dpi == 144) {
            visible(files, false);
            visible(scroll, true);
            check(ui_host_resize(host, 1420, 450, dpi) == UI_OK && ui_scroll_to(scroll, 0, 0) == UI_OK, "Resize");
        }
        const auto draw = [&](const char* stage) {
            const auto hash = frame(host, stage);
            const auto r = windows_text::last_raster();
            const auto b = editor->text_bounds, v = editor->visible;
            const auto width = std::min(b.right,v.right) - std::max(b.left,v.left);
            const auto height = std::min(b.bottom,v.bottom) - std::max(b.top,v.top);
            check(int64_t(b.right-b.left)*(b.bottom-b.top) > 16777216 && b.bottom-b.top > 18000,
                  "Unclipped editor exceeds the surface limit");
            check(width > 0 && height > 0 && r.mask_bytes == size_t(width)*height &&
                  r.color_bytes == 0 && r.alpha_bytes <= 3*r.mask_bytes, "Raster follows visible pixels");
            check(editor->editor_pages && editor->text_stops.size() < 12000, "Bounded hit geometry");
            return hash;
        };
        const auto first = draw("first");
        check(block->text_pages && scroll->scroll_limit > 18000, "Full measured extent");
        const auto* start = text_navigation::locate(editor->text_stops,{0,false});
        check(start && start->y >= editor->visible.top && start->y < editor->visible.bottom, "First line visible");
        std::cout << "rows=" << rows << " input=" << log.size() << " dpi=" << dpi << " height=" << editor->text_bounds.bottom - editor->text_bounds.top
                  << " mask=" << windows_text::last_raster().mask_bytes << " bytes\n";
        check(ui_scroll_to(scroll, 0, scroll->scroll_limit * 48 / dpi) == UI_OK, "Scroll to middle");
        const auto middle = draw("middle");
        const auto* hit = text_navigation::nearest(editor->text_stops, 50, 140, 20);
        check(hit && hit->index > log.size()/3 && hit->index < log.size()*2/3, "Middle original offset");
        check(ui_scroll_to(scroll, 0, 1e8) == UI_OK, "Scroll to end");
        const auto end = draw("end");
        const auto* tail = text_navigation::locate(editor->text_stops,{log.size(),true});
        check(tail && tail->y >= editor->visible.top && tail->y < editor->visible.bottom, "Last line visible");
        check(first != middle && middle != end && first != end, "Distinct scroll frames");
        visible(scroll, false);
        visible(files, true);
        check(frame(host, "files") != end, "Page switched");
    }
}

static void fixed(unsigned dpi, bool multiline)
{
    sunfleck::App app(UI_SOFTWARE, true);
    app.loadFleck(std::string("<Window xmlns='urn:sunfleck:v1' Width='520' Height='200'>"
                              "<TextBox Id='editor' FontFamily='Consolas' FontSize='14' ") +
                  (multiline ? "Height='180' AcceptsReturn='true' TextWrapping='Wrap'" : "Height='40'") +
                  "/></Window>");
    auto* host = app.nativeHandle();
    auto* node = app.findFleckNode("editor").nativeHandle();
    std::string text;
    for (int i = 0; i < 900; ++i) {
        text += "row " + std::to_string(1000+i) + " abcdefghijklmnopqrstuvwxyz ";
        if (multiline) text += "\r\n";
    }
    check(ui_node_set_text(node, text.c_str()) == UI_OK, "Initial text");
    app.openWindow();
    check(ui_host_resize(host, 520*dpi/96, 200*dpi/96, dpi) == UI_OK, "Fixed viewport DPI");
    frame(host, "fixed");
    check(ui_host_focus(host, 1) == UI_OK && ui_host_key_event(host, UI_HOST_TAB, 0) == UI_OK, "Tab to editor");
    frame(host, "focus");
    ui_host_text_state state{};
    state.struct_size = sizeof(state);
    state.version = 1;
    const auto read = [&] {
        check(ui_host_text_read(host, &state) == UI_OK && state.active &&
              std::string_view(state.text, state.text_size) == text, "Complete text snapshot");
    };
    read();
    const auto update = [&](uint32_t pos) {
        check(ui_host_text_update(host, state.session, state.revision, text.data(), uint32_t(text.size()),
                                  pos, pos, 0) == UI_OK, "Update fixed editor");
        const auto hash = frame(host, "fixed edit");
        read();
        check(state.selection_start == pos && state.selection_end == pos &&
              state.caret_x >= state.text_left && state.caret_x <= state.text_right &&
              state.caret_y >= state.text_top && state.caret_y < state.text_bottom, "Caret revealed");
        check(node->text_stops.size() < 5000, "Only visible and navigation stops");
        uint32_t hit = UINT32_MAX;
        check(ui_host_text_hit_test(host, state.session, state.revision, state.caret_x,
                                    state.caret_y + int(state.line_height)/2, &hit) == UI_OK && hit == pos,
              "Hit on revealed caret");
        return hash;
    };
    const auto head = update(0);
    check(!state.scroll_x && !state.scroll_y, "Initial scroll origin");
    uint32_t middle = uint32_t(text.size()/2);
    if (multiline) {
        check(node->editor_pages && node->editor_pages->pages.size() > 2, "Hard-break page index");
        const auto& pages = node->editor_pages->pages;
        middle = uint32_t(pages[pages.size()/2].start);
        check(text.substr(middle-2, 2) == "\r\n", "Never split CRLF");
        check(ui_host_text_update(host, state.session, state.revision, text.data(), uint32_t(text.size()),
                                  middle-1, middle-1, 0) == UI_ERROR_INVALID_ARGUMENT, "No caret inside CRLF");
        check(ui_host_text_scroll(host, state.session, state.revision, 0, 6000) == UI_OK, "Scroll away from caret");
        frame(host, "manual scroll");
        const auto next = text_navigation::move(node->text_stops, {0,false}, 0, 1, false);
        check(next && next->index == text.find('\n')+1, "Offscreen caret keeps its next line");
    }
    check(update(middle) != head, "Middle rendered");
    if (multiline) check(state.caret_x == state.text_left, "Page begins on the next line");
    const int offset = multiline ? state.scroll_y : state.scroll_x;
    check(offset > 1000, "Middle reached");
    if (!multiline) {
        // Keep the caret in the middle and scroll independently to the end.
        for (int i = 0; i < 10; ++i) {
            check(ui_host_text_scroll(host, state.session, state.revision, 32768, 0) == UI_OK, "Scroll horizontally");
            frame(host, "horizontal scroll");
            read();
        }
        const auto* last = text_navigation::locate(node->text_stops, {text.size(),true});
        check(last && last->x >= state.text_left && last->x < state.text_right, "Manual scroll reaches final cluster");
    }
    auto tail = update(uint32_t(text.size()));
    check((multiline ? state.scroll_y : state.scroll_x) > offset, "Far end reached");
    for (int i = 0; i < 12; ++i) {
        text += std::string("appended ") + std::to_string(i) + (multiline ? "\r\n" : " ");
        const auto result = update(uint32_t(text.size()));
        check(result != tail, "Appended text changes pixels");
        tail = result;
    }
    text = "short";
    update(uint32_t(text.size()));
    check(!node->editor_pages && !state.scroll_x && !state.scroll_y, "Shrink discards page geometry");
}

int main()
{
    try {
        nested(900);
        nested(500);
        for (unsigned dpi : {96u, 144u}) {
            fixed(dpi, true);
            fixed(dpi, false);
        }
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
