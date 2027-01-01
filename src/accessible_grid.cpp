#include "accessible_grid.h"
#include "fleck.h"
#include "tree_edit_scope.h"
#include "ui_tree.h"
#include "utf8_text.h"
#include <algorithm>
#include <charconv>
#include <cstring>

namespace {
using namespace accessible_grid;

// Keep a provider/getter from replacing this grid, its columns or the view
// while we hold references into them. Match the normal grid provider contract.
struct ReadScope {
    TreeEditScope tree;
    bool& reading;
    explicit ReadScope(ui_app& app) : tree(app), reading(reading_cell(app)) { reading = true; }
    ~ReadScope() { reading = false; }
};

template<class Action>
ui_result query(ui_node* grid, Action action)
{
    if (!grid || grid->kind != UI_DATA_GRID) return UI_ERROR_INVALID_ARGUMENT;
    if (const auto status = binding_app_check(grid->owner); status != UI_OK) return status;
    try {
        if (grid->table && grid->items_source && grid->items_source->collection) {
            const auto& table = *grid->table;
            if ((!table.sort_path.empty() || !table.depth_path.empty()) &&
                table.sorted_revision != grid->items_source->collection->revision) {
                ReadScope scope(*grid->owner);
                if (const auto status = prepare_order(*grid); status != UI_OK) return status;
            }
        }
        return action(*grid);
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
      catch (const std::range_error&) { return UI_ERROR_INVALID_ARGUMENT; }
      catch (...) { return UI_ERROR_INVALID_STATE; }
}

ui_result copy(const std::string& value, char* text, size_t* size)
{
    const auto required = value.size() + 1;
    if (text && *size < required) {
        *size = required;
        return UI_ERROR_BUFFER_TOO_SMALL;
    }
    if (text) std::memcpy(text, value.c_str(), required);
    *size = required;
    return UI_OK;
}

ui_rect clipped(layout::Rect rect, layout::Rect clip)
{
    const int x = std::max(rect.left, clip.left), y = std::max(rect.top, clip.top);
    const int right = std::min(rect.right, clip.right), bottom = std::min(rect.bottom, clip.bottom);
    if (x >= right || y >= bottom) return {};
    return {x, y, right - x, bottom - y};
}

ui_rect header_bounds(const ui_node& grid, uint32_t column)
{
    const auto& table = *grid.table;
    if (!grid.is_visible() || !grid.scroll_dpi || table.columns[column].hidden() ||
        table.column_slot(column) == UINT32_MAX) return {};
    const auto scale = double(grid.scroll_dpi) / 96;
    const bool frozen = column < table.frozen;
    double left = frozen ? table.left : table.scroll_left;
    for (auto i = frozen ? 0u : table.first; i < column; ++i) left += table.columns[i].width * scale;
    const auto right = std::min(double(table.header.right), left + table.columns[column].width * scale);
    left = std::max(left, frozen ? table.left : table.divider);
    if (left >= right || table.header.top >= table.header.bottom) return {};
    const layout::Box area{left, table.header.top, right, table.header.bottom};
    return clipped(affine::bounds(grid.world_transform, area), grid.visible);
}

const CollectionItem* item_at(const ui_node& grid, uint32_t row)
{
    if (!grid.table || !grid.items_source || !grid.items_source->collection || row >= grid.item_count()) return nullptr;
    const auto& items = grid.items_source->collection->items;
    const auto index = grid.table->source_index(row);
    return index < items.size() ? &items[index] : nullptr;
}

bool current(const ui_node& grid)
{
    return grid.table && grid.items_source && grid.items_source->collection && !grid.items_refresh_pending &&
        grid.realized_source_id == grid.items_source->debug_id &&
        grid.realized_items_revision == grid.items_source->collection->revision;
}

const ui_node* realized_row(const ui_node& grid, uint32_t row, uint64_t id)
{
    if (!current(grid) || row < grid.first_realized) return nullptr;
    const auto& rows = grid.item_panel().children;
    const auto index = row - grid.first_realized;
    if (index >= rows.size() || rows[index]->collection_item_id != id) return nullptr;
    return rows[index];
}

const ui_node* presenter(const ui_node& grid, const ui_node& row)
{
    if (row.children.empty()) return nullptr;
    auto* host = row.children.front();
    if (!grid.item_template) return host;
    const auto slot = grid.table->presenter;
    return slot < host->children.size() ? host->children[slot] : nullptr;
}

const ui_node* realized_cell(const ui_node& grid, const ui_node* row, uint32_t column)
{
    if (!row || grid.table->columns[column].hidden()) return nullptr;
    const auto slot = grid.table->column_slot(column);
    const auto* cells = presenter(grid, *row);
    return cells && slot < cells->children.size() ? cells->children[slot] : nullptr;
}

void append(std::string& text, const std::string& part)
{
    if (part.empty()) return;
    if (!text.empty()) text += ' ';
    text += part;
}

// Never fall back from a realized password editor to its model's plain text.
void visual_text(const ui_node& node, std::string& text)
{
    if (node.kind == UI_PASSWORD_BOX || node.visibility != UI_VISIBLE) return;
    if (node.kind == UI_COMBO_BOX) {
        const auto& items = node.item_panel().children;
        if (!node.selection_cleared && node.value < items.size()) visual_text(*items[node.value], text);
        return;
    }
    const auto label = node.accessible_label();
    if (!label.empty()) {
        append(text, utf8_text::encode(label));
        return;
    }
    for (const auto* child : node.children) visual_text(*child, text);
}

bool password(const fleck::Element& element)
{
    return element.kind == UI_PASSWORD_BOX || std::any_of(element.children.begin(), element.children.end(), password);
}

bool sensitive(const DataGridColumn& column)
{
    const auto protected_template = [](const auto& entry) { return entry.second && password(*entry.second); };
    return (column.cell_template && password(*column.cell_template)) ||
           (column.edit_template && password(*column.edit_template)) ||
           std::any_of(column.templates.begin(), column.templates.end(), protected_template) ||
           std::any_of(column.edit_templates.begin(), column.edit_templates.end(), protected_template);
}

ui_result scalar_text(ui_model& model, const std::string& path, bool editable, std::string& text)
{
    if (path.empty() || (!model.properties.contains(path) && path.find_first_of("./[") == path.npos)) return UI_OK;
    BindingValue field;
    if (auto status = binding_read_value(model, path, field); status != UI_OK) return status;
    const auto& property = model.properties.at(path);
    if (property.is_null || property.unresolved) return UI_OK;
    const auto& value = field.value;
    if (value.kind == UI_VALUE_STRING) {
        text = field.text;
    } else if (property.managed && model.converters.contains("__SunfleckDisplayText")) {
        // Reuse the CLR adapter's typed/culture-aware display projection.
        auto& converter = model.converters.at("__SunfleckDisplayText");
        ui_binding_value args[2]{}, output{};
        args[0].kind = args[1].kind = UI_VALUE_STRING;
        args[0].string = path.c_str();
        args[1].string = "";
        if (auto status = converter.convert(converter.context, args, 2, &output); status != UI_OK) return status;
        if (output.kind != UI_VALUE_STRING || !output.string) return UI_ERROR_INVALID_STATE;
        text = output.string;
    } else if (value.kind == UI_VALUE_BOOL) {
        text = value.integer ? "true" : "false";
    } else if (value.kind == UI_VALUE_INT) {
        text = std::to_string(value.integer);
    } else if (value.kind == UI_VALUE_DOUBLE && editable && property.set) {
        char buffer[64];
        const auto converted = std::to_chars(buffer, buffer + sizeof(buffer), value.number);
        if (converted.ec != std::errc{}) return UI_ERROR_INVALID_ARGUMENT;
        text.assign(buffer, converted.ptr);
    } else if (value.kind == UI_VALUE_DOUBLE || value.kind == UI_VALUE_DECIMAL) {
        if (value.kind == UI_VALUE_DECIMAL) {
            const auto number = ui_value_as_decimal(value);
            char buffer[UI_DECIMAL_TEXT_CAPACITY];
            if (auto status = ui_decimal_format(&number, buffer, sizeof(buffer), nullptr); status != UI_OK) return status;
            text = buffer;
        } else text = std::to_string(value.number);
        if (property.decimal_separator == ',') std::replace(text.begin(), text.end(), '.', ',');
    }
    return UI_OK;
}

ui_result template_text(const fleck::Element& element, ui_model* model, std::string& text)
{
    if (element.kind == UI_PASSWORD_BOX) return UI_OK;
    std::string part = element.text;
    for (const auto& binding : element.bindings) {
        if (binding.property != UI_PROPERTY_TEXT && binding.property != UI_PROPERTY_CONTENT) continue;
        if (!model || binding.source != fleck::Binding::Context) continue;
        if (auto status = scalar_text(*model, binding.path, false, part); status != UI_OK) return status;
    }
    append(text, part);
    for (const auto& child : element.children)
        if (auto status = template_text(child, model, text); status != UI_OK) return status;
    return UI_OK;
}

ui_result read_text(ui_node& grid, const CollectionItem& item, uint32_t row, uint32_t column,
                    const ui_node* visual, std::string& text)
{
    const auto& table = *grid.table;
    const auto& col = table.columns[column];
    if (col.hidden() || sensitive(col)) return UI_OK;
    if (visual) {
        visual_text(*visual, text);
        return UI_OK;
    }
    ReadScope scope(*grid.owner);
    if (col.cell_template) return template_text(*col.cell_template, item.model, text);
    if (item.model) return scalar_text(*item.model, col.path, col.editable, text);
    if (table.provider) {
        if (const auto* value = table.provider(table.provider_context, item.identity, row, col.path.c_str())) {
            text = value;
            (void)utf8_text::decode(text);
        }
    }
    return UI_OK;
}
}

accessible_grid::Viewport accessible_grid::viewport(const ui_node& grid)
{
    Viewport view;
    if (!current(grid) || !grid.is_visible()) return view;
    const auto& table = *grid.table;
    view.frozen_count = table.frozen;
    view.first_column = table.first;
    view.column_count = table.visible - table.frozen;
    const auto& rows = grid.item_panel().children;
    for (uint32_t i = 0; i < rows.size(); ++i) {
        if (!rows[i]->is_visible() || !clipped(rows[i]->visible, grid.visible).width) continue;
        if (!view.row_count) view.first_row = grid.first_realized + i;
        view.row_count = grid.first_realized + i - view.first_row + 1;
    }
    return view;
}

bool accessible_grid::locate(const ui_node& grid, const ui_node* editor, uint32_t& row, uint32_t& column)
{
    if (!editor || !current(grid)) return false;
    const auto* container = editor->grid_row();
    if (!container || container->item_owner() != &grid) return false;
    const auto* cells = presenter(grid, *container);
    if (!cells) return false;
    auto* cell = editor;
    while (cell && cell->parent != cells) cell = cell->parent;
    if (!cell) return false;
    const auto position = std::find(cells->children.begin(), cells->children.end(), cell);
    const auto slot = static_cast<uint32_t>(position - cells->children.begin());
    if (position == cells->children.end() || slot >= grid.table->visible) return false;
    const auto& rows = grid.item_panel().children;
    const auto found = std::find(rows.begin(), rows.end(), container);
    if (found == rows.end()) return false;
    row = grid.first_realized + static_cast<uint32_t>(found - rows.begin());
    column = grid.table->logical_column(slot);
    return true;
}

ui_result ui_data_grid_accessible_size(ui_node* grid, uint32_t* rows, uint32_t* columns)
{
    if (!rows || !columns) return UI_ERROR_INVALID_ARGUMENT;
    return query(grid, [&](ui_node& host) {
        *rows = host.items_source ? static_cast<uint32_t>(host.item_count()) : 0;
        *columns = host.table ? static_cast<uint32_t>(host.table->columns.size()) : 0;
        return UI_OK;
    });
}

ui_result ui_data_grid_accessible_header(ui_node* grid, uint32_t column, char* text, size_t* size, ui_rect* bounds)
{
    if ((!size && text) || (!size && !bounds)) return UI_ERROR_INVALID_ARGUMENT;
    return query(grid, [&](ui_node& host) {
        if (!host.table || column >= host.table->columns.size()) return UI_ERROR_INVALID_ARGUMENT;
        if (bounds) *bounds = header_bounds(host, column);
        return size ? copy(utf8_text::encode(host.table->columns[column].header), text, size) : UI_OK;
    });
}

ui_result ui_data_grid_accessible_cell(ui_node* grid, uint32_t row, uint32_t column, char* text, size_t* size,
                                       ui_grid_accessible_cell* info)
{
    if ((!size && text) || (!size && !info)) return UI_ERROR_INVALID_ARGUMENT;
    return query(grid, [&](ui_node& host) {
        const auto* item = item_at(host, row);
        if (!item || column >= host.table->columns.size()) return UI_ERROR_INVALID_ARGUMENT;
        const auto& table = *host.table;
        const auto* container = realized_row(host, row, item->identity);
        const auto* visual = realized_cell(host, container, column);
        if (info) {
            *info = {};
            info->identity = item->identity;
            info->selected = table.cell_selection ? table.cell_selection->contains(item->identity, column) :
                table.multiple ? table.selected_rows.contains(item->identity) : host.selected_identity == item->identity;
            info->frozen = column < table.frozen_count;
            if (visual) {
                info->editing = (container->cell_edit && container->cell_edit->column == column) ||
                    (visual->grid_cell_editor && binding_node_focused(visual, true));
                if (visual->is_visible()) info->bounds = clipped(visual->visible, host.visible);
                info->visible = info->bounds.width > 0;
            }
        }
        if (!size) return UI_OK;
        std::string value;
        if (auto status = read_text(host, *item, row, column, visual, value); status != UI_OK) return status;
        return copy(value, text, size);
    });
}

ui_result ui_data_grid_scroll_cell_into_view(ui_node* grid, uint32_t row, uint32_t column)
{
    return query(grid, [&](ui_node& host) {
        const auto* item = item_at(host, row);
        if (!item || column >= host.table->columns.size() || host.table->columns[column].hidden())
            return UI_ERROR_INVALID_ARGUMENT;
        return ui_node_reveal_item(&host, item->identity, column, UI_REVEAL_ONLY);
    });
}
