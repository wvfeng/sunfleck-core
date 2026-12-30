#pragma once
#include <sunfleck/ui.h>

namespace editable_choice {
bool composing(const ui_node& editor);
ui_result typed(ui_node& editor);
bool key(ui_node& editor, unsigned key, bool repeat, ui_result& result, bool& confirmed);
void leaving(ui_node* previous, ui_node* next);
ui_node* activate(ui_node& list, uint64_t identity);
}
