#pragma once
#include <sunfleck/ui.h>
#include <memory>
#include <span>
#include <vector>

struct UiOverlay;

namespace native_control {
struct State;
using Registry = std::vector<std::weak_ptr<State>>;
#ifdef _WIN32
ui_result attach(Registry& controls, ui_node& node, void* parent, void* child, ui_native_control_ownership ownership);
void* handle(const ui_node& node);
bool focused(const ui_node& node);
ui_node* find(const Registry& controls, void* child);
void arrange(Registry& controls, std::span<ui_node* const> order, std::span<const UiOverlay> overlays,
             const ui_node* dialog);
#endif
}
