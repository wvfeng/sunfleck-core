#pragma once
#ifdef _WIN32
#include "gallery.h"
#include "font_resources.h"
#include <string_view>

namespace windows_text {
void discard_font_layouts(const FontResources& resources);
int width(std::wstring_view text, unsigned dpi, unsigned flags = 0);
int line_height(unsigned dpi, unsigned flags = 0);
int height(std::wstring_view text, unsigned dpi, int width, unsigned flags = 0);
size_t last_line_start(std::wstring_view text,unsigned dpi,double width);
// Cumulative physical line ends for print pagination, including empty lines.
std::vector<int> line_ends(std::wstring_view text,unsigned dpi,int width);
double measure_width(std::wstring_view text, unsigned dpi);
double measure_height(std::wstring_view text, unsigned dpi, double width);
double measure_line_height(unsigned dpi);
struct Fragment { layout::Rect bounds; uint32_t start,length; bool rtl; };
std::vector<Fragment> fragments(std::wstring_view text,unsigned dpi,int width);
std::vector<size_t> clusters(std::wstring_view text);
struct EditorExtent { double left, right, height; };
struct EditorCaret { double x, y, height; };
struct EditorPage { size_t length; EditorExtent extent; };
EditorPage wrapped_page(std::wstring_view probe,unsigned dpi,double width);
size_t fit_tile(std::wstring_view text,unsigned dpi,double width,double available);
struct TileMetrics { double advance, height, baseline, left; };
TileMetrics tile_metrics(std::wstring_view text,unsigned dpi,double width);
EditorExtent editor_extent(std::wstring_view text,unsigned dpi,double width);
EditorCaret editor_caret(std::wstring_view text,unsigned dpi,double width,size_t index,bool trailing);
void reveal_editor(HostedEditor& view,layout::Rect bounds,layout::Box paragraph,EditorExtent extent,EditorCaret caret);
void append_caret_stops(std::vector<TextStop>& stops,std::wstring_view text,unsigned dpi,layout::Box paragraph,
                        size_t index,size_t base,bool trailing=false);
// DirectWrite layout cache misses on this thread, in UTF-16 code units.
struct LayoutStats { size_t max_units, total_units, layouts; };
void reset_layout_stats();
LayoutStats layout_stats();
// Buffers used by the most recent append on this thread. Alpha is the
// largest temporary glyph texture, zero when the raster was already cached.
struct RasterStats { size_t mask_bytes, color_bytes, alpha_bytes; };
RasterStats last_raster();
// Per-thread diagnostic for tests and profiling. Reading it never shapes text.
size_t boundary_builds();
size_t break_iterator_opens();
void append(std::vector<FillRectCommand>& commands, layout::Rect bounds, layout::Rect clip,
    std::array<uint8_t,4> color, unsigned dpi, const wchar_t* text, bool single_line,
    EditorGeometry* editor, unsigned flags, const layout::Box* paragraph_bounds = nullptr,
    bool viewport_editor = false, bool page_editor = false);
}
#endif
