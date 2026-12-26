// One fresh process per scenario. Build with SUNFLECK_LAYOUT_SOURCE pointing
// to matching sources to include the actual number of retained hit stops.
// "wrap" and "single" use the same 900 messages without any hard breaks.
#include <sunfleck/ui.hpp>
#ifdef SUNFLECK_COUNT_EDITOR_STOPS
#include "ui_tree.h"
#endif
#ifdef SUNFLECK_COUNT_EDITOR_LAYOUTS
#include "dwrite_text.h"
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

void append_row(std::string& text, int row, char separator) {
    if (row) text += separator;
    text += std::to_string(10000 + row) +
        " INFO worker completed request A0123456789, elapsed 0012 ms, next queue entry ready.";
}

void print(const char* name, const std::vector<double>& values) {
    std::cout << ",\"" << name << "\":[";
    for (size_t i = 0; i < values.size(); ++i) std::cout << (i ? "," : "") << values[i];
    std::cout << ']';
}

#ifdef SUNFLECK_COUNT_EDITOR_LAYOUTS
auto take_layout_stats() {
    const auto stats = windows_text::layout_stats();
    windows_text::reset_layout_stats();
    return stats;
}

void print_layout(const char* name, const auto& stats) {
    std::cout << ",\"" << name << "\":{\"maxUnits\":" << stats.max_units
              << ",\"totalUnits\":" << stats.total_units << ",\"layouts\":" << stats.layouts << '}';
}
#endif
}

int main(int argc, char** argv) {
    try {
        const std::string_view scenario = argc == 2 ? argv[1] : "";
        const bool single = scenario == "single";
        const bool paragraph = single || scenario == "wrap";
        if (!paragraph && scenario != "3" && scenario != "900")
            throw std::invalid_argument("Expected 3, 900, wrap or single");
        const int rows = scenario == "3" ? 3 : 900;
        const char separator = paragraph ? ' ' : '\n';
        std::string text;
        for (int i = 0; i < rows; ++i) append_row(text, i, separator);
        const auto bytes = text.size();
#ifdef SUNFLECK_COUNT_EDITOR_LAYOUTS
        windows_text::reset_layout_stats();
#endif
        const auto start = Clock::now();
        sunfleck::App app(UI_SOFTWARE, true);
        auto* host = app.nativeHandle();
        app.loadFleck(std::string("<Window xmlns='urn:sunfleck:v1' Width='1200' Height='300'>"
                                  "<TextBox Id='editor' Height='300' ") +
                      (single ? "AcceptsReturn='false' TextWrapping='NoWrap'" :
                                "AcceptsReturn='true' TextWrapping='Wrap'") + "/></Window>");
        auto* node = app.findFleckNode("editor").nativeHandle();
        check(ui_node_set_text(node, text.c_str()) == UI_OK, "Set log");
        app.openWindow();
        app.poll(0);
        const double startup = elapsed(start);
#ifdef SUNFLECK_COUNT_EDITOR_LAYOUTS
        const auto startup_layout = take_layout_stats();
#endif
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
        const auto offset = [&] { return single ? state.scroll_x : state.scroll_y; };
        const auto scroll = [&](int delta) {
            check(ui_host_text_scroll(host, state.session, state.revision,
                                      single ? delta : 0, single ? 0 : delta) == UI_OK, "Scroll");
            check(app.poll(0) == UI_OK, "Expected scroll frame");
        };
        if (single) {
            update(uint32_t(bytes), uint32_t(bytes));
        } else {
            update(0, 0);
            read();
            scroll(32768);
        }
        read();
        const int limit = offset();
        const int min_scroll = scenario == "wrap" ? 5000 : 10000;
        check(rows == 3 ? limit == 0 : limit > min_scroll, "Unexpected scroll range");
        // Each host scroll can move at most 32768 pixels. Keep the horizontal
        // jump within one event so every sample measures one rendered frame.
        const int scroll_back = single ? limit - 32768 : limit / 2;
        check(scroll_back >= 0, "Unexpected horizontal range");

        std::vector<double> scroll_ms, hit_ms, select_ms, append_ms;
        uint32_t last_hit = 0;
#ifdef SUNFLECK_COUNT_EDITOR_LAYOUTS
        windows_text::reset_layout_stats();
#endif
#ifdef SUNFLECK_COUNT_EDITOR_STOPS
        size_t max_stops = 0;
#endif
        for (int i = 0; i < warmup + samples; ++i) {
            if (limit) {
                const int target = i % 2 ? limit : scroll_back;
                const auto before = Clock::now();
                scroll(target - offset());
                if (i >= warmup) scroll_ms.push_back(elapsed(before));
                read();
                check(offset() == target, "Editor failed to reach scroll target");
            }
#ifdef SUNFLECK_COUNT_EDITOR_STOPS
            max_stops = std::max(max_stops, node->text_stops.size());
#endif
            const auto before = Clock::now();
            check(ui_host_text_hit_test(host, state.session, state.revision, state.text_left + 40 + i,
                                        single ? state.caret_y + int(state.line_height) / 2 :
                                                 state.text_top + int(state.line_height), &last_hit) == UI_OK, "Hit");
            if (i >= warmup) hit_ms.push_back(elapsed(before));
            check(last_hit > 0 && last_hit < bytes, "Hit outside log");
            if (single) {
                const auto expected = size_t(int64_t(offset()) * bytes / limit);
                check(last_hit + 512 > expected && last_hit < expected + 512, "Expected a horizontal log offset");
            } else if (limit) {
                check(i % 2 ? last_hit > bytes * 9 / 10 : last_hit > bytes / 3 && last_hit < bytes * 2 / 3,
                      "Expected a global log offset");
            }
        }
#ifdef SUNFLECK_COUNT_EDITOR_LAYOUTS
        const auto scroll_layout = take_layout_stats();
#endif
        // Updating the full ASCII buffer exercises the real hosted edit path,
        // including validation, caret reveal and presentation of the selection.
        for (int i = 0; i < warmup + samples; ++i) {
            const auto before = Clock::now();
            update(i % 2, uint32_t(bytes));
            if (i >= warmup) select_ms.push_back(elapsed(before));
            read();
            check(state.selection_start == uint32_t(i % 2) && state.selection_end == bytes, "Selection");
        }
#ifdef SUNFLECK_COUNT_EDITOR_LAYOUTS
        const auto selection_layout = take_layout_stats();
#endif
        for (int i = 0; i < warmup + samples; ++i) {
            append_row(text, rows + i, separator);
            const auto end = uint32_t(text.size());
            const auto before = Clock::now();
            update(end, end);
            if (i >= warmup) append_ms.push_back(elapsed(before));
            read();
            check(state.selection_start == end && state.selection_end == end, "Append caret");
        }
        if (limit) check(offset() > limit, "Appended text did not scroll into view");
        std::cout << "{\"rows\":" << rows << ",\"bytes\":" << bytes << ",\"viewport\":[1200,300],\"warmup\":"
                  << warmup << ",\"samples\":" << samples << ",\"startupMs\":" << startup
                  << ",\"scrollLimit\":" << limit << ",\"lastHit\":" << last_hit;
        if (paragraph) std::cout << ",\"paragraph\":\"" << scenario << '"';
#ifdef SUNFLECK_COUNT_EDITOR_STOPS
        std::cout << ",\"maxScrollStops\":" << max_stops;
#endif
#ifdef SUNFLECK_COUNT_EDITOR_LAYOUTS
        print_layout("startupLayout", startup_layout);
        print_layout("scrollLayout", scroll_layout);
        print_layout("selectionLayout", selection_layout);
        print_layout("appendLayout", take_layout_stats());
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
