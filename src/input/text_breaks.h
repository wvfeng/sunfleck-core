#pragma once

#ifdef _WIN32
#include <icu.h>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string_view>

namespace text_breaks {
// Inclusive UTF-16 grapheme boundaries. Let ICU seek in the original view
// so regional-indicator pairs and long combining sequences keep their context.
// No substring is copied or shaped to find either edge.
inline size_t boundary(std::wstring_view text, size_t pos, bool forward)
{
    if (!pos) return 0;
    if (pos >= text.size()) return text.size();
    if (text[pos-1] < 128 && text[pos] < 128) {
        if (text[pos-1] == L'\r' && text[pos] == L'\n') return forward ? pos + 1 : pos - 1;
        return pos;
    }
    if (text.size() > size_t((std::numeric_limits<int32_t>::max)()))
        throw std::range_error("Text exceeds the Windows ICU index range");
    UErrorCode error = U_ZERO_ERROR;
    std::unique_ptr<UBreakIterator, decltype(&ubrk_close)> breaks(
        ubrk_open(UBRK_CHARACTER, "", reinterpret_cast<const UChar*>(text.data()), int32_t(text.size()), &error),
        &ubrk_close);
    if (U_FAILURE(error) || !breaks) throw std::runtime_error("Windows ICU character segmentation failed");
    // isBoundary leaves the iterator on the first break at or after pos.
    if (ubrk_isBoundary(breaks.get(), int32_t(pos))) return pos;
    const auto edge = forward ? ubrk_current(breaks.get()) : ubrk_previous(breaks.get());
    if (edge == UBRK_DONE) throw std::runtime_error("Missing Windows ICU character boundary");
    return size_t(edge);
}

inline size_t before(std::wstring_view text, size_t pos) { return boundary(text, pos, false); }
inline size_t after(std::wstring_view text, size_t pos) { return boundary(text, pos, true); }
}
#endif
