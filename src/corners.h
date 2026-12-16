#pragma once
#include <sunfleck/ui.h>
#include <array>
#include <string_view>

namespace corners {
inline constexpr std::string_view names[]{"Inherit", "Fixed", "Concentric", "Adaptive"};
inline bool property(ui_property p) { return p == UI_PROPERTY_CORNER_MODE || p == UI_PROPERTY_CHILD_CORNER_MODE; }
inline bool parse(std::string_view text, ui_corner_mode& result) {
    for (unsigned i = 0; i < std::size(names); ++i) {
        if (text == names[i]) { result = ui_corner_mode(i); return true; }
    }
    return false;
}
inline bool supported(ui_node_kind kind) {
    switch (kind) {
    case UI_BORDER: case UI_CARD: case UI_BUTTON: case UI_TOGGLE_BUTTON: case UI_ICON_BUTTON:
    case UI_TEXT_BOX: case UI_PASSWORD_BOX: case UI_TEXT_AREA: case UI_SEARCH_BOX: case UI_COMBO_BOX:
    case UI_LIST_ITEM: case UI_TAB_ITEM: case UI_TREE_ITEM:
    case UI_POPUP: case UI_DIALOG: case UI_CONTEXT_MENU: case UI_TOOLTIP:
        return true;
    default: return false;
    }
}
using Radii = std::array<double, 4>;
struct Result {
    Radii radius{}; // logical units, clockwise from top left
    ui_corner_mode mode = UI_CORNER_INHERIT;
    const char* source = nullptr;
    double base = 0;
    Radii distances{}; // left, top, right, bottom
    Radii parent_radius{};
    bool has_parent = false;
};
}
