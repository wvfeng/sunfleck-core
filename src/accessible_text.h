#pragma once
#include <sunfleck/ui.h>
#include <string_view>

namespace accessible_text {
struct Content {
    std::wstring_view text;
    size_t anchor{}, caret{};
    bool read_only{}, selectable{};
};
ui_result read(ui_node& node, Content& value);
bool boundary(std::wstring_view text, size_t pos);
}
