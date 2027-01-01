#pragma once
#include <windows.h>
#include <objbase.h>
#include <oleauto.h>
#include <UIAutomation.h>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace accessibility {
enum class TextAction { inspect, select, scroll };

// Half-open UTF-16 offsets, with clipped screen coordinates in physical pixels.
struct TextRect {
    size_t start{}, end{};
    RECT screen{};
};

struct TextRequest {
    TextAction action = TextAction::inspect;
    size_t start{}, end{};
    bool align_top{}, geometry{};
    // On select/scroll this is the expected text, checked again on the UI thread.
    std::wstring text;
    size_t anchor{}, caret{};
    bool enabled{true}, read_only{true}, selectable{}, scrollable{}, rtl{};
    std::vector<TextRect> characters, lines;
    uint64_t target{};
    HWND window{};
};

using TextHandler = std::function<HRESULT(TextRequest&)>;
HRESULT text_provider(IRawElementProviderSimple* enclosing, TextHandler handler, IUnknown** out) noexcept;
}
