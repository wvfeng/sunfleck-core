#include <sunfleck/ui.h>
#include <sunfleck/elements.h>
#include <string.h>
#include "edit_text.h"

static int consume_tab(ui_node* sender, ui_node* source, ui_event_phase phase,
                       unsigned key, unsigned modifiers, uint32_t repeat, void* context)
{
    return sender == source && source == context && phase == UI_EVENT_DIRECT &&
        key == UI_KEY_TAB && !modifiers && !repeat;
}

static int gained(ui_node* sender, ui_node* source, ui_focus_action action,
                  ui_event_phase phase, ui_node* other, void* context)
{
    if (sender == source && action == UI_FOCUS_GAINED && phase == UI_EVENT_DIRECT && !other)
        ++*(unsigned*)context;
    return 0;
}

static ui_close_decision confirm(ui_window* window, ui_close_reason reason, uint64_t request, void* context)
{
    if (!window || reason != UI_CLOSE_PROGRAMMATIC) return UI_CLOSE_CANCEL;
    *(uint64_t*)context = request;
    return UI_CLOSE_DEFER;
}

static int input_and_close(const ui_app_options* options)
{
    ui_app* app = NULL;
    ui_node* field = NULL;
    ui_window* window = NULL;
    ui_text_selection selection = {0};
    uint64_t request = 0;
    uint32_t handled = 0, focused = 0;
    unsigned gains = 0;
    if (ui_app_create(options, &app) != UI_OK) return 0;
    const int ok = ui_app_get_current_window(app, &window) == UI_OK &&
        ui_node_create(app, UI_TEXT_BOX, &field) == UI_OK &&
        ui_node_set_text(field, "Draft") == UI_OK &&
        ui_node_set_key_handler(field, UI_EVENT_DIRECT, consume_tab, field) == UI_OK &&
        ui_node_set_focus_handler(field, UI_FOCUS_GAINED, UI_EVENT_DIRECT, gained, &gains) == UI_OK &&
        ui_app_set_root(app, field) == UI_OK && ui_app_open_window(app) == UI_OK &&
        ui_host_focus(app, 1) == UI_OK && ui_app_poll(app, 0) == UI_OK &&
        ui_node_focus(field) == UI_OK && gains == 1 &&
        ui_host_key_down(app, UI_KEY_TAB, 0, 0, &handled) == UI_OK && handled &&
        ui_node_set_text_selection(field, 1, 3, 1) == UI_OK &&
        ui_node_get_text_selection(field, &selection) == UI_OK && selection.backward &&
        ui_node_select_all(field) == UI_OK &&
        ui_window_set_closing_handler(window, confirm, &request) == UI_OK &&
        ui_window_request_close(window) == UI_OK && request &&
        ui_window_complete_close(window, request, UI_CLOSE_CANCEL) == UI_OK &&
        ui_node_has_focus(field, &focused) == UI_OK && focused &&
        ui_node_get_text_selection(field, &selection) == UI_OK && !selection.start && selection.end == 5;
    ui_app_destroy(app);
    return ok;
}

static ui_drop_effect accept_text(ui_node* target, ui_drag_action action, ui_drop_kind kind,
                                  int32_t x, int32_t y, uint32_t allowed, const ui_drop_data* data, void* context)
{
    if (!target || kind != UI_DROP_TEXT || !(allowed & UI_DROP_EFFECT_COPY) || x < 0 || y < 0)
        return UI_DROP_EFFECT_NONE;
    if (action == UI_DRAG_DROP && data && data->text && strcmp(data->text, "draft") == 0)
        ++*(unsigned*)context;
    return UI_DROP_EFFECT_COPY;
}

static int date_and_input(const ui_app_options* options)
{
    ui_app* app = NULL;
    ui_node *picker = NULL, *target = NULL;
    ui_date_picker_state state = {0};
    ui_drop_effect effect = UI_DROP_EFFECT_NONE;
    ui_drop_data text = {0};
    text.kind = UI_DROP_TEXT;
    text.text = "draft";
    unsigned deliveries = 0;
    int held = 0;
    if (ui_app_create(options, &app) != UI_OK) return 0;
    const int ok = ui_date_picker_create(app, NULL, &picker) == UI_OK &&
        ui_date_picker_edit(picker, "2000-02-29") == UI_OK &&
        ui_date_picker_finish(picker, 1) == UI_OK &&
        ui_date_picker_edit(picker, "2100-02-29") == UI_OK &&
        ui_date_picker_finish(picker, 1) == UI_ERROR_INVALID_ARGUMENT &&
        ui_date_picker_finish(picker, 0) == UI_OK &&
        ui_date_picker_get_state(picker, &state) == UI_OK && state.value.year == 2000 &&
        state.value.month == 2 && state.value.day == 29 && !state.invalid &&
        ui_node_create(app, UI_BUTTON, &target) == UI_OK &&
        ui_node_set_drag_feedback_handler(target, UI_DROP_TEXT, accept_text, &deliveries) == UI_OK &&
        ui_app_set_root(app, target) == UI_OK && ui_app_open_window(app) == UI_OK &&
        ui_host_focus(app, 1) == UI_OK && ui_app_poll(app, 0) == UI_OK &&
        ui_node_capture_pointer(target) == UI_OK &&
        ui_node_has_pointer_capture(target, &held) == UI_OK && held &&
        ui_node_release_pointer(target) == UI_OK &&
        ui_node_has_pointer_capture(target, &held) == UI_OK && !held &&
        ui_host_drag(app, UI_DRAG_ENTER, 40, 40, UI_DROP_TEXT, UI_DROP_EFFECT_COPY, NULL, &effect) == UI_OK &&
        effect == UI_DROP_EFFECT_COPY &&
        ui_host_drag(app, UI_DRAG_DROP, 40, 40, UI_DROP_TEXT, UI_DROP_EFFECT_COPY, &text, &effect) == UI_OK &&
        effect == UI_DROP_EFFECT_COPY && deliveries == 1;
    ui_app_destroy(app);
    return ok;
}

static int decimal_binding(ui_app* app)
{
    ui_model* model = NULL;
    ui_node* editor = NULL;
    ui_decimal number = {0};
    ui_binding_candidate binding = {0};
    binding.path = "Reading";
    binding.mode = UI_BIND_TWO_WAY;
    char text[UI_DECIMAL_TEXT_CAPACITY];
    if (ui_model_create(app, &model) != UI_OK) return 0;
    ui_binding_value value = {0};
    const int ok = ui_value_parse(UI_VALUE_DECIMAL, "123456789012345678901234567890.125", &value, NULL, 0) == UI_OK &&
        value.kind == UI_VALUE_DECIMAL && ui_decimal_parse("0.1", &number) == UI_OK &&
        ui_model_add_decimal_property(model, binding.path, &number, NULL) == UI_OK &&
        ui_node_create(app, UI_TEXT_BOX, &editor) == UI_OK &&
        ui_node_bind_model_options(editor, model, UI_PROPERTY_TEXT, &binding) == UI_OK &&
        edit_text(app, editor, "123456789012345678901234567890.125") &&
        ui_decimal_format(&number, text, sizeof(text), NULL) == UI_OK &&
        !strcmp(text, "123456789012345678901234567890.125") &&
        ui_value_as_decimal(value).high == number.high && ui_value_as_decimal(value).low == number.low &&
        ui_value_from_decimal(number).kind == UI_VALUE_DECIMAL;
    ui_model_destroy(model);
    return ok;
}

static ui_result read_key(void* context, ui_binding_value* value)
{
    value->kind = UI_VALUE_INT;
    value->integer = *(const int64_t*)context;
    return UI_OK;
}

static ui_result write_key(void* context, const ui_binding_value* value)
{
    if (value->kind != UI_VALUE_INT) return UI_ERROR_INVALID_ARGUMENT;
    *(int64_t*)context = value->integer;
    return UI_OK;
}

static ui_result selected_value(ui_app* app)
{
    int64_t ids[] = {14, 28}, chosen = 28;
    ui_model* rows = NULL;
    ui_model* page = NULL;
    ui_model* models[2] = {NULL, NULL};
    ui_node* combo = NULL;
    const char* labels[2] = {"same", "same"};
    const ui_model_property selection = {sizeof(selection), 1, "Chosen", UI_VALUE_INT, read_key, write_key, &chosen};
    ui_binding_candidate binding = {0};
    binding.path = "Chosen";
    binding.selected_value_path = "Id";
    binding.mode = UI_BIND_TWO_WAY;
    ui_result result = ui_model_create(app, &rows);
    if (result == UI_OK) result = ui_model_enable_text_collection(rows);
    if (result == UI_OK) result = ui_model_create(app, &page);
    if (result == UI_OK) result = ui_model_add_property(page, &selection);
    for (int i = 0; i < 2 && result == UI_OK; ++i) {
        const ui_model_property id = {sizeof(id), 1, "Id", UI_VALUE_INT, read_key, NULL, &ids[i]};
        result = ui_model_create(app, &models[i]);
        if (result == UI_OK) result = ui_model_add_property(models[i], &id);
    }
    if (result == UI_OK) result = ui_collection_splice_models(rows, 0, 0, labels, models, 2);
    if (result == UI_OK) result = ui_node_create(app, UI_COMBO_BOX, &combo);
    if (result == UI_OK) result = ui_node_set_items_source(combo, rows);
    if (result == UI_OK) result = ui_node_bind_model_options(combo, page, UI_PROPERTY_SELECTED_ITEM, &binding);
    uint32_t index = 0;
    if (result == UI_OK) result = ui_node_get_value(combo, &index);
    if (result == UI_OK && index != 1) result = UI_ERROR_INVALID_STATE;
    if (result == UI_OK) result = ui_node_set_value(combo, 0);
    if (result == UI_OK) result = ui_node_update_source(combo, UI_PROPERTY_SELECTED_ITEM);
    if (result == UI_OK && chosen != 14) result = UI_ERROR_INVALID_STATE;
    if (page) ui_model_destroy(page);
    if (rows) ui_model_destroy(rows);
    for (int i = 0; i < 2; ++i) if (models[i]) ui_model_destroy(models[i]);
    return result;
}

static int on_saved(ui_node* sender, const ui_routed_event_args* args, void* context)
{
    return sender != args->source && args->source == context && args->phase == UI_EVENT_BUBBLE;
}

static int dynamic_controls(ui_app* app)
{
    ui_node *panel = NULL, *button = NULL;
    ui_routed_subscription* subscription = NULL;
    ui_routed_event_id saved = 0;
    ui_property_id level = 0;
    ui_extended_property_metadata metadata = {0};
    metadata.struct_size = sizeof(metadata);
    metadata.version = 1;
    metadata.default_mode = UI_BIND_ONE_WAY;
    metadata.default_value.kind = UI_VALUE_INT;
    metadata.flags = UI_PROPERTY_INHERITS | UI_PROPERTY_BINDABLE;
    ui_binding_value value = metadata.default_value;
    value.integer = 3;
    uint32_t handled = 0;
    int result = ui_node_create(app, UI_PANEL, &panel) == UI_OK &&
        ui_node_create(app, UI_BUTTON, &button) == UI_OK &&
        ui_app_register_attached_property(app, "urn:example", "Section", "Level", &metadata, &level) == UI_OK &&
        ui_node_set_registered_property(panel, level, UI_PRECEDENCE_LOCAL, &value) == UI_OK &&
        ui_app_register_routed_event(app, "Order.Saved", &saved) == UI_OK &&
        ui_node_add_handler(panel, saved, UI_EVENT_BUBBLE, 0, on_saved, button, &subscription) == UI_OK &&
        ui_node_insert(panel, 0, button) == UI_OK &&
        ui_node_get_registered_property(button, level, &value) == UI_OK && value.integer == 3 &&
        ui_node_raise_event(button, saved, NULL, &handled) == UI_OK && handled &&
        ui_node_detach(button) == UI_OK &&
        ui_node_get_registered_property(button, level, &value) == UI_OK && value.integer == 0 &&
        ui_node_raise_event(button, saved, NULL, &handled) == UI_OK && !handled;
    return ui_routed_subscription_destroy(subscription) == UI_OK && result;
}

int main(void)
{
    const ui_app_options options = {sizeof(options), UI_API_VERSION, UI_SOFTWARE, UI_HEADLESS};
    if (!input_and_close(&options)) return 22;
    if (!date_and_input(&options)) return 23;
    ui_app* app = NULL;
    if (ui_app_create(&options, &app) != UI_OK) return 1;
    const int decimal_ok = decimal_binding(app);
    const int controls_ok = dynamic_controls(app);
    ui_app_destroy(app);
    if (!decimal_ok) return 21;
    if (!controls_ok) return 24;
    if (ui_app_create(&options, &app) != UI_OK) return 1;
    ui_TabView tabs;
    ui_binding_value mode = {0};
    mode.kind = UI_VALUE_BOOL;
    if (ui_TabView_create(app, &tabs) != UI_OK ||
        ui_node_set_property(ui_TabView_node(&tabs), ui_TabView_IsEqualWidthProperty.target, &mode) != UI_OK) return 3;
    ui_CheckBox choice;
    mode.integer = 1;
    uint32_t checked = 0;
    if (ui_CheckBox_create(app, &choice) != UI_OK ||
        ui_node_set_property(ui_CheckBox_node(&choice), ui_CheckBox_IsCheckedProperty.target, &mode) != UI_OK ||
        ui_node_get_value(ui_CheckBox_node(&choice), &checked) != UI_OK || checked != 1) return 4;
    ui_Icon icon;
    ui_Button button;
    ui_CommandBar bar;
    ui_binding_value glyph = {0};
    glyph.kind = UI_VALUE_STRING;
    glyph.string = "Save";
    if (ui_Icon_create(app, &icon) != UI_OK || ui_Button_create(app, &button) != UI_OK ||
        ui_CommandBar_create(app, &bar) != UI_OK ||
        ui_node_set_property(ui_Icon_node(&icon), ui_Icon_SourceProperty.target, &glyph) != UI_OK ||
        ui_node_set_property(ui_Button_node(&button), ui_Button_IconProperty.target, &glyph) != UI_OK ||
        ui_node_append(ui_CommandBar_node(&bar), ui_Button_node(&button)) != UI_OK) return 2;
    const char* xml = "<Window xmlns='urn:sunfleck:v1'><TextBlock Id='hello' TabIndex='7' Text='Installed C SDK'/></Window>";
    ui_result result = ui_app_load_fleck(app, xml, strlen(xml), NULL);
    ui_model* rows = NULL;
    const char* labels[] = {"first", "second"};
    const char* label = NULL;
    uint64_t item_id = 0;
    if (result == UI_OK) result = ui_model_create(app, &rows);
    if (result == UI_OK) result = ui_model_enable_text_collection(rows);
    if (result == UI_OK) result = ui_collection_splice(rows, 0, 0, labels, 2);
    if (result == UI_OK) result = ui_collection_move(rows, 1, 1, 0);
    if (result == UI_OK) result = ui_collection_item(rows, 0, &item_id, &label);
    if (result == UI_OK && (!item_id || strcmp(label, "second"))) result = UI_ERROR_INVALID_STATE;
    ui_model* grouped = NULL;
    uint32_t group_count = 0;
    if (result == UI_OK) result = ui_model_create(app, &grouped);
    if (result == UI_OK) result = ui_collection_set_view(grouped, rows, UI_COLLECTION_SOURCE_ORDER, "");
    if (result == UI_OK) result = ui_collection_set_group_by_label(grouped, 1);
    if (result == UI_OK) result = ui_collection_group_count(grouped, &group_count);
    if (result == UI_OK && group_count != 2) result = UI_ERROR_INVALID_STATE;
    ui_collection_current current = {0};
    int on_item = 0;
    if (result == UI_OK) result = ui_collection_get_current(rows, &current);
    if (result == UI_OK && (current.position != 1 || strcmp(current.label, "first"))) result = UI_ERROR_INVALID_STATE;
    if (result == UI_OK) result = ui_collection_move_current_to_last(grouped, &on_item);
    if (result == UI_OK && !on_item) result = UI_ERROR_INVALID_STATE;
    if (result == UI_OK) result = ui_collection_move_current_to_next(grouped, &on_item);
    if (result == UI_OK) result = ui_collection_get_current(grouped, &current);
    if (result == UI_OK && (on_item || !current.after_last || current.before_first || current.position != 2 ||
                            current.identity || current.row || current.label)) result = UI_ERROR_INVALID_STATE;
    if (result == UI_OK) result = ui_collection_move_current_to_identity(rows, item_id, &on_item);
    if (result == UI_OK) result = ui_collection_get_current(rows, &current);
    if (result == UI_OK && (!on_item || current.identity != item_id || current.position != 0)) result = UI_ERROR_INVALID_STATE;
    if (result == UI_OK) result = ui_collection_get_current(grouped, &current);
    if (result == UI_OK && !current.after_last) result = UI_ERROR_INVALID_STATE;
    if (grouped) ui_model_destroy(grouped);
    if (rows) ui_model_destroy(rows);
    if (result == UI_OK) result = selected_value(app);
    ui_node* node = NULL;
    if (result == UI_OK) result = ui_app_find_fleck_node(app, "hello", &node);
    if (result == UI_OK) result = ui_node_set_key_binding(node, UI_KEY_F8, 0, UI_EVENT_PREVIEW, "IncrementCount");
    if (result == UI_OK) result = ui_node_set_key_binding(node, UI_KEY_F8, 0, UI_EVENT_PREVIEW, NULL);
    ui_binding_value tab = {0};
    if (result == UI_OK) result = ui_node_get_property(node, UI_PROPERTY_TAB_INDEX, &tab);
    if (result == UI_OK && (tab.kind != UI_VALUE_INT || tab.integer != 7)) result = UI_ERROR_INVALID_STATE;
    ui_binding_value resource_opacity = {0}; resource_opacity.kind = UI_VALUE_DOUBLE; resource_opacity.number = .75;
    if (result == UI_OK) result = ui_app_set_theme_resource(app, "Fade", &resource_opacity);
    if (result == UI_OK) result = ui_node_set_resource_reference(node, UI_PROPERTY_OPACITY, UI_PRECEDENCE_STYLE, "Fade");
    if (result == UI_OK) result = ui_node_get_property(node, UI_PROPERTY_OPACITY, &resource_opacity);
    if (result == UI_OK && resource_opacity.number != .75) result = UI_ERROR_INVALID_STATE;
    if (result == UI_OK) result = ui_app_set_theme_resource(app, "Fade", NULL);
    ui_binding_value font_size = {0}; font_size.kind = UI_VALUE_DOUBLE; font_size.number = 23.5;
    if (result == UI_OK) result = ui_node_set_property(node, UI_PROPERTY_FONT_SIZE, &font_size);
    if (result == UI_OK) result = ui_node_get_property(node, UI_PROPERTY_FONT_SIZE, &font_size);
    if (result == UI_OK && font_size.number != 23.5) result = UI_ERROR_INVALID_STATE;
    ui_binding_value flow = {0}; flow.kind = UI_VALUE_ENUM; flow.integer = UI_FLOW_RIGHT_TO_LEFT;
    if (result == UI_OK) result = ui_node_set_property(node, UI_PROPERTY_FLOW_DIRECTION, &flow);
    if (result == UI_OK) result = ui_node_get_property(node, UI_PROPERTY_FLOW_DIRECTION, &flow);
    if (result == UI_OK && flow.integer != UI_FLOW_RIGHT_TO_LEFT) result = UI_ERROR_INVALID_STATE;
    ui_binding_value ink = {0}; ink.kind = UI_VALUE_COLOR; ink.integer = 0x80224466;
    if (result == UI_OK) result = ui_node_set_property(node, UI_PROPERTY_FOREGROUND, &ink);
    if (result == UI_OK) result = ui_node_get_property(node, UI_PROPERTY_FOREGROUND, &ink);
    if (result == UI_OK && ink.integer != 0x80224466) result = UI_ERROR_INVALID_STATE;
    ui_binding_value width = {0}; width.kind = UI_VALUE_INT; width.integer = 120;
    if (result == UI_OK) result = ui_node_set_property(node, UI_PROPERTY_WIDTH, &width);
    ui_property_id registered_width = 0;
    if (result == UI_OK) result = ui_node_resolve_property(node, "Width", &registered_width);
    ui_registered_property_descriptor registered = {0}; registered.struct_size = sizeof(registered); registered.version = 1;
    if (result == UI_OK) result = ui_node_describe_registered_property(node, registered_width, &registered);
    if (result == UI_OK && (registered.kind != UI_VALUE_LENGTH || registered.id != registered_width)) result = UI_ERROR_INVALID_STATE;
    ui_binding_value registered_value = {0};
    if (result == UI_OK) result = ui_node_get_registered_property(node, registered_width, &registered_value);
    if (result == UI_OK && (registered_value.kind != UI_VALUE_LENGTH || registered_value.integer != UI_LENGTH_PIXELS || registered_value.number != 120)) result = UI_ERROR_INVALID_STATE;
    ui_property_source source = UI_PROPERTY_SOURCE_DEFAULT;
    if (result == UI_OK) result = ui_node_get_property_source(node, UI_PROPERTY_WIDTH, &source);
    if (result == UI_OK && source != UI_PROPERTY_SOURCE_LOCAL) result = UI_ERROR_INVALID_STATE;
    if (result == UI_OK) result = ui_node_clear_property(node, UI_PROPERTY_WIDTH);
    if (result == UI_OK) result = ui_node_set_property_layer(node, UI_PROPERTY_WIDTH, UI_PRECEDENCE_STYLE, &width);
    ui_binding_value parsed = {0}; double geometry[2] = {0};
    if (result == UI_OK) result = ui_value_parse(UI_VALUE_POINT, "1.25,2.5", &parsed, geometry, 2);
    if (result == UI_OK && (geometry[0] != 1.25 || geometry[1] != 2.5)) result = UI_ERROR_INVALID_STATE;
    ui_model* context = NULL;
    if (result == UI_OK) result = ui_model_create(app, &context);
    if (result == UI_OK) result = ui_node_set_data_context(node, context);
    ui_model* effective = NULL;
    if (result == UI_OK) result = ui_node_get_data_context(node, &effective);
    if (result == UI_OK && effective != context) result = UI_ERROR_INVALID_STATE;
    ui_binding_value context_value = {0};
    if (result == UI_OK) result = ui_node_get_property(node, UI_PROPERTY_DATA_CONTEXT, &context_value);
    if (result == UI_OK && (context_value.kind != UI_VALUE_MODEL || context_value.model != context)) result = UI_ERROR_INVALID_STATE;
    ui_property_descriptor context_descriptor = {0}; context_descriptor.struct_size = sizeof(context_descriptor); context_descriptor.version = 1;
    if (result == UI_OK) result = ui_property_describe(UI_TEXT_BLOCK, UI_PROPERTY_DATA_CONTEXT, &context_descriptor);
    if (result == UI_OK && !(context_descriptor.flags & UI_PROPERTY_INHERITS)) result = UI_ERROR_INVALID_STATE;
    if (result == UI_OK) result = ui_node_clear_data_context(node);
    if (result == UI_OK) result = ui_model_destroy(context);
    width.integer = 2;
    if (result == UI_OK) result = ui_node_set_property(node, UI_PROPERTY_WEIGHT, &width);
    if (result == UI_OK) result = ui_node_get_property(node, UI_PROPERTY_WEIGHT, &width);
    if (result == UI_OK && width.integer != 2) result = UI_ERROR_INVALID_STATE;
    ui_node* metrics = NULL;
    if (result == UI_OK) result = ui_node_create(app, UI_STACK_PANEL, &metrics);
    if (result == UI_OK) result = ui_node_set_layout(metrics, 1.25, 2.75);
    ui_binding_value metric = {0};
    if (result == UI_OK) result = ui_node_get_property(metrics, UI_PROPERTY_PADDING, &metric);
    if (result == UI_OK && (metric.kind != UI_VALUE_DOUBLE || metric.number != 2.75)) result = UI_ERROR_INVALID_STATE;
    ui_node* path = NULL;
    ui_brush_desc fill = {0};
    fill.kind = UI_BRUSH_SOLID;
    fill.color.argb = 0xff12ab34;
    if (result == UI_OK) result = ui_node_create(app, UI_PATH, &path);
    if (result == UI_OK) result = ui_path_set_data(path, "M0,0 L10,0 L0,10 Z");
    if (result == UI_OK) result = ui_node_set_brush(path, UI_BRUSH_BACKGROUND, &fill);
    if (result == UI_OK) result = ui_app_open_window(app);
    if (result == UI_OK) result = ui_node_register_visual_state(node,"Input","Normal",NULL);
    if (result == UI_OK) result = ui_node_go_to_visual_state(node,"Input","Normal");
    ui_key_frame frames[2] = {0};
    frames[0].value.kind = frames[1].value.kind = UI_VALUE_DOUBLE;
    frames[1].position = frames[1].value.number = 1;
    const ui_timeline fade = {frames,2,200,0,1,0,0};
    if (result == UI_OK) result = ui_app_advance_animation_clock(app,0);
    if (result == UI_OK) result = ui_node_start_animation(node,UI_PROPERTY_OPACITY,&fade);
    if (result == UI_OK) result = ui_app_advance_animation_clock(app,100);
    if (result == UI_OK) result = ui_app_poll(app, 0);
    ui_binding_value opacity = {0};
    if (result == UI_OK) result = ui_node_get_property(node,UI_PROPERTY_OPACITY,&opacity);
    if (result == UI_OK && opacity.number != .5) result = UI_ERROR_INVALID_STATE;
    ui_app_destroy(app);
    return result == UI_OK ? 0 : 2;
}
