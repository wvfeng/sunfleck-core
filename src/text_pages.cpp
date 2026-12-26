#include "text_pages.h"
#include "inline_text.h"
#include "dwrite_text.h"
#ifdef _WIN32
#include "input/text_navigation.h"
#endif
#ifdef SUNFLECK_MACOS
#include "macos_text.h"
#endif

namespace {
// A page owns only the intersection with each styled run, in local offsets.
std::vector<StyledRun> slice_runs(size_t start, size_t length)
{
    std::vector<StyledRun> result;
    const auto runs = current_text_runs;
    auto it = std::lower_bound(runs.begin(), runs.end(), start, [](const auto& run, size_t pos) {
        return size_t(run.start) + run.length <= pos;
    });
    for (; it != runs.end() && it->start < start + length; ++it) {
        const auto left = std::max(start, size_t(it->start));
        const auto right = std::min(start + length, size_t(it->start) + it->length);
        result.push_back({uint32_t(left - start), uint32_t(right - left), it->format});
    }
    return result;
}

size_t chunk_length(std::wstring_view text)
{
    auto n = std::min(TextPages::page_size, text.size());
    if (n < text.size() && text[n] >= 0xdc00 && text[n] <= 0xdfff) --n;
    return n;
}

#ifndef _WIN32
int pixel_width(double width)
{
    return int(std::clamp(std::ceil(width), 1., double(std::numeric_limits<int>::max())));
}
#endif

double width_of(const std::wstring& text, unsigned dpi)
{
#ifdef _WIN32
    return windows_text::measure_width(text, dpi);
#else
    return text_width(text.c_str(), dpi);
#endif
}

double height_of(const std::wstring& text, unsigned dpi, double width)
{
#ifdef _WIN32
    return windows_text::measure_height(text, dpi, width);
#else
    return text_height(text.c_str(), dpi, pixel_width(width));
#endif
}

// Leave the last (potentially incomplete) visual line for the next page.
size_t last_line(const std::wstring& text, unsigned dpi, double width)
{
#ifdef _WIN32
    return windows_text::last_line_start(text, dpi, width);
#elif defined(SUNFLECK_FREETYPE)
    return freetype_last_line_start(text.c_str(), dpi, pixel_width(width));
#elif defined(SUNFLECK_MACOS)
    return macos_text::last_line_start(text.c_str(), dpi, pixel_width(width));
#else
    return 0;
#endif
}

size_t skip_break(std::wstring_view text, size_t end)
{
    return end + (text.substr(end, 2) == L"\r\n" ? 2 : 1);
}
}

double TextPages::natural_width(std::wstring_view text, unsigned dpi)
{
    double widest = 0, line = 0;
    for (size_t start = 0; start < text.size();) {
        const auto part = text.substr(start, chunk_length(text.substr(start)));
        const auto end = part.find_first_of(L"\r\n");
        const auto length = std::min(end, part.size());
        if (length) {
            const auto runs = slice_runs(start, length);
            InlineTextScope scope(runs);
            line += width_of(std::wstring(part.substr(0, length)), dpi);
            widest = std::max(widest, line);
        }
        start += length;
        if (end != text.npos) {
            line = 0;
            start = skip_break(text, start);
        }
    }
    return widest;
}

double TextPages::measure(std::wstring_view text, unsigned dpi, double width, double until)
{
    width = std::max(1., width);
    if (width != current.width) {
        std::swap(current, alternate);
        if (current.width != width) current = Index{width};
    }
    auto& pages = current.pages;
    const auto& format = active_text_format();
    while (current.next <= text.size() && current.height < until) {
        const size_t start = current.next;
        const auto rest = text.substr(start);
        size_t length = chunk_length(rest);
        size_t next = text.size() + 1;
        if (length < rest.size()) {
            const auto split = rest.substr(0, length).find_last_of(L"\r\n");
            if (split != text.npos) {
                length = split - (split && rest[split] == L'\n' && rest[split-1] == L'\r');
                next = skip_break(text, start + length);
            } else {
                size_t complete = 0;
                if (format.wrapping == UI_TEXT_WRAP && std::isfinite(width)) {
                    const auto runs = slice_runs(start, length);
                    InlineTextScope scope(runs);
                    complete = last_line(std::wstring(rest.substr(0, length)), dpi, width);
                }
                if (complete) {
                    length = complete;
                    next = start + length;
                } else {
                    // A single unwrapped line can itself exceed a page. Tile it
                    // horizontally, preserving the height and alignment of the row.
                    const auto end = std::min(text.size(), text.find_first_of(L"\r\n", start));
                    const auto first = pages.size();
                    double x = 0, height = 0;
                    for (size_t pos = start; pos < end;) {
                        const auto n = chunk_length(text.substr(pos, end - pos));
                        const auto runs = slice_runs(pos, n);
                        InlineTextScope scope(runs);
                        const std::wstring tile(text.substr(pos, n));
                        const auto advance = width_of(tile, dpi);
                        height = std::max(height, height_of(tile, dpi, std::numeric_limits<double>::infinity()));
                        pages.push_back({pos, n, current.height, 0, x, advance, true});
                        pos += n;
                        x += advance;
                    }
                    current.height += height;
                    const auto spare = std::isfinite(width) ? width - x : 0.;
                    for (size_t i = first; i < pages.size(); ++i) {
                        auto& page = pages[i];
                        page.bottom = current.height;
                        if (format.flow == UI_FLOW_RIGHT_TO_LEFT) page.left = x - page.left - page.width;
                        if (format.alignment == UI_TEXT_ALIGN_CENTER) page.left += spare / 2;
                        if (format.alignment == UI_TEXT_ALIGN_RIGHT) page.left += spare;
                    }
                    current.next = skip_break(text, end);
                    continue;
                }
            }
        }
        const auto runs = slice_runs(start, length);
        InlineTextScope scope(runs);
        const auto height = height_of(std::wstring(text.substr(start, length)), dpi, width);
        pages.push_back({start, length, current.height, current.height + height, 0, width, false});
        current.height += height;
        current.next = next;
    }
    return current.height;
}

void TextPages::draw(std::wstring_view text, unsigned dpi, layout::Box bounds, layout::Rect clip,
                     std::vector<FillRectCommand>& commands, std::array<uint8_t,4> color, EditorGeometry* selection)
{
    if (selection) selection->stops.clear();
#ifndef _WIN32
    bounds = layout::Rect(bounds);
#endif
    const layout::Rect area = bounds;
    clip = {std::max(clip.left, area.left), std::max(clip.top, area.top),
            std::min(clip.right, area.right), std::min(clip.bottom, area.bottom)};
    if (clip.left >= clip.right || clip.top >= clip.bottom) return;
    measure(text, dpi, bounds.right - bounds.left, clip.bottom - bounds.top);
    const auto& pages = current.pages;
    auto it = std::lower_bound(pages.begin(), pages.end(), clip.top - bounds.top,
        [](const Page& page, double y) { return page.bottom <= y; });
    std::vector<TextStop> stops;
    HostedEditor local;
    local.reveal = false;
    EditorGeometry editor{stops, 0, false, &local};
    if (selection) {
        editor.selection = selection->selection;
        editor.selected_text = selection->selected_text;
    }
    for (; it != pages.end() && bounds.top + it->top < clip.bottom; ++it) {
        const auto& page = *it;
        const double left = bounds.left + page.left;
        const layout::Box box{left, bounds.top + page.top, left + page.width, bounds.top + page.bottom};
        const layout::Rect pixels = box;
        const layout::Rect visible{std::max(clip.left, pixels.left), std::max(clip.top, pixels.top),
                                   std::min(clip.right, pixels.right), std::min(clip.bottom, pixels.bottom)};
        if (visible.left >= visible.right || visible.top >= visible.bottom) continue;
        if (selection) {
            const auto relative = [&](size_t pos) {
                return std::clamp(pos, page.start, page.start + page.length) - page.start;
            };
            local.first = relative(selection->hosted->first);
            local.last = relative(selection->hosted->last);
            stops.clear();
        }
        auto format = active_text_format();
        if (page.horizontal) {
            format.wrapping = UI_TEXT_NO_WRAP;
            format.alignment = UI_TEXT_ALIGN_LEFT;
        }
        TextFormatScope font(format);
        const auto runs = slice_runs(page.start, page.length);
        InlineTextScope scope(runs);
        const std::wstring part(text.substr(page.start, page.length));
#ifdef _WIN32
        windows_text::append(commands, visible, clip, color, dpi, part.c_str(), false,
                             selection ? &editor : nullptr, 0, &box);
#else
        append_text(commands, pixels, visible, color, dpi, part.c_str(), false, selection ? &editor : nullptr, false);
#endif
        for (auto stop : stops) {
            stop.index += page.start;
            selection->stops.push_back(stop);
        }
    }
}

#ifdef _WIN32
void EditorPages::measure(std::wstring_view text, unsigned new_dpi, double new_width)
{
    const auto& format = active_text_format();
    // A failed layout may have left a partially measured prefix.
    if (!pages.empty() && pages.back().end != source.size()) pages.clear();
    if (dpi != new_dpi || width != new_width || revision != text_resource_revision || !font.same_metrics(format)) {
        pages.clear();
        font = format;
        dpi = new_dpi;
        width = new_width;
        revision = text_resource_revision;
    } else if (!pages.empty()) {
        if (text == source) return;
        // Edits and IME previews may change wrapping. Keep only the prefix
        // ending in unchanged hard breaks, and always reopen the final page.
        const auto common = std::mismatch(source.begin(), source.end(), text.begin(), text.end());
        const size_t prefix = common.first - source.begin();
        while (pages.size() > 1 && pages.back().start >= prefix) pages.pop_back();
        pages.pop_back();
    }
    source = text;
    size_t start = pages.empty() ? 0 : skip_break(text, pages.back().end);
    while (start <= text.size()) {
        auto end = text.size();
        if (text.size() - start > TextPages::page_size) {
            const auto cut = start + TextPages::page_size;
            auto split = text.find_last_of(L"\r\n", cut);
            if (split == text.npos || split < start) split = text.find_first_of(L"\r\n", cut);
            if (split != text.npos) end = split - (split > start && text[split] == L'\n' && text[split-1] == L'\r');
        }
        const auto extent = windows_text::editor_extent(text.substr(start, end - start), dpi, width);
        const auto top = pages.empty() ? 0. : pages.back().bottom;
        pages.push_back({start, end, top, top + extent.height,
            std::min(pages.empty() ? 0. : pages.back().min_left, extent.left),
            std::max(pages.empty() ? 0. : pages.back().max_right, extent.right)});
        start = skip_break(text, end);
    }
}

void EditorPages::draw(std::wstring_view text, unsigned new_dpi, layout::Box paragraph, layout::Rect clip,
                       std::vector<FillRectCommand>& commands, std::array<uint8_t,4> color, EditorGeometry& editor)
{
    const layout::Rect bounds = paragraph;
    clip = {std::max(bounds.left, clip.left), std::max(bounds.top, clip.top),
            std::min(bounds.right, clip.right), std::min(bounds.bottom, clip.bottom)};
    editor.stops.clear();
    if (clip.left >= clip.right || clip.top >= clip.bottom) return;

    measure(text, new_dpi, paragraph.right - paragraph.left);
    const size_t index = std::min(editor.index, text.size());
    const auto active = std::prev(std::upper_bound(pages.begin(), pages.end(), index,
        [](size_t pos, const Page& page) { return pos < page.start; }));
    auto caret = windows_text::editor_caret(text.substr(active->start, active->end - active->start),
                                           dpi, width, index - active->start, editor.trailing);
    caret.y += active->top;
    HostedEditor local;
    auto* view = editor.hosted;
    if (view) {
        const auto& extent = pages.back();
        windows_text::reveal_editor(*view, bounds, paragraph, {extent.min_left, extent.max_right, extent.bottom}, caret);
        paragraph.left -= view->scroll_x;
        paragraph.right -= view->scroll_x;
        paragraph.top -= view->scroll_y;
    } else {
        paragraph.top -= std::max(0., std::ceil(caret.y + caret.height) + bounds.top - bounds.bottom);
    }

    // Keep context on either side for vertical navigation and glyph overhangs.
    auto first = std::lower_bound(pages.begin(), pages.end(), clip.top - paragraph.top,
        [](const Page& page, double y) { return page.bottom <= y; });
    if (first != pages.begin()) --first;
    auto last = std::lower_bound(first, pages.end(), clip.bottom - paragraph.top,
        [](const Page& page, double y) { return page.top < y; });
    if (last == pages.end()) --last;
    if (view && active == first && first != pages.begin()) --first;
    if (view && active == last && std::next(last) != pages.end()) ++last;
    const auto relative = [&](size_t pos) {
        return std::clamp(pos, first->start, last->end) - first->start;
    };
    if (view) {
        local.first = relative(view->first);
        local.last = relative(view->last);
        local.composing = view->composing;
        local.composition_first = relative(view->composition_first);
        local.composition_last = relative(view->composition_last);
    }
    const bool contains_caret = active >= first && active <= last;
    EditorGeometry part{editor.stops, relative(index), editor.show && contains_caret,
                        view ? &local : nullptr, editor.selection, editor.selected_text, editor.trailing};
    const auto box = [&](const Page& page) {
        return layout::Box{paragraph.left, paragraph.top + page.top, paragraph.right, paragraph.top + page.bottom};
    };
    auto visible = box(*first);
    visible.bottom = paragraph.top + last->bottom;
    const std::wstring slice(text.substr(first->start, last->end - first->start));
    windows_text::append(commands, bounds, clip, color, dpi, slice.c_str(), false, &part, 0, &visible, true, true);
    for (auto& stop : editor.stops) stop.index += first->start;

    // Explicit scrolling may leave the caret outside the visible paragraphs.
    // Arrow keys still need its own neighbours, never a jump to the viewport.
    if (view && !contains_caret) {
        const auto from = active == pages.begin() ? active : std::prev(active);
        const auto to = std::next(active) == pages.end() ? active : std::next(active);
        windows_text::append_caret_stops(editor.stops, text.substr(from->start, to->end - from->start),
                                         dpi, box(*from), index - from->start, from->start, editor.trailing);
    }
    if (view) {
        // Report the same rounded cluster edge used by native IME and hit
        // testing, including fallback-font ascent and trailing affinity.
        if (const auto* stop = text_navigation::locate(editor.stops, {index, editor.trailing})) {
            view->caret_x = stop->x;
            view->caret_y = stop->y;
        }
    }
}
#endif
