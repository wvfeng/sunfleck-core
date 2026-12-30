#pragma once
#include <sunfleck/ui.h>
#include <map>
#include <string>
#include <string_view>

namespace numeric_box {
using Attributes = std::map<std::string, std::string>;
bool configure(const Attributes& attributes, ui_numeric_options& options);
bool attribute(std::string_view name);
ui_result assign(ui_node& editor, std::wstring_view invariant);
ui_result draft(const ui_node& editor, ui_decimal& amount, bool& present);
void format(ui_node& editor, bool editing);
void replace(ui_node& editor, const std::wstring& text);
bool composing(ui_node& editor);
}
