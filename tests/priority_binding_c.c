#include <sunfleck/ui.h>
#include <stdio.h>
#include <string.h>

#define CHECK(expr) do { if (!(expr)) { fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #expr); return 1; } } while (0)

typedef struct sample {
    ui_model* model;
    const char* path;
    const char* text;
    int unavailable;
} sample;

static ui_result read_sample(void* context, ui_binding_value* value)
{
    const sample* field = (const sample*)context;
    if (field->unavailable) return UI_ERROR_INVALID_STATE;
    value->kind = UI_VALUE_STRING;
    value->string = field->text ? field->text : "";
    return ui_model_set_property_state(field->model, field->path, field->text ? 0 : UI_PROPERTY_STATE_NULL, 0);
}

static ui_result add_sample(sample* field)
{
    const ui_model_property prop = {sizeof(prop), 1, field->path, UI_VALUE_STRING, read_sample, NULL, field};
    return ui_model_add_property(field->model, &prop);
}

static int matches(ui_node* node, const char* text, const char* path)
{
    char buffer[128];
    uint32_t size = sizeof(buffer);
    ui_binding_state state = {0};
    return ui_node_get_text(node, buffer, &size) == UI_OK && strcmp(buffer, text) == 0 &&
        ui_node_binding_state(node, UI_PROPERTY_TEXT, &state) == UI_OK &&
        (path ? state.path && strcmp(path, state.path) == 0 : !state.path);
}

int main(void)
{
    ui_app* app = NULL;
    ui_model *model = NULL, *other = NULL;
    ui_node* label = NULL;
    const ui_app_options settings = {sizeof(settings), UI_API_VERSION, UI_SOFTWARE, UI_HEADLESS};
    CHECK(ui_app_create(&settings, &app) == UI_OK);
    CHECK(ui_model_create(app, &model) == UI_OK);
    CHECK(ui_model_create(app, &other) == UI_OK);
    CHECK(ui_node_create(app, UI_TEXT_BLOCK, &label) == UI_OK);
    sample first = {model, "First", "primary", 1};
    sample second = {model, "Second", "backup", 0};
    sample third = {other, "Second", "different source", 0};
    CHECK(add_sample(&first) == UI_OK && add_sample(&second) == UI_OK && add_sample(&third) == UI_OK);
    ui_binding_candidate candidates[2] = {0};
    candidates[0].path = "First";
    candidates[1].path = "Second";
    ui_binding_state state = {0};
    CHECK(ui_node_bind_model_options(label, other, UI_PROPERTY_TEXT, &candidates[1]) == UI_OK);
    CHECK(ui_node_binding_state(label, UI_PROPERTY_TEXT, &state) == UI_OK && state.model_id);
    const uint64_t other_id = state.model_id;
    ui_priority_binding_options options = {sizeof(options), 1, UI_PROPERTY_TEXT, 2, candidates, NULL, "offline", "empty", NULL};
    CHECK(ui_node_bind_priority_options(label, model, &options) == UI_OK);
    CHECK(matches(label, "backup", "Second"));
    first.unavailable = 0;
    CHECK(ui_model_notify_property_changed(model, "First") == UI_OK && matches(label, "primary", "First"));
    first.text = NULL;
    CHECK(ui_model_notify_property_changed(model, "First") == UI_OK && matches(label, "empty", "First"));
    first.unavailable = second.unavailable = 1;
    CHECK(ui_model_notify_property_changed(model, NULL) == UI_OK && matches(label, "offline", NULL));
    CHECK(ui_node_binding_state(label, UI_PROPERTY_TEXT, &state) == UI_OK && !state.model_id && state.id);
    candidates[1].source = other;
    CHECK(ui_node_bind_priority_options(label, model, &options) == UI_OK);
    CHECK(matches(label, "different source", "Second"));
    CHECK(ui_node_binding_state(label, UI_PROPERTY_TEXT, &state) == UI_OK && state.model_id == other_id);
    third.text = "refreshed";
    CHECK(ui_model_notify_property_changed(other, "Second") == UI_OK && matches(label, "refreshed", "Second"));
    options.count = 0;
    CHECK(ui_node_bind_priority_options(label, model, &options) == UI_ERROR_INVALID_ARGUMENT);
    options.count = 2;
    candidates[0].target_null_value = "invalid\035marker";
    CHECK(ui_node_bind_priority_options(label, model, &options) == UI_ERROR_INVALID_ARGUMENT);
    CHECK(matches(label, "refreshed", "Second"));
    CHECK(ui_model_destroy(other) == UI_OK);
    CHECK(matches(label, "offline", NULL));
    CHECK(ui_node_binding_state(label, UI_PROPERTY_TEXT, &state) == UI_OK && !state.model_id && state.id);
    first.unavailable = 0;
    candidates[0].target_null_value = "none";
    CHECK(ui_node_bind_model_options(label, model, UI_PROPERTY_TEXT, &candidates[0]) == UI_OK);
    CHECK(matches(label, "none", "First"));
    CHECK(ui_model_destroy(model) == UI_OK);
    ui_app_destroy(app);
    return 0;
}
