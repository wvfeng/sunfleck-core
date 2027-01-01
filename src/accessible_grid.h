#pragma once
#include <sunfleck/ui.h>

namespace accessible_grid {
// Half-open visible ranges. The frozen prefix precedes the scrolling
// range. Hidden columns inside either range have empty bounds.
struct Viewport {
    uint32_t first_row = 0, row_count = 0;
    uint32_t frozen_count = 0, first_column = 0, column_count = 0;
};
Viewport viewport(const ui_node& grid);
bool locate(const ui_node& grid, const ui_node* editor, uint32_t& row, uint32_t& column);

// The host owns the sort/hierarchy cache and the provider callback guard.
ui_result prepare_order(ui_node& grid);
bool& reading_cell(ui_app& app);
}
