#pragma once

#include "fluent_icons.h"
#include "ui_tree.h"
#include "utf8_text.h"

namespace command_options {
inline constexpr std::string_view appearances[] = {"Default", "Primary", "Secondary", "Subtle", "Transparent", "Danger"};
inline constexpr std::string_view overflow_modes[] = {"Auto", "Never", "Always"};

inline bool property(ui_node_kind kind, ui_property key) {
    if (key == UI_PROPERTY_SOURCE) return kind == UI_ICON;
    if (key == UI_PROPERTY_MINIMUM || key == UI_PROPERTY_MAXIMUM) return devtools::range_control(kind);
    if (key == UI_PROPERTY_SMALL_CHANGE) return kind == UI_SLIDER || kind == UI_SPIN_BOX;
    if (key == UI_PROPERTY_IS_THREE_STATE) return kind == UI_CHECK_BOX;
    if (key == UI_PROPERTY_IS_EQUAL_WIDTH) return kind == UI_COMMAND_BAR || kind == UI_TAB_VIEW;
    if (key == UI_PROPERTY_ACCESSIBLE_NAME) return kind == UI_BUTTON || kind == UI_TOGGLE_BUTTON || kind == UI_CHECK_BOX ||
        kind == UI_ICON || kind == UI_COMMAND_BAR;
    return (kind == UI_BUTTON || kind == UI_TOGGLE_BUTTON || kind == UI_CHECK_BOX) && (key == UI_PROPERTY_ICON ||
        key == UI_PROPERTY_APPEARANCE || key == UI_PROPERTY_TOOL_TIP || key == UI_PROPERTY_OVERFLOW);
}

inline std::string_view canonical(std::span<const std::string_view> options, std::string_view name) {
    for (auto value : options) if (name == value) return value;
    return {};
}

// Validation is identical for literals, resources, bindings and native setters.
inline bool valid(ui_property key, const ui_binding_value& value) {
    if (key >= UI_PROPERTY_MINIMUM && key <= UI_PROPERTY_SMALL_CHANGE && value.kind == UI_VALUE_DOUBLE)
        return std::isfinite(value.number) && (key != UI_PROPERTY_SMALL_CHANGE || value.number > 0);
    if (key >= UI_PROPERTY_MINIMUM && key <= UI_PROPERTY_SMALL_CHANGE)
        return value.kind == UI_VALUE_INT && value.integer >= (key == UI_PROPERTY_SMALL_CHANGE ? 1 : 0) && value.integer <= INT32_MAX;
    if (key == UI_PROPERTY_IS_EQUAL_WIDTH || key == UI_PROPERTY_IS_THREE_STATE)
        return value.kind == UI_VALUE_BOOL && (value.integer == 0 || value.integer == 1);
    if (value.kind != UI_VALUE_STRING || !value.string) return false;
    const std::string_view text(value.string);
    if (key == UI_PROPERTY_APPEARANCE) return !canonical(appearances, text).empty();
    if (key == UI_PROPERTY_OVERFLOW) return !canonical(overflow_modes, text).empty();
    if (key == UI_PROPERTY_ICON || key == UI_PROPERTY_SOURCE) {
        if (!text.starts_with("app:")) return text.empty() || fluent_icons::contains(text);
        if (text.size() <= 4 || text.size() > 1024) return false;
    }
    (void)utf8_text::decode(value.string);
    return true;
}

inline void assign(ui_node& node, ui_property key, const ui_binding_value& value) {
    switch (key) {
    case UI_PROPERTY_ICON: case UI_PROPERTY_SOURCE: node.icon_name = value.string; break;
    case UI_PROPERTY_APPEARANCE: node.appearance = canonical(appearances, value.string); break;
    case UI_PROPERTY_OVERFLOW: node.overflow_mode = canonical(overflow_modes, value.string); break;
    case UI_PROPERTY_ACCESSIBLE_NAME: node.accessible_name = value.string; break;
    case UI_PROPERTY_TOOL_TIP: node.tool_tip = utf8_text::decode(value.string); break;
    case UI_PROPERTY_IS_EQUAL_WIDTH: node.equal_width = value.integer != 0; break;
    case UI_PROPERTY_MINIMUM: node.minimum = value.kind == UI_VALUE_DOUBLE ? value.number : double(value.integer); break;
    case UI_PROPERTY_MAXIMUM: node.maximum = value.kind == UI_VALUE_DOUBLE ? value.number : double(value.integer); break;
    case UI_PROPERTY_SMALL_CHANGE: node.small_change = value.kind == UI_VALUE_DOUBLE ? value.number : double(value.integer); break;
    case UI_PROPERTY_IS_THREE_STATE: node.three_state = value.integer != 0; break;
    default: break;
    }
}
}
