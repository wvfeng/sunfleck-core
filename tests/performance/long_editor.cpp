// One fresh process per scenario. Build with SUNFLECK_LAYOUT_SOURCE pointing
// to matching sources to include the actual number of retained hit stops.
#include <sunfleck/ui.hpp>
#ifdef SUNFLECK_COUNT_EDITOR_STOPS
#include "ui_tree.h"
#endif
#include <algorithm>
#include <chrono>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {
using Clock = std::chrono::steady_clock;
constexpr int warmup = 2, samples = 10;

double elapsed(Clock::time_point start) {
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

void check(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

void append_row(std::string& text, int row) {
    if (row) text += '\n';
    text += std::to_string(10000 + row) +
        " INFO worker completed request A0123456789, elapsed 0012 ms, next queue entry ready.";
}

void print(const char* name, const std::vector<double>& values) {
    std::cout << ",\"" << name << "\":[";
    for (size_t i = 0; i < values.size(); ++i) std::cout << (i ? "," : "") << values[i];
    std::cout << ']';
}
}

int main(int argc, char** argv) {
    try {
        if (argc != 2 || (std::string_view(argv[1]) != "3" && std::string_view(argv[1]) != "900"))
            throw std::invalid_argument("Expected 3 or 900 log rows");
        const int rows = std::stoi(argv[1]);
        std::string text;
        for (int i = 0; i < rows; ++i) append_row(text, i);
        const auto bytes = text.size();
        const auto start = Clock::now();
        sunfleck::App app(UI_SOFTWARE, true);
        auto* host = app.nativeHandle();
        app.loadFleck("<Window xmlns='urn:sunfleck:v1' Width='1200' Height='300'>"
                      "<TextBox Id='editor' Height='300' AcceptsReturn='true' TextWrapping='Wrap'/>"
                      "</Window>");
        auto* node = app.findFleckNode("editor").nativeHandle();
        check(ui_node_set_text(node, text.c_str()) == UI_OK, "Set log");
        app.openWindow();
        app.poll(0);
        const double startup = elapsed(start);
        uint32_t width = 0, height = 0;
        check(ui_host_pixels(host, &width, &height) && width == 1200 && height == 300, "Software frame");
        check(ui_host_focus(host, 1) == UI_OK && ui_host_key_event(host, UI_HOST_TAB, 0) == UI_OK, "Focus");
        app.poll(0);
        ui_host_text_state state{};
        state.struct_size = sizeof(state);
        state.version = 1;
        const auto read = [&] {
            check(ui_host_text_read(host, &state) == UI_OK && state.active && state.text_size == text.size(),
                  "Expected focused editor with complete text");
        };
        read();
        const auto update = [&](uint32_t first, uint32_t last) {
            check(ui_host_text_update(host, state.session, state.revision, text.data(),
                                      uint32_t(text.size()), first, last, 0) == UI_OK, "Update");
            check(app.poll(0) == UI_OK, "Expected updated frame");
        };
        const auto scroll = [&](int dy) {
            check(ui_host_text_scroll(host, state.session, state.revision, 0, dy) == UI_OK, "Scroll");
            check(app.poll(0) == UI_OK, "Expected scroll frame");
        };
        update(0, 0);
        read();
        scroll(32768);
        read();
        const int limit = state.scroll_y;
        check(rows == 3 ? limit == 0 : limit > 10000, "Unexpected scroll range");

        std::vector<double> scroll_ms, hit_ms, select_ms, append_ms;
        uint32_t last_hit = 0;
#ifdef SUNFLECK_COUNT_EDITOR_STOPS
        size_t max_stops = 0;
#endif
        for (int i = 0; i < warmup + samples; ++i) {
            if (limit) {
                const int target = i % 2 ? limit : limit / 2;
                const auto before = Clock::now();
                scroll(target - state.scroll_y);
                if (i >= warmup) scroll_ms.push_back(elapsed(before));
                read();
                check(state.scroll_y == target, "Editor failed to reach scroll target");
            }
#ifdef SUNFLECK_COUNT_EDITOR_STOPS
            max_stops = std::max(max_stops, node->text_stops.size());
#endif
            const auto before = Clock::now();
            check(ui_host_text_hit_test(host, state.session, state.revision, state.text_left + 40 + i,
                                        state.text_top + int(state.line_height), &last_hit) == UI_OK, "Hit");
            if (i >= warmup) hit_ms.push_back(elapsed(before));
            check(last_hit > 0 && last_hit < bytes, "Hit outside log");
            if (limit) check(i % 2 ? last_hit > bytes * 9 / 10 : last_hit > bytes / 3 && last_hit < bytes * 2 / 3,
                             "Expected a global log offset");
        }
        // Updating the full ASCII buffer exercises the real hosted edit path,
        // including validation, caret reveal and presentation of the selection.
        for (int i = 0; i < warmup + samples; ++i) {
            const auto before = Clock::now();
            update(i % 2, uint32_t(bytes));
            if (i >= warmup) select_ms.push_back(elapsed(before));
            read();
            check(state.selection_start == uint32_t(i % 2) && state.selection_end == bytes, "Selection");
        }
        for (int i = 0; i < warmup + samples; ++i) {
            append_row(text, rows + i);
            const auto end = uint32_t(text.size());
            const auto before = Clock::now();
            update(end, end);
            if (i >= warmup) append_ms.push_back(elapsed(before));
            read();
            check(state.selection_start == end && state.selection_end == end, "Append caret");
        }
        if (limit) check(state.scroll_y > limit, "Appended lines did not scroll into view");
        std::cout << "{\"rows\":" << rows << ",\"bytes\":" << bytes << ",\"viewport\":[1200,300],\"warmup\":"
                  << warmup << ",\"samples\":" << samples << ",\"startupMs\":" << startup
                  << ",\"scrollLimit\":" << limit << ",\"lastHit\":" << last_hit;
#ifdef SUNFLECK_COUNT_EDITOR_STOPS
        std::cout << ",\"maxScrollStops\":" << max_stops;
#endif
        print("scrollFrameMs", scroll_ms);
        print("hitTestMs", hit_ms);
        print("selectionFrameMs", select_ms);
        print("appendFrameMs", append_ms);
        std::cout << "}\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
