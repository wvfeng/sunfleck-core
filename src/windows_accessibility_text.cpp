#define NOMINMAX
#include "windows_accessibility_text.h"
#include "input/text_breaks.h"
#include <wrl.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <limits>
#include <memory>
#include <utility>

namespace accessibility {
namespace {
using Microsoft::WRL::ComPtr;
using Microsoft::WRL::Make;
using Classic = Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>;

template<class F> HRESULT protect(F call) noexcept {
    try { return call(); }
    catch (const std::bad_alloc&) { return E_OUTOFMEMORY; }
    catch (...) { return E_FAIL; }
}

struct Source {
    ComPtr<IRawElementProviderSimple> owner;
    TextHandler send;

    template<class F> HRESULT inspect(F call, bool geometry = false) const noexcept {
        return protect([&]() -> HRESULT {
            TextRequest r;
            r.geometry = geometry;
            const auto hr = send(r);
            if (FAILED(hr)) return hr;
            if (r.text.size() > INT_MAX) return E_BOUNDS;
            return call(r);
        });
    }
};

// Ranges and clones share immutable text, never node pointers or stale layout.
// Re-query the bridge for every operation, including read-only ones.
struct Document {
    std::shared_ptr<Source> source;
    std::wstring text;
    HWND window;
    uint64_t target;

    Document(std::shared_ptr<Source> source, TextRequest& r)
        : source(std::move(source)), text(std::move(r.text)), window(r.window), target(r.target) {}
};

struct Span { size_t start, end; };
using Endpoint = TextPatternRangeEndpoint;
bool valid(Endpoint e) { return e == TextPatternRangeEndpoint_Start || e == TextPatternRangeEndpoint_End; }
bool valid(TextUnit unit) { return unit >= TextUnit_Character && unit <= TextUnit_Document; }
size_t edge(Span s, Endpoint e) { return e == TextPatternRangeEndpoint_Start ? s.start : s.end; }
Span replace_edge(Span s, Endpoint e, size_t pos) {
    if (e == TextPatternRangeEndpoint_Start) return {pos, std::max(pos, s.end)};
    return {std::min(pos, s.start), pos};
}
Span normalized(const std::wstring& text, size_t a, size_t b) {
    if (a > b) std::swap(a, b);
    const size_t start = text_breaks::before(text, a);
    return {start, a == b ? start : text_breaks::after(text, b)};
}

bool line_break(wchar_t c) { return c == L'\r' || c == L'\n' || c == 0x2028 || c == 0x2029; }
// The common one-character move should not allocate one offset per character.
// Keep ICU on the original view so it can seek to either side of a cluster.
class Units {
    const std::wstring& text;
    bool word;
    std::unique_ptr<UBreakIterator, decltype(&ubrk_close)> breaks{nullptr, &ubrk_close};
    std::vector<size_t> stops;

    size_t next(size_t pos, bool forward) const {
        if (forward ? pos == text.size() : !pos) return pos;
        if (!breaks) {
            return forward ? *std::upper_bound(stops.begin(), stops.end(), pos)
                           : *(std::lower_bound(stops.begin(), stops.end(), pos)-1);
        }
        auto* it = breaks.get();
        auto p = forward ? ubrk_following(it, int32_t(pos)) : ubrk_preceding(it, int32_t(pos));
        // Include following whitespace in the preceding word.
        while (word && p > 0 && size_t(p) < text.size() && u_isUWhiteSpace(text[p]))
            p = forward ? ubrk_next(it) : ubrk_previous(it);
        if (p == UBRK_DONE) throw std::runtime_error("Missing text unit boundary");
        return size_t(p);
    }
public:
    Units(const TextRequest& r, TextUnit unit) : text(r.text), word(unit != TextUnit_Character) {
        if (unit <= TextUnit_Word) { // Unsupported Format promotes to Word.
            UErrorCode error = U_ZERO_ERROR;
            breaks.reset(ubrk_open(word ? UBRK_WORD : UBRK_CHARACTER, "",
                reinterpret_cast<const UChar*>(text.data()), int32_t(text.size()), &error));
            if (U_FAILURE(error) || !breaks) throw std::runtime_error("UI Automation text segmentation failed");
            return;
        }
        stops.push_back(0);
        if (unit == TextUnit_Line || unit == TextUnit_Paragraph) {
            for (size_t i = 0; i < text.size(); ++i) {
                if (!line_break(text[i])) continue;
                if (text[i] == L'\r' && i+1 < text.size() && text[i+1] == L'\n') ++i;
                if (i+1 < text.size()) stops.push_back(i+1);
            }
            // Layout provides soft wraps. Hard breaks remain navigable off screen.
            if (unit == TextUnit_Line) {
                for (const auto& line : r.lines) {
                    if (line.start && line.start < text.size())
                        stops.push_back(text_breaks::before(text, line.start));
                }
                std::sort(stops.begin(), stops.end());
                stops.erase(std::unique(stops.begin(), stops.end()), stops.end());
            }
        }
        stops.push_back(text.size()); // Page promotes to Document.
    }

    Span enclosing(size_t pos) const {
        const size_t end = next(pos, true);
        return {next(end, false), end};
    }
    size_t move(size_t pos, int count, int& moved, bool whole_unit = false) const {
        while (moved != count) {
            const auto dest = next(pos, count > 0);
            if (dest == pos || (whole_unit && dest == text.size())) break;
            pos = dest;
            moved += count > 0 ? 1 : -1;
        }
        return pos;
    }
};

bool visible(const TextRect& rect) {
    const auto& b = rect.screen;
    return b.right > b.left && b.bottom > b.top;
}

const std::vector<TextRect>& boxes(const TextRequest& r) {
    return r.characters.empty() ? r.lines : r.characters;
}

size_t hit(const TextRequest& r, UiaPoint point) {
    double best = (std::numeric_limits<double>::max)();
    size_t position = 0;
    for (const auto& rect : boxes(r)) {
        if (!visible(rect)) continue;
        const auto& b = rect.screen;
        const double x = std::clamp(point.x, double(b.left), double(b.right));
        const double y = std::clamp(point.y, double(b.top), double(b.bottom));
        const double distance = std::hypot(x-point.x, y-point.y);
        if (distance >= best) continue;
        best = distance;
        const bool trailing = (point.x >= (double(b.left)+b.right)/2) != r.rtl;
        position = trailing ? text_breaks::after(r.text, rect.end) : text_breaks::before(r.text, rect.start);
        if (distance == 0) break;
    }
    return position;
}

std::vector<Span> visible_ranges(const TextRequest& r) {
    std::vector<Span> result;
    for (const auto& box : boxes(r))
        if (visible(box)) result.push_back({box.start, box.end});
    std::sort(result.begin(), result.end(), [](Span a, Span b) { return a.start < b.start; });
    size_t used = 0;
    for (const auto s : result) {
        if (s.end > r.text.size() || s.start > s.end) continue;
        if (used && (s.start <= result[used-1].end ||
            std::all_of(r.text.begin()+result[used-1].end, r.text.begin()+s.start, line_break))) {
            result[used-1].end = std::max(result[used-1].end, s.end);
        } else result[used++] = s;
    }
    result.resize(used);
    for (auto& s : result) s = normalized(r.text, s.start, s.end);
    if (result.empty()) result.push_back({0,0});
    return result;
}

HRESULT rectangles(const TextRequest& r, Span s, SAFEARRAY** out) {
    std::vector<RECT> rects;
    if (s.start != s.end) {
        for (const auto& box : boxes(r)) {
            if (visible(box) && box.start < s.end && box.end > s.start) rects.push_back(box.screen);
        }
    }
    // Physical order allows a bidi selection to contribute several fragments per row.
    std::sort(rects.begin(), rects.end(), [](RECT a, RECT b) {
        return a.top == b.top ? a.left < b.left : a.top < b.top;
    });
    size_t used = 0;
    for (const auto b : rects) {
        if (used && rects[used-1].top == b.top && rects[used-1].bottom == b.bottom &&
            rects[used-1].right >= b.left)
            rects[used-1].right = std::max(rects[used-1].right, b.right);
        else rects[used++] = b;
    }
    if (used > ULONG_MAX/4) return E_OUTOFMEMORY;
    auto array = SafeArrayCreateVector(VT_R8, 0, ULONG(4*used));
    if (!array) return E_OUTOFMEMORY;
    auto* dst = static_cast<double*>(array->pvData);
    for (size_t i=0; i<used; ++i) {
        const auto& b = rects[i];
        *dst++ = b.left; *dst++ = b.top;
        *dst++ = double(b.right)-b.left; *dst++ = double(b.bottom)-b.top;
    }
    *out = array;
    return S_OK;
}

// Query an in-process peer instead of casting arbitrary COM pointers.
struct __declspec(uuid("01a2cee1-5f44-7d24-bee2-f601852a7e26")) RangePeer : IUnknown {
    virtual HRESULT STDMETHODCALLTYPE position(const Document& doc, Span* span) = 0;
};

class TextRange final : public Microsoft::WRL::RuntimeClass<Classic, ITextRangeProvider, RangePeer> {
    std::shared_ptr<Document> doc;
    std::atomic<Span> span;

    template<class F> HRESULT read(F call, bool geometry = false) const noexcept {
        return doc->source->inspect([&](TextRequest& r) -> HRESULT {
            if (r.target != doc->target || r.window != doc->window || r.text != doc->text)
                return UIA_E_ELEMENTNOTAVAILABLE;
            return call(r, span.load());
        }, geometry);
    }
    HRESULT peer(ITextRangeProvider* range, Span& result) const {
        if (!range) return E_INVALIDARG;
        ComPtr<RangePeer> access;
        if (FAILED(range->QueryInterface(IID_PPV_ARGS(&access)))) return E_INVALIDARG;
        return access->position(*doc, &result);
    }
    HRESULT make(Span s, ITextRangeProvider** out) const {
        auto range = Make<TextRange>(doc, s);
        return range ? range.CopyTo(out) : E_OUTOFMEMORY;
    }
    HRESULT apply(TextAction action, BOOL top) const {
        return read([&](TextRequest& r, Span s) -> HRESULT {
            if (!r.enabled) return UIA_E_ELEMENTNOTENABLED;
            if (action == TextAction::select && !r.selectable) return UIA_E_INVALIDOPERATION;
            if (action == TextAction::scroll && !r.scrollable) return S_OK;
            r.action = action;
            r.start = s.start; r.end = s.end;
            r.align_top = top != FALSE;
            r.characters.clear(); r.lines.clear();
            return doc->source->send(r);
        });
    }
public:
    TextRange(std::shared_ptr<Document> doc, Span s) : doc(std::move(doc)), span(s) {}
    IFACEMETHODIMP position(const Document& other, Span* out) override {
        if (!out) return E_POINTER;
        if (doc.get() != &other) {
            if (doc->window != other.window || doc->target != other.target ||
                (!doc->target && doc->source->owner.Get() != other.source->owner.Get())) return S_FALSE;
            if (doc->text != other.text) return UIA_E_ELEMENTNOTAVAILABLE;
        }
        *out = span.load();
        return S_OK;
    }
    IFACEMETHODIMP Clone(ITextRangeProvider** out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        return read([&](const auto&, Span s) { return make(s, out); });
    }
    IFACEMETHODIMP Compare(ITextRangeProvider* other, BOOL* out) override {
        if (!out) return E_POINTER;
        *out = FALSE;
        return read([&](const auto&, Span s) -> HRESULT {
            Span target{};
            const auto hr = peer(other, target);
            if (FAILED(hr)) return hr;
            *out = hr == S_OK && s.start == target.start && s.end == target.end;
            return S_OK;
        });
    }
    IFACEMETHODIMP CompareEndpoints(Endpoint e, ITextRangeProvider* other, Endpoint oe, int* out) override {
        if (!out) return E_POINTER;
        *out = 0;
        if (!valid(e) || !valid(oe)) return E_INVALIDARG;
        return read([&](const auto&, Span s) -> HRESULT {
            Span target{};
            const auto hr = peer(other, target);
            if (hr != S_OK) return FAILED(hr) ? hr : E_INVALIDARG;
            *out = int(edge(s,e)) - int(edge(target,oe));
            return S_OK;
        });
    }
    IFACEMETHODIMP ExpandToEnclosingUnit(TextUnit unit) override {
        if (!valid(unit)) return E_INVALIDARG;
        return read([&](const auto& r, Span s) -> HRESULT {
            if (r.text.empty()) return S_OK;
            span.store(Units(r, unit).enclosing(s.start));
            return S_OK;
        }, unit == TextUnit_Line);
    }
    IFACEMETHODIMP FindAttribute(TEXTATTRIBUTEID attribute, VARIANT expected, BOOL, ITextRangeProvider** out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        return read([&](const auto& r, Span s) -> HRESULT {
            if (attribute != UIA_IsReadOnlyAttributeId) return S_OK;
            if (expected.vt != VT_BOOL) return E_INVALIDARG;
            return r.read_only == (expected.boolVal != VARIANT_FALSE) ? make(s, out) : S_OK;
        });
    }
    IFACEMETHODIMP FindText(BSTR text, BOOL backward, BOOL ignore_case, ITextRangeProvider** out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        const auto length = SysStringLen(text);
        if (!length || length > INT_MAX) return E_INVALIDARG;
        return read([&](const auto& r, Span s) -> HRESULT {
            // A substring must not split a surrogate pair or a combining sequence.
            while (s.end - s.start >= length) {
                const int index = FindStringOrdinal(backward ? FIND_FROMEND : FIND_FROMSTART,
                    r.text.data()+s.start, int(s.end-s.start), text, int(length), ignore_case);
                if (index < 0) break;
                const auto start = s.start + size_t(index), end = start + length;
                if (text_breaks::before(r.text, start) == start && text_breaks::after(r.text, end) == end)
                    return make({start,end}, out);
                if (backward) s.end = end - 1;
                else s.start = start + 1;
            }
            return S_OK;
        });
    }
    IFACEMETHODIMP GetAttributeValue(TEXTATTRIBUTEID attribute, VARIANT* out) override {
        if (!out) return E_POINTER;
        VariantInit(out);
        return read([&](const auto& r, Span) -> HRESULT {
            if (attribute == UIA_IsReadOnlyAttributeId) {
                out->vt = VT_BOOL;
                out->boolVal = r.read_only ? VARIANT_TRUE : VARIANT_FALSE;
                return S_OK;
            }
            const auto hr = UiaGetReservedNotSupportedValue(&out->punkVal);
            if (SUCCEEDED(hr)) out->vt = VT_UNKNOWN;
            return hr;
        });
    }
    IFACEMETHODIMP GetBoundingRectangles(SAFEARRAY** out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        return read([&](const auto& r, Span s) { return rectangles(r, s, out); }, true);
    }
    IFACEMETHODIMP GetEnclosingElement(IRawElementProviderSimple** out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        return read([&](const auto&, Span) { return doc->source->owner.CopyTo(out); });
    }
    IFACEMETHODIMP GetText(int max_length, BSTR* out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (max_length < -1) return E_INVALIDARG;
        return read([&](const auto& r, Span s) -> HRESULT {
            if (max_length >= 0 && size_t(max_length) < s.end - s.start)
                s.end = text_breaks::before(r.text, s.start+size_t(max_length));
            *out = SysAllocStringLen(r.text.data()+s.start, UINT(s.end-s.start));
            return *out ? S_OK : E_OUTOFMEMORY;
        });
    }
    IFACEMETHODIMP Move(TextUnit unit, int count, int* out) override {
        if (!out) return E_POINTER;
        *out = 0;
        if (!valid(unit)) return E_INVALIDARG;
        return read([&](const auto& r, Span s) -> HRESULT {
            if (r.text.empty() || !count) return S_OK;
            const Units units(r, unit);
            if (s.start == s.end) {
                const auto pos = units.move(s.start, count, *out);
                span.store({pos,pos});
            } else {
                const auto start = units.enclosing(s.start).start;
                span.store(units.enclosing(units.move(start, count, *out, true)));
            }
            return S_OK;
        }, unit == TextUnit_Line);
    }
    IFACEMETHODIMP MoveEndpointByUnit(Endpoint e, TextUnit unit, int count, int* out) override {
        if (!out) return E_POINTER;
        *out = 0;
        if (!valid(e) || !valid(unit)) return E_INVALIDARG;
        return read([&](const auto& r, Span s) -> HRESULT {
            if (!count || r.text.empty()) return S_OK;
            const auto dest = Units(r,unit).move(edge(s,e), count, *out);
            span.store(replace_edge(s,e,dest));
            return S_OK;
        }, unit == TextUnit_Line);
    }
    IFACEMETHODIMP MoveEndpointByRange(Endpoint e, ITextRangeProvider* other, Endpoint oe) override {
        if (!valid(e) || !valid(oe)) return E_INVALIDARG;
        return read([&](const auto&, Span s) -> HRESULT {
            Span target{};
            const auto hr = peer(other, target);
            if (hr != S_OK) return FAILED(hr) ? hr : E_INVALIDARG;
            span.store(replace_edge(s,e,edge(target,oe)));
            return S_OK;
        });
    }
    IFACEMETHODIMP Select() override { return apply(TextAction::select, FALSE); }
    IFACEMETHODIMP AddToSelection() override {
        return read([](const auto&, Span) -> HRESULT { return UIA_E_INVALIDOPERATION; });
    }
    IFACEMETHODIMP RemoveFromSelection() override { return AddToSelection(); }
    IFACEMETHODIMP ScrollIntoView(BOOL top) override { return apply(TextAction::scroll, top); }
    IFACEMETHODIMP GetChildren(SAFEARRAY** out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        return read([&](const auto&, Span) -> HRESULT {
            *out = SafeArrayCreateVector(VT_UNKNOWN, 0, 0);
            return *out ? S_OK : E_OUTOFMEMORY;
        });
    }
};

class TextProvider final : public Microsoft::WRL::RuntimeClass<Classic, ITextProvider> {
    std::shared_ptr<Source> source;

    HRESULT range(TextRequest& r, Span s, ITextRangeProvider** out) const {
        auto item = Make<TextRange>(std::make_shared<Document>(source, r), s);
        return item ? item.CopyTo(out) : E_OUTOFMEMORY;
    }
    HRESULT ranges(TextRequest& r, const std::vector<Span>& spans, SAFEARRAY** out) const {
        auto doc = std::make_shared<Document>(source, r);
        if (spans.size() > LONG_MAX) return E_OUTOFMEMORY;
        std::unique_ptr<SAFEARRAY, decltype(&SafeArrayDestroy)> array(
            SafeArrayCreateVector(VT_UNKNOWN, 0, ULONG(spans.size())), &SafeArrayDestroy);
        if (!array) return E_OUTOFMEMORY;
        for (LONG i=0; i<LONG(spans.size()); ++i) {
            auto item = Make<TextRange>(doc, spans[i]);
            if (!item) return E_OUTOFMEMORY;
            const auto hr = SafeArrayPutElement(array.get(), &i, static_cast<ITextRangeProvider*>(item.Get()));
            if (FAILED(hr)) return hr;
        }
        *out = array.release();
        return S_OK;
    }
public:
    explicit TextProvider(std::shared_ptr<Source> source) : source(std::move(source)) {}
    IFACEMETHODIMP GetSelection(SAFEARRAY** out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        return source->inspect([&](TextRequest& r) -> HRESULT {
            if (!r.selectable) return S_OK;
            return ranges(r, {normalized(r.text, r.anchor, r.caret)}, out);
        });
    }
    IFACEMETHODIMP GetVisibleRanges(SAFEARRAY** out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        return source->inspect([&](TextRequest& r) { return ranges(r, visible_ranges(r), out); }, true);
    }
    IFACEMETHODIMP RangeFromChild(IRawElementProviderSimple*, ITextRangeProvider** out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        return source->inspect([](const auto&) -> HRESULT { return E_INVALIDARG; });
    }
    IFACEMETHODIMP RangeFromPoint(UiaPoint point, ITextRangeProvider** out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (!std::isfinite(point.x) || !std::isfinite(point.y)) return E_INVALIDARG;
        return source->inspect([&](TextRequest& r) {
            const auto pos = hit(r, point);
            return range(r, {pos,pos}, out);
        }, true);
    }
    IFACEMETHODIMP get_DocumentRange(ITextRangeProvider** out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        return source->inspect([&](TextRequest& r) { return range(r, {0,r.text.size()}, out); });
    }
    IFACEMETHODIMP get_SupportedTextSelection(SupportedTextSelection* out) override {
        if (!out) return E_POINTER;
        *out = SupportedTextSelection_None;
        return source->inspect([&](const auto& r) -> HRESULT {
            if (r.selectable) *out = SupportedTextSelection_Single;
            return S_OK;
        });
    }
};
}

HRESULT text_provider(IRawElementProviderSimple* enclosing, TextHandler handler, IUnknown** out) noexcept {
    if (!out) return E_POINTER;
    *out = nullptr;
    if (!enclosing || !handler) return E_INVALIDARG;
    return protect([&]() -> HRESULT {
        auto source = std::make_shared<Source>();
        source->owner = enclosing;
        source->send = std::move(handler);
        auto provider = Make<TextProvider>(std::move(source));
        if (!provider) return E_OUTOFMEMORY;
        *out = static_cast<ITextProvider*>(provider.Detach());
        return S_OK;
    });
}
}
