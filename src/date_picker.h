#pragma once
#include <sunfleck/ui.h>

namespace date_picker {
bool root(const ui_node& node);
ui_result localize(ui_node& node, bool preview);
ui_result typed(ui_node& editor);
bool key(ui_node& editor, unsigned code, unsigned modifiers, bool repeat, ui_result& result, bool& confirmed);
void leaving(ui_node* previous, ui_node* next);
ui_node* editor(ui_node& button);
ui_result activate(ui_node& button, bool& confirmed);
}
