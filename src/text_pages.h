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
// Editable text is divided only at hard breaks. DirectWrite still sees whole
// paragraphs, including every soft wrap and bidi run, at the editor's width.
struct EditorPages {
    struct Page {
        size_t start, end; // Excludes the separator before the next page.
        double top, bottom, min_left, max_right;
    };
    std::vector<Page> pages;
    std::wstring source;
    TextFormat font;
    uint64_t revision = 0;
    unsigned dpi = 0;
    double width = 0;

    void draw(std::wstring_view text, unsigned dpi, layout::Box paragraph, layout::Rect clip,
              std::vector<FillRectCommand>& commands, std::array<uint8_t,4> color, EditorGeometry& editor);
private:
    void measure(std::wstring_view text, unsigned dpi, double width);
};
#endif
