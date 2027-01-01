#pragma once

#include "gallery.h"
#include "text_format.h"
#include <string_view>

// Only geometry survives between frames. Glyphs and selection stops are
// generated for the pages intersecting the viewport.
struct TextPages {
    static constexpr size_t page_size = 1024;
    struct Page {
        size_t start, length;
        double top, bottom, left, width;
        bool horizontal;
    };
    struct Index {
        double width = -1;
        double height = 0;
        size_t next = 0;
        std::vector<Page> pages;
    };
    // ScrollView can measure once without and once with its scrollbar.
    Index current, alternate;
    double measure(std::wstring_view text, unsigned dpi, double width, double until);
    static double natural_width(std::wstring_view text, unsigned dpi);
    void draw(std::wstring_view text, unsigned dpi, layout::Box bounds, layout::Rect clip,
              std::vector<FillRectCommand>& commands, std::array<uint8_t,4> color, EditorGeometry* selection);
};

#ifdef _WIN32
// Pages own complete visual lines. Soft boundaries share an index with
// the next page, hard boundaries skip the original separator (including CRLF).
struct EditorPages {
    struct Tile {
        size_t start, end;
        double advance, height, baseline, inset;
        uint8_t level;
        double x = 0;
    };
    struct Page {
        size_t start, end, next;
        double top, bottom, min_left, max_right;
        // Only a line wider than a shaping window needs horizontal tiles.
        std::vector<Tile> tiles;
        std::vector<int32_t> visual;
        double baseline = 0;
    };
    std::vector<Page> pages;
    std::wstring source;
    TextFormat font;
    uint64_t revision = 0;
    unsigned dpi = 0;
    double width = 0;

    void draw(std::wstring_view text, unsigned dpi, layout::Box paragraph, layout::Rect clip,
              std::vector<FillRectCommand>& commands, std::array<uint8_t,4> color, EditorGeometry& editor);
    layout::Box insertion(std::wstring_view text, unsigned dpi, double width, size_t index, bool trailing);
    bool partial_line() const {
        return font.wrapping == UI_TEXT_NO_WRAP && pages.size() == 1 && pages.front().end < source.size()
               && pages.front().next == pages.front().end;
    }
private:
    void measure(std::wstring_view text, unsigned dpi, double width, size_t caret, double right, double bottom);
};
#endif
