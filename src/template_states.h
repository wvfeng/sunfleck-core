#pragma once
#include "ui_tree.h"
#include "fleck.h"

namespace template_states {
using State = ui_node::ItemState;
ui_node* host(ui_node& node);
ui_result refresh(ui_node& node, ui_node::ItemStateBinding& binding);

struct Source {
    const char* name;
    State state;
};

inline constexpr Source sources[] = {
    {"IsEnabled", State::Enabled}, {"IsFocused", State::Focused},
    {"IsKeyboardFocusWithin", State::FocusWithin}, {"IsMouseOver", State::MouseOver},
    {"IsPressed", State::Pressed}, {"IsChecked", State::Checked},
    {"IsExpanded", State::Expanded}, {"IsSelected", State::Selected},
    {"IsEditing", State::Editing}
};

inline bool host_property(ui_property property) {
    switch (property) {
    case UI_PROPERTY_PADDING:
    case UI_PROPERTY_CORNER_RADIUS:
    case UI_PROPERTY_OPACITY:
    case UI_PROPERTY_VISIBILITY:
    case UI_PROPERTY_IS_HIT_TEST_VISIBLE:
    case UI_PROPERTY_CLIP_TO_BOUNDS:
    case UI_PROPERTY_FOREGROUND:
    case UI_PROPERTY_FONT_SIZE:
        return true;
    default:
        return false;
    }
}

inline bool supports(ui_node_kind kind, State state) {
    kind = implementation_kind(kind);
    switch (state) {
    case State::Pressed: return is_interactive(kind);
    case State::Checked: return devtools::boolean_target(kind);
    case State::Expanded: return kind == UI_EXPANDER || kind == UI_COMBO_BOX || kind == UI_TREE_ITEM;
    case State::Selected: return is_list_item_or_row(kind) || kind == UI_TREE_ITEM;
    case State::Editing: return false;
    default: return true;
    }
}

// Data templates may be shared between different collection hosts.
inline bool item_source(State state) {
    return state != State::Checked && state != State::Pressed;
}
}
