#include <sunfleck/ui.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define REQUIRE(test) do { if (!(test)) { fprintf(stderr, "Decimal C binding %d: %s\n", __LINE__, #test); exit(1); } } while (0)
#define OK(call) REQUIRE((call) == UI_OK)

static void edit(ui_app* app, ui_node* editor, const char* draft)
{
    const uint32_t n = (uint32_t)strlen(draft);
    ui_host_text_state state = {0};
    state.struct_size = sizeof(state);
    state.version = 1;
    OK(ui_node_focus(editor));
    OK(ui_app_poll(app, 0));
    OK(ui_host_text_read(app, &state));
    REQUIRE(state.active);
    OK(ui_host_text_update(app, state.session, state.revision, draft, n, n, n, 0));
    OK(ui_app_poll(app, 0));
}

static void expect_text(ui_node* node, const char* expected)
{
    char text[80];
    uint32_t n = sizeof(text);
    OK(ui_node_get_text(node, text, &n));
    REQUIRE(strcmp(text, expected) == 0);
}

static void expect_decimal(ui_decimal actual, const char* expected)
{
    ui_decimal other;
    int order = 1;
    OK(ui_decimal_parse(expected, &other));
    OK(ui_decimal_compare(&actual, &other, &order));
    REQUIRE(order == 0);
}

static int typed;
static ui_result validate(void* context, ui_node* root, ui_binding_group_phase phase, ui_model* source, const char* path)
{
    ui_binding_value value;
    (void)source;
    (void)path;
    if (phase == UI_GROUP_VALIDATING) {
        OK(ui_binding_group_get_value(root, (ui_model*)context, "First", &value));
        if (typed) {
            REQUIRE(value.kind == UI_VALUE_DECIMAL);
            expect_decimal(ui_value_as_decimal(value), "2.75");
        } else REQUIRE(value.kind == UI_VALUE_STRING && !strcmp(value.string, "2.75"));
        OK(ui_binding_group_get_value(root, (ui_model*)context, "Second", &value));
        REQUIRE(value.kind == UI_VALUE_MODEL && !value.model);
    }
    return UI_OK;
}

static void exercise(void)
{
    const char xml[] =
        "<Window xmlns='urn:sunfleck:v1' Width='480' Height='320'><StackPanel Id='form'>"
        "<StackPanel.BindingGroup><BindingGroup/></StackPanel.BindingGroup>"
        "<TextBox Id='first' Text='{Binding First}'/><TextBox Id='second' Text='{Binding Second}'/>"
        "<TextBlock Id='mirror' Text='{Binding First}'/></StackPanel></Window>";
    ui_app_options options = {sizeof(options), UI_API_VERSION, UI_SOFTWARE, UI_HEADLESS};
    ui_app* app = NULL;
    ui_model* model = NULL;
    ui_node *root = NULL, *a = NULL, *b = NULL, *mirror = NULL;
    ui_decimal first, second = {0};
    int present = 0;
    OK(ui_app_create(&options, &app));
    OK(ui_model_create(app, &model));
    OK(ui_decimal_parse("123456789012345678901234567890.125", &first));
    ui_result (*add)(ui_model*, const char*, ui_decimal*, int*) = typed ? ui_model_add_decimal_value : ui_model_add_decimal_property;
    OK(add(model, "First", &first, NULL));
    OK(add(model, "Second", &second, &present));
    REQUIRE(ui_model_add_decimal_property(model, "First", &first, NULL) == UI_ERROR_INVALID_ARGUMENT);
    REQUIRE(ui_model_add_decimal_property(model, "Third", NULL, NULL) == UI_ERROR_INVALID_ARGUMENT);
    REQUIRE(ui_model_set_decimal_separator(model, "First", ';') == UI_ERROR_INVALID_ARGUMENT);
    OK(ui_app_load_fleck_with_model(app, xml, sizeof(xml) - 1, model, NULL, NULL));
    OK(ui_app_find_fleck_node(app, "form", &root));
    OK(ui_app_find_fleck_node(app, "first", &a));
    OK(ui_app_find_fleck_node(app, "second", &b));
    OK(ui_app_find_fleck_node(app, "mirror", &mirror));
    OK(ui_app_open_window(app));
    OK(ui_host_resize(app, 480, 320, 96));
    OK(ui_host_focus(app, 1));
    OK(ui_app_poll(app, 0));
    expect_text(b, "");
    OK(ui_decimal_parse("1.25", &first));
    OK(ui_model_notify_property_changed(model, "First"));
    expect_text(a, "1.25");
    OK(ui_model_set_decimal_separator(model, "First", ','));
    expect_text(a, "1,25");
    expect_text(mirror, "1,25");

    OK(ui_binding_group_begin_edit(root));
    edit(app, a, "2,750");
    edit(app, b, "0");
    expect_decimal(first, "1.25");
    REQUIRE(!present);
    OK(ui_binding_group_update_sources(root, NULL, NULL));
    REQUIRE(present);
    expect_decimal(second, "0");
    expect_decimal(first, "2.75");
    expect_text(mirror, "2,75");
    edit(app, b, "");
    OK(ui_binding_group_commit_edit(root, validate, model));
    REQUIRE(!present);
    expect_text(b, "");

    OK(ui_binding_group_begin_edit(root));
    edit(app, a, "");
    REQUIRE(ui_binding_group_commit_edit(root, NULL, NULL) == UI_ERROR_INVALID_ARGUMENT);
    expect_text(a, "");
    expect_decimal(first, "2.75");
    edit(app, a, "1.25");
    REQUIRE(ui_binding_group_commit_edit(root, NULL, NULL) == UI_ERROR_INVALID_ARGUMENT);
    expect_text(a, "1.25");
    edit(app, a, "-1,25");
    edit(app, b, "0.12345678901234567890123456789012345");
    REQUIRE(ui_binding_group_commit_edit(root, NULL, NULL) == UI_ERROR_INVALID_ARGUMENT);
    REQUIRE(!present);
    expect_decimal(first, "2.75");
    expect_text(b, "0.12345678901234567890123456789012345");
    edit(app, b, "1234567890123456789012345678901234");
    OK(ui_binding_group_update_sources(root, NULL, NULL));
    REQUIRE(present);
    expect_decimal(first, "-1.25");
    expect_decimal(second, "1234567890123456789012345678901234");
    OK(ui_binding_group_cancel_edit(root));
    REQUIRE(!present);
    expect_text(a, "2,75");
    expect_text(b, "");
    OK(ui_model_destroy(model));
    ui_app_destroy(app);
}

int main(void)
{
    ui_binding_value value = {0};
    OK(ui_value_parse(UI_VALUE_DECIMAL, "1234567890123456789012345678901234", &value, NULL, 0));
    ui_binding_value copy = value;
    REQUIRE(copy.kind == UI_VALUE_DECIMAL && !copy.string && !copy.model);
    REQUIRE(ui_value_parse(UI_VALUE_DECIMAL, "1e-6177", &value, NULL, 0) == UI_ERROR_DECIMAL_UNDERFLOW);
    expect_decimal(ui_value_as_decimal(value), "1234567890123456789012345678901234");
    expect_decimal(ui_value_as_decimal(copy), "1234567890123456789012345678901234");
    for (typed = 0; typed < 2; ++typed) exercise();
    return 0;
}
