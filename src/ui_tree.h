#pragma once
#include <functional>
#include <bitset>
#include <algorithm>
#include <cmath>
#include "visual_layout.h"
#include "timeline.h"
#include "affine.h"
#include "layout_cache.h"
#include "text_pages.h"
#include "input/text_history.h"
#include "grid_layout.h"
#include "border.h"
#include "geometry.h"
#include "control_options.h"
#include "drawing_commands.h"
#include "visual_state.h"
#include "text_format.h"
#include <sunfleck/ui.h>
#include "gallery.h"
#include "document.h"
#include "binding.h"
#include "async_command.h"
#include "devtools.h"
#include "property.h"

#include <memory>
#include <optional>
#include <string>

struct ui_text_source {
    ui_app* owner;
    std::wstring value;
    std::vector<std::pair<ui_model*, std::string>> property_observers;
};

struct ui_command {
    ui_app* owner;
    ui_node_action action;
    void* context;
    bool task_adapter = false;
    ui_can_execute query = nullptr;
    void* query_context = nullptr;
    void (*started)(void*) = nullptr;
    ui_async_command_options async{};
    ui_external_command_options external{};
    std::shared_ptr<AsyncCommandRun> run;
    bool asynchronous() const { return async.execute || external.begin; }
};

namespace fleck { struct Element; }
inline bool grid_column_size(std::string_view text, grid_layout::Track& size) {
    std::vector<grid_layout::Track> tracks;
    if (text.find_first_of(",@") != text.npos || !grid_layout::parse_tracks(text, tracks)) return false;
    size = tracks.front();
    return size.unit != grid_layout::Unit::pixels || size.value == 0 ||
           (size.value >= 16 && size.value <= visual_layout::maximum_extent);
}
struct DataGridColumn {
    std::string path;
    std::wstring header;
    double width = 120;
    bool editable = true;
    std::shared_ptr<const fleck::Element> edit_template;
    ui_item_template_selector edit_selector = nullptr, selector = nullptr;
    void* edit_context = nullptr;
    void* selector_context = nullptr;
    grid_layout::Track size{grid_layout::Unit::pixels, width};
    bool hidden() const { return size.unit == grid_layout::Unit::pixels && !size.value; }
    std::string header_path, width_path;
    std::string header_resource, width_resource;
    bool write_width = false;
    std::string edit_selector_path;
    std::map<std::string, std::shared_ptr<const fleck::Element>> edit_templates;
    std::shared_ptr<const fleck::Element> cell_template;
    std::string selector_path;
    std::map<std::string, std::shared_ptr<const fleck::Element>> templates;
    bool one_time = false;
    bool explicit_update = false;
};
struct GridCellSelection {
    ui_grid_cell_selection range{};
    // One stable identity per row, independent of the number of selected columns.
    std::vector<uint64_t> rows;
    uint64_t domain = 0;
    int64_t revision = -1;
    bool dragging = false;
    bool contains(uint64_t identity, uint32_t column) const {
        return column >= std::min(range.anchor_column, range.active_column) &&
            column <= std::max(range.anchor_column, range.active_column) &&
            std::binary_search(rows.begin(), rows.end(), identity);
    }
};
struct DataGridState {
    std::vector<DataGridColumn> columns;
    ui_grid_changed_handler changed = nullptr;
    void* changed_context = nullptr;
    std::string depth_path;
    bool single_binding = false;
    uint64_t selected_model = 0;
    uint64_t selection_model = 0;
    int64_t selected_revision = -1;
    std::set<uint64_t> collapsed, branches;
    std::vector<uint32_t> depths;
    uint32_t hierarchy_levels = 0;
    uint32_t presenter = 0;
    std::vector<std::pair<layout::Rect, uint64_t>> expanders;
    uint32_t sort_column = UINT32_MAX;
    uint32_t source_index(uint32_t index) const { return index < order.size() ? order[index] : index; }
    std::shared_ptr<const fleck::Element> visible_cells;
    ui_data_grid_cell_provider provider = nullptr;
    void* provider_context = nullptr;
    bool automatic = true;
    bool multiple = false;
    std::set<uint64_t> selected_rows;
    std::optional<GridCellSelection> cell_selection;
    uint64_t selection_source = 0;
    int64_t selection_revision = -1;
    // A row realizes a fixed prefix followed by one virtualized scrolling range.
    // Keep the requested count independent of the current column source and viewport.
    uint32_t frozen_count = 0, frozen = 0, realized_frozen = 0, realized_first = 0, first = 0, visible = 0;
    layout::Rect header{};
    double left = 0, divider = 0, scroll_left = 0;
    uint32_t logical_column(uint32_t slot) const {
        return slot < frozen ? slot : first + (slot - frozen);
    }
    uint32_t column_slot(uint32_t column) const {
        if (column < frozen) return column;
        return column >= first && column-first < visible-frozen ? frozen + (column-first) : UINT32_MAX;
    }
    uint32_t column_at(double x, double scale, double resize_margin = 0, bool* resizing = nullptr) const {
        if (resizing) *resizing = false;
        if (x < header.left || x >= header.right) return UINT32_MAX;
        double right = left;
        for (uint32_t slot = 0; slot < visible; ++slot) {
            if (slot == frozen) right = scroll_left;
            const auto index = logical_column(slot);
            if (!columns[index].width) continue;
            right += columns[index].width * scale;
            if (resizing && std::abs(right-x) <= resize_margin) {
                *resizing = true;
                return index;
            }
            if (x < std::round(right)) return index;
        }
        return UINT32_MAX;
    }
    std::string sort_path;
    bool descending = false;
    int resizing_column = -1;
    double resize_origin = 0, resize_width = 0;
    int64_t sorted_revision = -1;
    std::vector<uint32_t> order;
    std::set<uint64_t> sorted_models;
};
// Persist just the resolved shared tracks and their exact input revisions.
// Members are identities only. Retired nodes are never dereferenced.
struct SharedGridSizes {
    struct Member {
        const ui_node* identity;
        uint64_t revision;
        bool collapsed;
        bool operator==(const Member&) const = default;
    };
    std::vector<Member> members;
    std::map<std::string,double> columns, rows;
};
struct ui_component;
namespace routed_events { struct Handlers; }
namespace adorners { struct Layer; struct Hits; }
namespace native_control { struct State; }
namespace culture { struct Profile; }
inline ui_node_kind implementation_kind(ui_node_kind kind)
{
    if (kind == UI_TREE_VIEW_ITEM) return UI_TREE_ITEM;
    if (kind == UI_COMBO_BOX_ITEM || kind == UI_LIST_VIEW_ITEM) return UI_LIST_ITEM;
    return kind;
}

struct ui_node {
    ui_node() = default;
    // Keep the small stack-node construction form used by render/layout tests
    // and embedders while the runtime also supports staged component nodes.
    ui_node(ui_app* owner_value, ui_node_kind kind_value) : owner(owner_value), kind(implementation_kind(kind_value)), equal_width(kind_value == UI_TAB_VIEW) { declared_item = kind_value; }
    ui_node(ui_node&&) noexcept = default;
    ui_node& operator=(ui_node&&) noexcept = default;
    ~ui_node();
    std::shared_ptr<ui_component> component;
    // Allocated on first extension access. Kept separate from a Fleck
    // component so an attached property never changes the node's identity.
    std::shared_ptr<ui_component> extended_properties;
    std::shared_ptr<struct EditableChoiceState> editable_choice;
    std::shared_ptr<struct DatePickerState> date_picker;
    const culture::Profile* culture_override = nullptr;
    std::shared_ptr<char> animation_lifetime;
    std::vector<animation::Track> storyboard;
    using StateTracks = std::map<std::string, std::vector<animation::Track>, std::less<>>;
    std::map<std::string, StateTracks, std::less<>> visual_groups;
    std::string_view common_input_state, check_state, focus_state, selection_state, validation_state;
    uint32_t first_realized = 0, realized_limit = 12;
    uint64_t selected_identity = 0, realized_source_id = 0;
    std::string selected_value_path;
    int64_t realized_items_revision = -1;
    // Resolve an object selection after ItemsSource, independent of attribute order.
    std::optional<uint64_t> pending_selection_model;
    bool selection_cleared = false;
    size_t item_count() const {
        if (items_source && table && !table->depth_path.empty() && !table->order.empty())
            return std::min(table->order.size(), items_source->collection->items.size());
        return items_source ? items_source->collection->items.size() : item_panel().children.size() - (tree_header ? 1 : 0); }
    bool is_selected_item() const {
        const auto* host = item_owner();
        if (!host || (host->table && host->table->cell_selection)) return false;
        if (collection_item_id && host->table && host->table->multiple)
            return host->table->selected_rows.contains(collection_item_id);
        if (collection_item_id) return host->selected_identity == collection_item_id;
        const auto& items = host->item_panel().children;
        return host->value < items.size() && items[host->value] == this;
    }
    struct ActivationHandler { ui_activation_handler callback = nullptr; void* context = nullptr; };
    std::array<ActivationHandler,3> activation_handlers{};
    std::shared_ptr<routed_events::Handlers> routed_handlers;
    struct InputHandlers {
        struct Key { ui_key_handler callback = nullptr; void* context = nullptr; };
        struct Focus { ui_focus_handler callback = nullptr; void* context = nullptr; };
        std::array<Key,3> keys{};
        std::array<std::array<Focus,3>,2> focus{};
    };
    std::unique_ptr<InputHandlers> input_handlers;
    std::map<std::pair<ui_pointer_action,ui_event_phase>,std::string> pointer_commands;
    std::string drag_text;
    bool allow_text_drop = false;
    uint32_t drop_kinds = 0;
    ui_drop_handler drop_handler = nullptr;
    void* drop_context = nullptr;
    uint32_t feedback_kinds = 0;
    ui_drag_feedback_handler drag_feedback = nullptr;
    void* feedback_context = nullptr;
    struct PointerHandler { ui_pointer_handler callback; void* context; };
    std::map<std::pair<ui_pointer_action,ui_event_phase>,PointerHandler> pointer_handlers;
    std::shared_ptr<ui_component> component_scope;
    std::string scope_path;
    std::string source_uri;
    ui_app* owner;
    std::shared_ptr<document::State> document;
    ui_node_kind kind;
    ui_node_kind declared_item = UI_STACK_PANEL;
    void set_kind(ui_node_kind type) {
        declared_item = type;
        kind = implementation_kind(type);
    }
    ui_node_kind public_kind() const {
        return declared_item >= UI_COMBO_BOX_ITEM ? declared_item : kind;
    }
    ui_node* parent = nullptr;
    bool attached_by_app = false; // Do not retire external children with a template.
    std::shared_ptr<ui_panel_callbacks> panel_callbacks;
    std::shared_ptr<ui_render_callback> render_callback;
    std::shared_ptr<adorners::Layer> adorners;
    std::shared_ptr<native_control::State> native_control;
    mutable ui_size panel_desired{};
    mutable std::vector<ui_layout_rect> panel_slots;
    ui_node* presented_button = nullptr;
    ui_node* items_presenter = nullptr;
    bool is_items_presenter = false;
    ui_node& item_panel() { return items_presenter ? *items_presenter : *this; }
    const ui_node& item_panel() const { return items_presenter ? *items_presenter : *this; }
    // A presenter is a visual parent. Selection and editing stay on its control.
    ui_node* item_owner() const { return parent && parent->is_items_presenter && content_owner ? content_owner : parent; }
    ui_node* content_owner = nullptr;
    ui_node* inheritance_parent() const { return content_owner ? content_owner : parent; }
    ui_node* anchor = nullptr;
    std::vector<ui_node*> children;
    ui_model* items_source = nullptr;
    std::shared_ptr<const fleck::Element> item_template;
    std::map<std::wstring,std::shared_ptr<const fleck::Element>> item_templates_by_label;
    std::map<std::string,std::shared_ptr<const fleck::Element>> implicit_templates;
    struct ResourceReference {
        ui_property property;
        ui_value_precedence layer;
        std::string key;
    };
    std::vector<ResourceReference> resource_references;
    bool applying_resource = false;
    struct TriggerSetter {
        unsigned order;
        std::map<ui_property, unsigned> conditions;
        struct DataCondition { std::string path, literal; bool matches = false; };
        std::vector<DataCondition> data;
        std::string resource_key;
        std::optional<BindingValue> resolved;
        ui_property property;
        BindingValue value;
    };
    std::vector<TriggerSetter> triggers;
    struct ContainerStyles {
        struct Style {
            std::string key;
            std::pair<std::string,std::string> control_template;
            std::map<ui_property,BindingValue> setters;
            std::vector<ResourceReference> references;
            std::vector<TriggerSetter> triggers;
        };
        std::string path;
        std::map<std::string,Style> cases;
        ui_item_container_style_selector selector = nullptr;
        void* context = nullptr;
    };
    std::unique_ptr<ContainerStyles> container_styles;
    struct ContentTemplateState {
        std::string path;
        uint64_t model_id = 0;
        std::shared_ptr<const fleck::Element> visual;
    };
    std::unique_ptr<ContentTemplateState> content_template;
    std::vector<std::string> selector_dependencies;
    bool selector_depends_on(std::string_view path) const {
        return selector_dependencies.empty() ||
            std::find(selector_dependencies.begin(), selector_dependencies.end(), path) != selector_dependencies.end();
    }
    std::string item_selector_path;
    ui_item_template_selector item_selector = nullptr;
    void* item_selector_context = nullptr;
    bool item_selector_dirty = false;
    struct SelectionTemplates {
        std::shared_ptr<const fleck::Element> fallback;
        std::map<std::wstring,std::shared_ptr<const fleck::Element>> cases;
        std::string path;
        ui_item_template_selector selector = nullptr;
        void* context = nullptr;
    };
    std::unique_ptr<SelectionTemplates> selection_templates;
    std::shared_ptr<const fleck::Element> realized_template, realized_selection;
    ui_node* selection_visual() const {
        return realized_selection && !children.empty() ? children.back() : nullptr;
    }
    using CellTemplates = std::vector<std::shared_ptr<const fleck::Element>>;
    std::unique_ptr<CellTemplates> realized_cells;
    std::map<std::string,std::vector<std::string>> binding_conversions;
    std::map<std::string,std::string> binding_priorities;
    std::optional<std::string> binding_group;
    std::shared_ptr<BindingGroupState> binding_group_state;
    bool sync_currency = false, applying_currency = false;
    std::shared_ptr<ElementPropertySource> element_property_source;
    std::string tree_children_path, tree_label_path;
    ui_node* tree_header = nullptr;
    ui_node* template_owner() {
        auto* node = this;
        while (node->kind == UI_TREE_ITEM && node->item_owner()) node = node->item_owner();
        return node;
    }
    std::unique_ptr<DataGridState> table;
    bool items_refresh_pending = false;
    bool accepts_return = false;
    bool read_only = false;
    uint32_t max_length = 0;
    std::unique_ptr<text_editing::History> text_history;
    std::wstring placeholder_text;
    bool is_clear_button_enabled = false;
    layout::Rect clear_button_hit{};
    bool clearing_text = false;
    uint64_t collection_item_id = 0;
    struct CellEdit {
        uint32_t column;
        std::shared_ptr<const fleck::Element> visual;
        ui_node* input = nullptr;
        std::vector<ui_node*> inputs{};
    };
    std::unique_ptr<CellEdit> cell_edit;
    enum class ItemState { Selected, MouseOver, Editing, Pressed, Expanded, Enabled, Focused, Checked, FocusWithin, HostProperty };
    struct ItemStateBinding {
        ui_property target;
        ItemState state;
        std::optional<bool> current;
        // Programmatic state expressions are local and detachable. Markup uses the template layer.
        uint64_t expression_id = 0;
        const char* path = nullptr;
    };
    std::unique_ptr<std::vector<ItemStateBinding>> item_states;
    bool grid_cell_editor = false;
    const PropertyBinding* grid_edit_binding() const {
        for (const auto& b : bindings)
            if (b.mode == UI_BIND_TWO_WAY && (b.property == UI_PROPERTY_TEXT ||
                b.property == UI_PROPERTY_VALUE || b.property == UI_PROPERTY_SELECTED_ITEM)) return &b;
        return nullptr;
    }
    ui_node* grid_row() const {
        for (auto* row = parent; row; row = row->parent) {
            if (row->kind == UI_DATA_GRID_ROW) return row;
            if (row->kind == UI_DATA_GRID) break;
        }
        return nullptr;
    }
    ui_node* editing_row() const {
        for (auto* row = parent; row; row = row->parent) {
            if (!row->cell_edit) continue;
            const auto& inputs = row->cell_edit->inputs;
            if (std::find(inputs.begin(), inputs.end(), this) != inputs.end()) return row;
        }
        return nullptr;
    }
    struct NumericState {
        ui_numeric_options options{};
        char fallback_separator = 0;
        ui_decimal committed{};
        bool present = false, dirty = false;
    };
    std::unique_ptr<NumericState> numeric;
    std::wstring text;
    std::string fleck_id, style_key;
    struct Resources {
        std::map<std::string,std::string> declarations;
        std::map<std::string,BindingValue> overrides;
    };
    std::unique_ptr<Resources> resources;
    ui_text_source* text_source = nullptr;
    std::map<std::string,ui_command*,std::less<>> command_bindings;
    std::map<std::string,std::string,std::less<>> command_paths;
    struct InputBinding { std::string command; bool local = false; };
    std::map<unsigned,InputBinding> input_bindings;
    std::string routed_command;
    bool local_routed_command = false;
    ui_command* command = nullptr;
    std::optional<BindingValue> command_parameter;
    bool command_enabled = true;
    bool allows(ui_command* candidate) const {
        return !candidate || (!candidate->run && (!candidate->query ||
            candidate->query(candidate->query_context, command_parameter ? &command_parameter->value : nullptr)));
    }
    ui_node* command_scope(const std::string& name);
    ui_result resolve_command(const std::string& name, ui_command*& target, ui_model*& model);
    void set_command_enabled(bool next);
    void refresh_command(ui_command* changed = nullptr);
    ui_command_mode command_mode = UI_COMMAND_DEFAULT;
    std::vector<PropertyBinding> bindings;
    std::vector<PropertyBinding> declared_bindings;
    // A local nullptr intentionally stops inheritance; absence restores the parent.
    ui_model* local_data_context = nullptr;
    bool has_local_data_context = false;
    bool data_context_edited = false;
    std::string binding_message;
    std::bitset<properties::count> local_properties;
    std::map<ui_property, properties::Slot> property_slots;
    bool applying_property = false;
    std::array<double,6> property_geometry{};
    std::string property_text; // UTF-8 storage for the generic borrowed-value API.
    bool enabled = true, applying_binding = false;
    double spacing = -1;
    double padding = 0;
    GalleryImage image;
    std::string image_source;
    std::string icon_name, accessible_name;
    std::wstring tool_tip;
    // Views refer only to canonical string literals in command_options.
    std::string_view appearance = "Default", overflow_mode = "Auto";
    bool equal_width = false;
    bool three_state = false;
    double minimum = 0, maximum = 100, small_change = 1;
    // The uint slot still represents indices, toggle states and integral
    // controls. Slider must retain the original double between input events.
    double slider_value = 0;
    double range_value() const { return kind == UI_SLIDER ? slider_value : value; }
    void set_range_value(double number) {
        if (kind == UI_SLIDER) slider_value = number;
        else value = static_cast<unsigned>(number);
    }
    double step_value(int steps) const {
        return std::clamp(range_value() + steps * small_change, minimum, maximum);
    }
    std::wstring accessible_label() const;
    std::array<std::uint32_t, UI_THEME_COLOR_COUNT> theme_overrides{};
    unsigned theme_override_mask = 0;
    unsigned value = 0;
    double fleck_value = 0;
    double height = -1; // Logical pixels; -1 retains automatic measurement.
    std::optional<ui_orientation> orientation;
    bool wrap_items = false;
    uint32_t items_columns = 1;
    bool wraps() const { return kind == UI_WRAP_PANEL || (wrap_items && !items_presenter); }
    bool horizontal_stack() const {
        return (kind == UI_STACK_PANEL && !vertical()) ||
               (kind == UI_ITEMS_CONTROL && !items_presenter && !wrap_items && orientation == UI_HORIZONTAL);
    }
    bool vertical() const { return orientation.value_or(kind==UI_STACK_PANEL ? UI_VERTICAL : UI_HORIZONTAL)==UI_VERTICAL; }
    double canvas_left = 0, canvas_top = 0;
    int32_t z_index = 0;
    VisualLayout layout;
    grid_layout::Settings grid;
    ui_corner_mode corner_mode = UI_CORNER_INHERIT, child_corner_mode = UI_CORNER_INHERIT;
    ui_corner_mode window_corner_mode = UI_CORNER_INHERIT;
    corners::Result painted_corners;
    BorderStyle border;
    std::array<std::shared_ptr<const drawing::Brush>,3> brushes;
    ui_effect_desc effect{};
    std::shared_ptr<const drawing::Geometry> geometry;
    double stroke_thickness=1;
    double overlay_opacity=1;
    ui_info_severity severity=UI_INFO_INFORMATION;
    drawing::LineCoordinates line_coordinates{};
    TextFormat font, resolved_font;
    std::vector<StyledRun> resolved_runs;
    mutable std::wstring inline_content;
    ui_visibility visibility = UI_VISIBLE;
    bool hit_test_visible = true;
    std::optional<ui_stretch> stretch;
    ui_matrix render_transform = affine::identity;
    ui_point transform_origin{};
    ui_matrix layout_transform = affine::identity;
    ui_matrix world_transform = affine::identity;
    layout::Rect local_hit{};
    double opacity = 1;
    bool is_focus_scope = false;
    uint64_t logical_focus_id = 0;
    ui_node* focus_scope() {
        for (auto* n = this; n; n = n->inheritance_parent())
            if (n->is_focus_scope) return n;
        return nullptr;
    }
    bool is_tab_stop = true;
    int tab_index = INT32_MAX;
    bool clip_to_bounds = true;
    std::vector<ui_node*> layout_children;
    LayoutCache layout_cache;
    std::unique_ptr<SharedGridSizes> shared_sizes;
    std::unique_ptr<TextPages> text_pages;
#ifdef _WIN32
    std::unique_ptr<EditorPages> editor_pages;
#endif
    unsigned weight = 1;
    ui_dock_edge dock = UI_DOCK_LEFT;
    ui_dock* workspace = nullptr;
    unsigned dock_window = 0;
    std::string dock_title;
    std::string dock_icon;
    unsigned dock_capabilities = UI_DOCK_DEFAULT_CAPABILITIES;
    double dock_min_width = 96, dock_min_height = 64;
    // Device-space layout distances remain fractional until painting/input boundaries.
    ui_scroll_policy horizontal_scroll = UI_SCROLL_DISABLED, vertical_scroll = UI_SCROLL_AUTO;
    unsigned scroll_dpi = 0;
    struct ScrollState {
        ui_scroll_metrics metrics{}, reported{};
        ui_scroll_changed_handler handler = nullptr;
        void* context = nullptr;
        uint32_t origin = 0;
        uint64_t source = 0, identity = 0;
        int64_t arranged_revision = -1;
        uint32_t column = UINT32_MAX;
        ui_reveal_mode mode = UI_REVEAL_ONLY;
        ui_reveal_status status = UI_REVEAL_NONE;
    };
    std::unique_ptr<ScrollState> scroll_state;
    ScrollState& scrolling() {
        if (!scroll_state) scroll_state = std::make_unique<ScrollState>();
        return *scroll_state;
    }
    uint32_t reveal_index = UINT32_MAX;
    double horizontal_offset = 0, horizontal_limit = 0;
    layout::Rect horizontal_bar{}, horizontal_thumb{}, viewport{};
    bool dragging_horizontal = false;
    double offset = 0;
    double scroll_limit = 0;
    layout::Rect scrollbar{};
    layout::Rect scrollbar_thumb{};
    bool dragging = false;
    bool expanded = false;
    // CommandBar keeps the original children in the logical tree. Only their
    // presentation moves between the strip and the overflow surface.
    bool in_overflow = false;
    bool overflow_hidden() const {
        return in_overflow && parent && parent->kind == UI_COMMAND_BAR && !parent->expanded;
    }
    const layout::Rect& input_bounds() const {
        return kind == UI_COMMAND_BAR ? viewport : visible;
    }
    std::wstring header;
    layout::Rect expander_header_hit{};
    ui_expand_direction expand_direction = UI_EXPAND_DOWN;
    bool tree_selected = false;
    bool select_all = false;
    bool text_selectable = false;
    std::size_t caret = 0;
    std::optional<std::size_t> selection_anchor;
    bool anchor_trailing = false;
    bool caret_trailing = false;
    std::optional<double> caret_column; // Preferred logical content X during vertical navigation.
    std::pair<size_t,size_t> selection(size_t length) const {
        if (select_all) return {0,length};
        const auto anchor=std::min(selection_anchor.value_or(caret),length);
        return std::minmax(anchor,std::min(caret,length));
    }
    std::pair<size_t,size_t> selection() const { return selection(text.size()); }
    std::wstring selected_text() const {
        const auto [first,last] = selection();
        return text.substr(first, last - first);
    }
    void clear_selection() { select_all=false; selection_anchor.reset(); caret_column.reset(); }
    void set_text_selection(size_t first, size_t last, bool backward = false) {
        caret = backward ? first : last;
        selection_anchor = backward ? last : first;
        anchor_trailing = backward;
        caret_trailing = !backward && caret != 0;
        select_all = first != last && first == 0 && last == text.size();
        caret_column.reset();
        pending_surrogate = 0;
    }
    std::vector<TextStop> text_stops;
    layout::Rect text_bounds{}; // Actual renderer text origin and wrapping width.
    HostedEditor hosted_editor;
    wchar_t pending_surrogate = 0;
    layout::Rect bounds{};
    layout::Rect visible{};
    ui_action_concurrency action_concurrency = UI_ACTION_SINGLE_FLIGHT;
    unsigned running_actions = 0;
    unsigned deferred_actions = 0;
    ui_node_action action = nullptr;
    void* context = nullptr;
    uint64_t debug_id = 0;
    std::shared_ptr<devtools::Source> source;
    devtools::Location location;
    ui_window* window_owner = nullptr;

    bool action_busy() const
    {
        return (command || action || !routed_command.empty()) && action_concurrency == UI_ACTION_SINGLE_FLIGHT &&
            (running_actions || deferred_actions);
    }

    bool is_visible() const {
        for (auto* n = this; n; n = n->parent) if (n->visibility != UI_VISIBLE || (n->parent && n->parent->kind == UI_EXPANDER && !n->parent->expanded)) return false;
        return true;
    }
    bool accepts_input() const {
        for (auto* n = this; n; n = n->parent) if (!n->enabled || !n->command_enabled || !n->hit_test_visible || n->visibility != UI_VISIBLE ||
            (n->parent && n->parent->kind == UI_EXPANDER && !n->parent->expanded)) return false;
        return true;
    }

    bool is_enabled() const
    {
        for (auto* node = this; node; node = node->parent) { if (!node->enabled || !node->command_enabled) { return false; } }
        return true;
    }

    const std::wstring& display_text() const
    {
        if (presented_button && children.empty()) return presented_button->display_text();
        if (inline_container(kind) && !children.empty()) {
            inline_content=text_source ? text_source->value : text;
            for (const auto* child:children) if (child->visibility!=UI_COLLAPSED) inline_content+=child->display_text();
            return inline_content;
        }
        return text_source ? text_source->value : text;
    }
};

struct UiOverlay {
    ui_node* owner;
    layout::Rect bounds;
};

void queue_items_refresh(ui_node& node);
const GalleryImage& resolved_image(const ui_node& node);
const GalleryImage& resolved_icon_image(const ui_node& node);
void prepare_grid_columns(ui_node& host, uint32_t frozen, uint32_t first, uint32_t count);
ui_result refresh_grid_bindings(ui_node& node, ui_model* model, std::string_view path = {}, const BindingValue* value = nullptr);
void notify_grid_change(ui_node& node, ui_grid_change change, uint32_t column = UINT32_MAX);
ui_result realize_list_range(ui_node& host, uint32_t first, uint32_t count);
bool panel_drawing(ui_app* app, bool active);
namespace drawing {
ui_result check_render_callback(ui_node* node, const ui_render_callback* callback);
ui_result render_node(const ui_node& node, const ui_render_callback& callback, layout::Rect clip, unsigned dpi,
                      std::vector<FillRectCommand>& commands);
}
bool is_container(ui_node_kind kind);
inline constexpr std::string_view expand_directions[] = {"Down", "Up", "Left", "Right"};
inline bool content_host(ui_node_kind kind) { return kind == UI_CONTENT_CONTROL || kind == UI_CONTENT_PRESENTER; }
inline bool tab_host(ui_node_kind kind) {
    return kind == UI_TAB_VIEW || kind == UI_NAVIGATION_VIEW;
}
inline bool bar_host(ui_node_kind kind) {
    return kind == UI_MENU_BAR || kind == UI_TOOL_BAR;
}
inline bool supports_item_selector(ui_node_kind kind)
{
    return kind == UI_LIST_VIEW || kind == UI_ITEMS_CONTROL || kind == UI_COMBO_BOX || kind == UI_TREE_VIEW ||
        tab_host(kind) || bar_host(kind);
}
inline bool supports_container_style(ui_node_kind kind) {
    return supports_item_selector(kind) || kind == UI_DATA_GRID;
}
inline bool is_list_item_or_row(ui_node_kind kind) {
    return kind == UI_LIST_ITEM || kind == UI_DATA_GRID_ROW;
}
inline ui_node_kind item_container_kind(ui_node_kind host) {
    if (host == UI_DATA_GRID) return UI_DATA_GRID_ROW;
    if (tab_host(host)) return UI_TAB_ITEM;
    if (bar_host(host)) return UI_CONTENT_PRESENTER;
    if (host == UI_TREE_VIEW || host == UI_TREE_ITEM || host == UI_TREE_VIEW_ITEM) return UI_TREE_VIEW_ITEM;
    if (host == UI_COMBO_BOX) return UI_COMBO_BOX_ITEM;
    return host == UI_ITEMS_CONTROL ? UI_TEXT_BLOCK : UI_LIST_VIEW_ITEM;
}
inline bool has_content(ui_node_kind kind) { return kind == UI_BUTTON || kind == UI_EXPANDER || content_host(kind); }
bool is_interactive(ui_node_kind kind);
bool is_editor(ui_node_kind kind);
bool is_popup(ui_node_kind kind);
bool is_selector(ui_node_kind kind);
// Internal measure pass in scaled layout pixels (logical pixels * DPI / 96), without
// arranging or painting. available_width is nonnegative or positive infinity.
double measure_tree_height(ui_node& root, double available_width, GalleryStyle style, ThemeShape shape, unsigned dpi);
void render_tree(ui_node& root, layout::Rect area, GalleryStyle style, ThemeShape shape, unsigned dpi,
                 const ui_node* focus, bool keyboard_focus, bool caret_visible,
                 const ui_node* hovered, const ui_node* pressed,
                 std::vector<FillRectCommand>& commands,
                 std::vector<ui_node*>& interactive, std::vector<ui_node*>& scrollable,
                 std::vector<UiOverlay>* overlays = nullptr);
void render_tree_with_pick_order(ui_node& root, layout::Rect area, GalleryStyle style, ThemeShape shape, unsigned dpi,
                 const ui_node* focus, bool keyboard_focus, bool caret_visible,
                 const ui_node* hovered, const ui_node* pressed,
                 std::vector<FillRectCommand>& commands,
                 std::vector<ui_node*>& interactive, std::vector<ui_node*>& scrollable,
                 std::vector<UiOverlay>* overlays, std::vector<ui_node*>* paint_order, drawing::CommandList* list=nullptr,
                 const std::function<void(ui_node&)>& prepare_dock_content = {}, adorners::Hits* adorner_hits = nullptr);
