#include "text_pages.h"
#include "dwrite_text.h"
#include "input/text_breaks.h"
#include "input/text_navigation.h"
#include <algorithm>
#include <cmath>
#include <memory>

namespace {
using Page = EditorPages::Page;
using Tile = EditorPages::Tile;
constexpr size_t window_size = 2 * TextPages::page_size;
constexpr size_t draw_limit = 4 * window_size;

size_t after_line(std::wstring_view text, size_t end)
{
    return end + (text.substr(end, 2) == L"\r\n" ? 2 : 1);
}

TextFormat tile_format(const TextFormat& source, uint8_t level)
{
    auto format = source;
    format.alignment = UI_TEXT_ALIGN_LEFT;
    format.wrapping = UI_TEXT_NO_WRAP;
    format.flow = level & 1 ? UI_FLOW_RIGHT_TO_LEFT : UI_FLOW_LEFT_TO_RIGHT;
    return format;
}

// Resolve embedding levels once for the logical line, without shaping it.
// Reorder tiles in visual order but leave the index in UTF-16 order.
struct BidiLine {
    std::unique_ptr<UBiDi, decltype(&ubidi_close)> bidi{nullptr, &ubidi_close};
    uint8_t base;
    BidiLine(std::wstring_view line, const TextFormat& format)
        : base(format.flow == UI_FLOW_RIGHT_TO_LEFT ? 1 : 0)
    {
        if (!base && std::all_of(line.begin(), line.end(), [](wchar_t ch) { return ch < 128; })) return;
        if (line.size() > size_t((std::numeric_limits<int32_t>::max)()))
            throw std::range_error("Text exceeds the Windows ICU index range");
        UErrorCode error = U_ZERO_ERROR;
        bidi.reset(ubidi_openSized(int32_t(line.size()), 0, &error));
        if (U_SUCCESS(error) && bidi)
            ubidi_setPara(bidi.get(), reinterpret_cast<const UChar*>(line.data()), int32_t(line.size()), base, nullptr, &error);
        if (U_FAILURE(error) || !bidi) throw std::runtime_error("Windows ICU bidi analysis failed");
    }
    uint8_t level(size_t pos) const { return bidi ? ubidi_getLevelAt(bidi.get(), int32_t(pos)) : base; }
};

// Prefer natural breaks. Inside a long word, intersect shaping clusters
// (including ligatures) and grapheme boundaries with context on both sides.
size_t tile_end(std::wstring_view text, size_t start, size_t end)
{
    if (end - start <= window_size) return end;
    const auto target = start + window_size;
    const auto space = text.substr(target - 128, 128).find_last_of(L" \t");
    if (space != text.npos) return text_breaks::after(text, target - 128 + space + 1);
    const auto left = text_breaks::before(text, target - 32);
    const auto right = text_breaks::after(text, std::min(target + 32, end));
    const auto boundaries = windows_text::clusters(text.substr(left, right - left));
    const auto cut = std::upper_bound(boundaries.begin(), boundaries.end(), target - left);
    const auto split = left + *std::prev(cut);
    return split > start ? split : text_breaks::after(text, target);
}

// Bound the horizontal work even if an exceptionally wide wrapping box or
// very small font lets an entire probe fit on a single visual line.
void measure_line(Page& page, std::wstring_view text, size_t end, unsigned dpi, double width,
                  const Page& old, size_t prefix, size_t caret, double right)
{
    const auto& format = active_text_format();
    const auto line = text.substr(page.start, end - page.start);
    const BidiLine bidi(line, format);
    // For left-aligned LTR text the unseen suffix cannot move the prefix.
    // Other alignments and reordered runs require the full line advance.
    const bool progressive = !page.start && end == text.size() && format.wrapping == UI_TEXT_NO_WRAP &&
        format.alignment == UI_TEXT_ALIGN_LEFT && !bidi.base &&
        (!bidi.bidi || ubidi_getDirection(bidi.bidi.get()) == UBIDI_LTR);
    double advance = 0, descent = 0;
    std::vector<uint8_t> levels;
    size_t run_end = page.start;
    for (size_t pos = page.start; pos < end;) {
        const auto level = bidi.level(pos - page.start);
        const auto local = tile_format(format, level);
        TextFormatScope scope(local);
        if (pos >= run_end) {
            run_end = end;
            if (bidi.bidi) {
                int32_t limit;
                ubidi_getLogicalRun(bidi.bidi.get(), int32_t(pos - page.start), &limit, nullptr);
                run_end = text_breaks::after(text, page.start + limit);
            }
        }
        Tile tile{};
        const size_t i = page.tiles.size();
        if (i < old.tiles.size() && old.tiles[i].start == pos && old.tiles[i].level == level &&
            old.tiles[i].end + 128 < prefix && old.tiles[i].end <= run_end) {
            tile = old.tiles[i];
        } else {
            size_t cut = tile_end(text, pos, run_end);
            auto part = text.substr(pos, cut - pos);
            auto metrics = windows_text::tile_metrics(part, dpi, width);
            if (format.wrapping == UI_TEXT_WRAP && advance + metrics.advance > width) {
                if (advance >= width && pos > page.start) break;
                const auto fit = windows_text::fit_tile(part, dpi, width, width - advance);
                if (!fit && pos > page.start) break;
                if (fit && fit < part.size()) {
                    cut = text_breaks::after(text, pos + fit);
                    end = cut;
                    metrics = windows_text::tile_metrics(text.substr(pos, cut - pos), dpi, width);
                }
            }
            tile = {pos, cut, metrics.advance, metrics.height, metrics.baseline, metrics.left, level};
        }
        page.tiles.push_back(tile);
        levels.push_back(level);
        advance += tile.advance;
        page.baseline = std::max(page.baseline, tile.baseline);
        descent = std::max(descent, tile.height - tile.baseline);
        pos = tile.end;
        if (progressive && pos > caret + 1 && advance > right) break;
    }
    page.end = page.tiles.back().end;
    page.bottom = page.top + page.baseline + descent;
    double x = 0;
    if (format.alignment == UI_TEXT_ALIGN_RIGHT) x = width - advance;
    if (format.alignment == UI_TEXT_ALIGN_CENTER) x = (width - advance) / 2;
    page.min_left = std::min(page.min_left, x);
    page.max_right = std::max(page.max_right, x + advance);
    page.visual.resize(levels.size());
    ubidi_reorderVisual(levels.data(), int32_t(levels.size()), page.visual.data());
    for (const auto index : page.visual) {
        auto& tile = page.tiles[index];
        tile.x = x;
        x += tile.advance;
    }
}

template<class Items>
auto owner(const Items& items, size_t index, bool trailing)
{
    auto it = std::prev(std::upper_bound(items.begin(), items.end(), index,
        [](size_t pos, const auto& item) { return pos < item.start; }));
    // The same index denotes both the end of one visual line or bidi run
    // and the start of the next. Never cross a hard separator here.
    if (trailing && it != items.begin() && std::prev(it)->end == index) --it;
    return it;
}

windows_text::EditorCaret caret_at(const Page& page, std::wstring_view text, unsigned dpi, double width,
                                   size_t index, bool trailing)
{
    if (page.tiles.empty()) {
        auto caret = windows_text::editor_caret(text.substr(page.start, page.end - page.start),
                                                dpi, width, index - page.start, trailing);
        caret.y += page.top;
        return caret;
    }
    const auto& tile = *owner(page.tiles, index, trailing);
    auto local = tile_format(active_text_format(), tile.level);
    TextFormatScope scope(local);
    auto caret = windows_text::editor_caret(text.substr(tile.start, tile.end - tile.start),
                                            dpi, width, index - tile.start, trailing);
    caret.x += tile.x - tile.inset;
    caret.y += page.top + page.baseline - tile.baseline;
    return caret;
}
}

void EditorPages::measure(std::wstring_view text, unsigned new_dpi, double new_width,
                          size_t caret, double right, double bottom)
{
    const auto& format = active_text_format();
    Page old{};
    size_t prefix = 0;
    const auto covered = [&] {
        const auto& tail = pages.back();
        if (tail.next > text.size()) return true;
        if (partial_line()) return tail.max_right > right && tail.end > caret + 1;
        // Keep the page following the viewport and the caret for navigation.
        return tail.top > bottom && tail.start > caret;
    };
    if (pages.empty() || dpi != new_dpi || width != new_width ||
        revision != text_resource_revision || !font.same_metrics(format)) {
        pages.clear();
        font = format;
        dpi = new_dpi;
        width = new_width;
        revision = text_resource_revision;
        source = text;
    } else if (text == source) {
        if (covered()) return;
        if (partial_line()) {
            old = std::move(pages.back());
            pages.pop_back();
            prefix = text.size();
        }
    } else {
        const auto common = std::mismatch(source.begin(), source.end(), text.begin(), text.end());
        prefix = common.first - source.begin();
        while (pages.size() > 1 && pages.back().start >= prefix) pages.pop_back();
        old = std::move(pages.back());
        pages.pop_back();
        // A soft break depends on the first word of the following page.
        if (!pages.empty() && pages.back().next == pages.back().end) pages.pop_back();
        source = text;
    }
    size_t paragraph_end = 0;
    for (size_t start = pages.empty() ? 0 : pages.back().next; start <= text.size();) {
        Page page{};
        page.start = start;
        if (!pages.empty()) {
            page.top = pages.back().bottom;
            page.min_left = pages.back().min_left;
            page.max_right = pages.back().max_right;
        }
        const auto rest = text.substr(start);
        size_t length = rest.size();
        if (length > TextPages::page_size) {
            const auto split = rest.substr(0, TextPages::page_size + 1).find_last_of(L"\r\n");
            if (split != text.npos)
                length = split - (split && rest[split] == L'\n' && rest[split-1] == L'\r');
            else length = std::min(length, rest.substr(0, window_size + 1).find_first_of(L"\r\n"));
        }
        windows_text::EditorExtent extent{};
        if (length > window_size) {
            windows_text::EditorPage complete{};
            if (format.wrapping == UI_TEXT_WRAP) {
                const auto probe = rest.substr(0, text_breaks::after(rest, window_size));
                complete = windows_text::wrapped_page(probe, dpi, width);
            }
            if (complete.length) {
                page.end = page.next = start + complete.length;
                extent = complete.extent;
            } else {
                if (paragraph_end <= start)
                    paragraph_end = std::min(text.size(), text.find_first_of(L"\r\n", start));
                measure_line(page, text, paragraph_end, dpi, width, old, prefix, caret, right);
                page.next = page.end < paragraph_end ? page.end : after_line(text, page.end);
            }
        } else {
            page.end = start + length;
            page.next = after_line(text, page.end);
            extent = windows_text::editor_extent(rest.substr(0, length), dpi, width);
        }
        if (page.tiles.empty()) {
            page.bottom = page.top + extent.height;
            page.min_left = std::min(page.min_left, extent.left);
            page.max_right = std::max(page.max_right, extent.right);
        }
        start = page.next;
        pages.push_back(std::move(page));
        if (covered()) break;
    }
}

layout::Box EditorPages::insertion(std::wstring_view text, unsigned new_dpi, double new_width, size_t index, bool trailing)
{
    measure(text, new_dpi, new_width, index, new_width, 0);
    const auto point = caret_at(*owner(pages, index, trailing), text, dpi, width, index, trailing);
    return {point.x,point.y,point.x+1,point.y+point.height};
}

void EditorPages::draw(std::wstring_view text, unsigned new_dpi, layout::Box paragraph, layout::Rect clip,
                       std::vector<FillRectCommand>& commands, std::array<uint8_t,4> color, EditorGeometry& editor)
{
    const layout::Rect bounds = paragraph;
    clip = {std::max(bounds.left, clip.left), std::max(bounds.top, clip.top),
            std::min(bounds.right, clip.right), std::min(bounds.bottom, clip.bottom)};
    editor.stops.clear();
    if (clip.left >= clip.right || clip.top >= clip.bottom) return;

    const size_t index = std::min(editor.index, text.size());
    auto* view = editor.hosted;
    const bool keep_scroll = view && (!view->reveal || index);
    measure(text, new_dpi, paragraph.right - paragraph.left, index,
            clip.right - paragraph.left + (keep_scroll ? view->scroll_x : 0) + active_text_format().size * new_dpi / 96.,
            clip.bottom - paragraph.top + (keep_scroll ? view->scroll_y : 0));
    const auto active = owner(pages, index, editor.trailing);
    const auto caret = caret_at(*active, text, dpi, width, index, editor.trailing);
    if (view) {
        const auto& extent = pages.back();
        windows_text::reveal_editor(*view, bounds, paragraph, {extent.min_left, extent.max_right, extent.bottom}, caret);
        paragraph.left -= view->scroll_x;
        paragraph.top -= view->scroll_y;
    } else {
        if (font.wrapping == UI_TEXT_NO_WRAP)
            paragraph.left -= std::max(0., std::ceil(caret.x) + bounds.left - bounds.right + 1);
        paragraph.top -= std::max(0., std::ceil(caret.y + caret.height) + bounds.top - bounds.bottom);
    }

    // A draw call owns a bounded slice. Keep editor state and clipboard/IME
    // ranges in the original string; translate only the temporary geometry.
    std::vector<TextStop> stops;
    const auto draw_slice = [&](size_t start, size_t end, double left, double top, layout::Rect visible,
                                bool owns_caret, bool continues, size_t navigation) {
        const auto relative = [&](size_t pos) { return std::clamp(pos, start, end) - start; };
        const layout::Box box{left, top, left + width, double(bounds.bottom)};
        const auto slice = text.substr(start, end - start);
        stops.clear();
        if (visible.bottom > visible.top && visible.right > visible.left) {
            HostedEditor local;
            if (view) {
                local.first = relative(view->first);
                local.last = relative(view->last);
                local.composing = view->composing;
                local.composition_first = relative(view->composition_first);
                local.composition_last = relative(view->composition_last);
            }
            EditorGeometry part{stops, relative(index), editor.show && owns_caret,
                                view ? &local : nullptr, editor.selection, editor.selected_text, editor.trailing};
            windows_text::append(commands, bounds, visible, color, dpi, std::wstring(slice).c_str(),
                                 false, &part, 0, &box, true, true);
        } else {
            windows_text::append_caret_stops(stops, slice, dpi, box, relative(navigation), 0, editor.trailing);
        }
        for (auto stop : stops) {
            // DirectWrite synthesizes a leading stop at the end of a layout.
            // At a soft boundary the following slice owns that stop.
            if (continues && !stop.trailing && stop.index == slice.size()) continue;
            stop.index += start;
            editor.stops.push_back(stop);
        }
    };

    const auto draw_line = [&](const Page& page, layout::Rect region) {
        const auto& tiles = page.tiles;
        const auto& visual = page.visual;
        const double left = paragraph.left, top = paragraph.top + page.top;
        auto it = std::lower_bound(visual.begin(), visual.end(), region.left - left,
            [&](int32_t i, double x) { return tiles[i].x + tiles[i].advance < x; });
        const auto current = &page == &*active ? &*owner(tiles, index, editor.trailing) : nullptr;
        const double margin = font.size * dpi / 96.0;
        const auto paint = [&](const Tile& tile, bool visible, size_t navigation) {
            const auto local = tile_format(active_text_format(), tile.level);
            TextFormatScope scope(local);
            auto area = visible ? region : layout::Rect{};
            if (visible) {
                // Short bidi runs may share a line. Do not allocate a full
                // viewport raster for each run. Keep room for ink overhangs.
                area.left = std::max(area.left, int(std::floor(left + tile.x - margin)));
                area.right = std::min(area.right, int(std::ceil(left + tile.x + tile.advance + margin)));
            }
            draw_slice(tile.start, tile.end, left + tile.x - tile.inset, top + page.baseline - tile.baseline,
                       area, &tile == current, tile.end != page.end || page.next == page.end, navigation);
        };
        if (it != visual.begin()) --it;
        const auto first = it;
        while (it != visual.end()) {
            const auto& tile = tiles[*it++];
            const auto x = left + tile.x;
            paint(tile, x + tile.advance >= region.left - margin && x <= region.right + margin, index);
            if (x > region.right + margin) break;
        }
        // After manual scrolling the caret can be far outside the viewport.
        // Include its visual neighbours for Left/Right across tile edges.
        if (current) {
            auto pos = std::lower_bound(visual.begin(), visual.end(), current->x,
                [&](int32_t i, double x) { return tiles[i].x < x; });
            while (&tiles[*pos] != current) ++pos;
            const auto from = pos == visual.begin() ? pos : std::prev(pos);
            const auto to = std::next(pos) == visual.end() ? visual.end() : pos + 2;
            for (auto neighbour = from; neighbour != to; ++neighbour) {
                if (neighbour >= first && neighbour < it) continue;
                const auto& tile = tiles[*neighbour];
                const bool use_end = (neighbour < pos) != bool(tile.level & 1);
                paint(tile, false, neighbour == pos ? index : use_end ? tile.end : tile.start);
            }
        }
        // Keep logical Home/End available even when the respective tiles
        // were skipped by the horizontal viewport lookup.
        for (const bool end : {false, true}) {
            if (end && partial_line()) continue;
            const auto* tile = end ? &tiles.back() : &tiles.front();
            const size_t pos = end ? tile->end : tile->start;
            const auto local = tile_format(active_text_format(), tile->level);
            TextFormatScope scope(local);
            const auto edge = windows_text::editor_caret(text.substr(tile->start, tile->end - tile->start),
                                                         dpi, width, pos - tile->start, end);
            editor.stops.push_back({int(std::lround(left + tile->x - tile->inset + edge.x)),
                                    int(std::lround(top + page.baseline - tile->baseline + edge.y)), pos, end, bool(tile->level & 1)});
        }
    };

    // Include the adjacent pages for vertical navigation. Never concatenate
    // the whole document, even with a large viewport or very small type.
    const auto draw_pages = [&](auto first, auto last, layout::Rect region) {
        while (first != last) {
            auto end = std::next(first);
            if (first->tiles.empty()) {
                while (end != last && end->tiles.empty() && end->end - first->start <= draw_limit) ++end;
            }
            const auto& tail = *std::prev(end);
            auto part = region;
            if (first != pages.begin() && std::prev(first)->bottom + paragraph.top > region.top)
                part.top = int(std::lround(paragraph.top + first->top));
            if (end != pages.end() && tail.bottom + paragraph.top < region.bottom)
                part.bottom = int(std::lround(paragraph.top + tail.bottom));
            if (!first->tiles.empty()) draw_line(*first, part);
            else draw_slice(first->start, tail.end, paragraph.left, paragraph.top + first->top, part,
                            active >= first && active < end, tail.next == tail.end, index);
            first = end;
        }
    };
    auto first = std::lower_bound(pages.cbegin(), pages.cend(), clip.top - paragraph.top,
        [](const Page& page, double y) { return page.bottom <= y; });
    if (first != pages.begin()) --first;
    auto last = std::lower_bound(first, pages.cend(), clip.bottom - paragraph.top,
        [](const Page& page, double y) { return page.top < y; });
    if (last != pages.end()) ++last;
    draw_pages(first, last, clip);

    if (view && (active < first || active >= last)) {
        const auto from = active == pages.begin() ? active : std::prev(active);
        auto to = std::next(active);
        if (to != pages.end()) ++to;
        draw_pages(from, to, {});
    }
    if (view) {
        if (const auto* stop = text_navigation::locate(editor.stops, {index, editor.trailing})) {
            view->caret_x = stop->x;
            view->caret_y = stop->y;
        }
    }
}
