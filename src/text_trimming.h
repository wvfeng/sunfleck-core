#pragma once
#include "text_format.h"
#include <cstdint>
#include <string_view>
#include <vector>

namespace text_trimming {
inline ui_text_trimming mode(const TextFormat& format, bool single_line, bool editing)
{
    if (editing) return UI_TEXT_TRIM_NONE;
    if (format.trimming_set) return static_cast<ui_text_trimming>(format.trimming);
    return single_line ? UI_TEXT_TRIM_CHARACTER_ELLIPSIS : UI_TEXT_TRIM_NONE;
}

struct Cluster {
    size_t end;
    uint32_t first;
};

inline uint32_t scalar(std::wstring_view text, size_t& at)
{
    const uint32_t ch = text[at++];
    if constexpr (sizeof(wchar_t) == 2) {
        if (ch >= 0xd800 && ch <= 0xdbff && at < text.size() &&
            text[at] >= 0xdc00 && text[at] <= 0xdfff) {
            return 0x10000 + ((ch - 0xd800) << 10) + (text[at++] - 0xdc00);
        }
    }
    return ch;
}

// Common combining marks and emoji sequences can cross fallback font runs.
// FreeType-only builds have no Unicode segmentation library.
inline bool extends(uint32_t ch)
{
    return (ch >= 0x0300 && ch <= 0x036f) || (ch >= 0x0591 && ch <= 0x05bd) ||
           (ch >= 0x064b && ch <= 0x065f) || (ch >= 0x1ab0 && ch <= 0x1aff) ||
           (ch >= 0x1dc0 && ch <= 0x1dff) || (ch >= 0x20d0 && ch <= 0x20ff) ||
           (ch >= 0xfe00 && ch <= 0xfe0f) || (ch >= 0xfe20 && ch <= 0xfe2f) ||
           (ch >= 0x1f3fb && ch <= 0x1f3ff) || (ch >= 0xe0020 && ch <= 0xe007f) ||
           (ch >= 0xe0100 && ch <= 0xe01ef) || ch == 0x3099 || ch == 0x309a;
}

inline Cluster next(std::wstring_view text, size_t at)
{
    const auto first = scalar(text, at);
    const auto regional = [](uint32_t c) { return c >= 0x1f1e6 && c <= 0x1f1ff; };
    bool pair = regional(first);
    while (at < text.size()) {
        auto end = at;
        const auto ch = scalar(text, end);
        if (ch == 0x200d) {
            if (end < text.size()) scalar(text, end);
        } else if (!(pair && regional(ch)) && !extends(ch)) {
            break;
        }
        at = end;
        pair = false;
    }
    return {at, first};
}

inline bool ideographic(uint32_t ch)
{
    return (ch >= 0x3040 && ch <= 0x30ff) || (ch >= 0x3400 && ch <= 0x9fff) ||
           (ch >= 0xac00 && ch <= 0xd7af) || (ch >= 0xf900 && ch <= 0xfaff) ||
           (ch >= 0x20000 && ch <= 0x323af);
}

inline bool separator(uint32_t ch)
{
    return ch == ' ' || ch == '\t' || ch == 0x3000 || (ch >= 0x2000 && ch <= 0x200b);
}

// Called only for overflow. Probe logical prefixes, including the actual
// ellipsis in shaping. Geometric probes stop early on long, narrow labels.
// A single forward cluster scan and logarithmic probes avoid removing and
// reshaping one character at a time. Reordering belongs to the final shaper.
template<class Next, class Fits>
size_t prefix(size_t length, ui_text_trimming trimming, Next next_cluster, Fits fits)
{
    std::vector<size_t> cuts;
    size_t good = 0, first_end = 0;
    uint32_t previous = 0;
    for (size_t at = 0; at < length;) {
        const auto [end, ch] = next_cluster(at);
        if (!at) first_end = end;
        // DirectWrite retains the first cluster if a whole first word will
        // not fit. Never split that cluster to make room for the sign.
        if (at && !separator(previous) &&
            (trimming == UI_TEXT_TRIM_CHARACTER_ELLIPSIS || at == first_end || separator(ch) ||
             ideographic(previous) || ideographic(ch) || previous == '-' || previous == '/')) {
            cuts.push_back(at);
            if (cuts.size() == 8 || (cuts.size() > 8 && cuts.size() == 2 * good)) {
                if (!fits(at)) {
                    cuts.pop_back();
                    break;
                }
                good = cuts.size();
            }
        }
        previous = ch;
        at = end;
    }
    size_t high = cuts.size();
    while (good < high) {
        const size_t mid = good + (high - good) / 2;
        if (fits(cuts[mid])) good = mid + 1;
        else high = mid;
    }
    return good ? cuts[good - 1] : 0;
}
}
