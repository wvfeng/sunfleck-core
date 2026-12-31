#include <sunfleck/ui.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int reject(ui_app* app, const char* input, ui_fleck_error expected, unsigned line)
{
    ui_fleck_diagnostic diagnostic;
    const ui_result status = ui_app_load_fleck(app, input, strlen(input), &diagnostic);
    const int rejected = status == UI_ERROR_INVALID_ARGUMENT &&
        diagnostic.code == expected && diagnostic.line == line && diagnostic.column > 0 &&
        diagnostic.message[0] != 0;
    if (!rejected) fprintf(stderr, "Reject failed: result=%d diagnostic=%d at %u:%u expected=%d at %u: %s\nInput: %s\n",
        status, diagnostic.code, diagnostic.line, diagnostic.column, expected, line, diagnostic.message, input);
    return rejected;
}

static ui_result reject_kind_write(void* context, const ui_binding_value* value)
{
    (void)context;
    (void)value;
    return UI_ERROR_INVALID_ARGUMENT;
}

static ui_result read_kind(void* context, ui_binding_value* value)
{
    value->kind = UI_VALUE_STRING;
    value->string = *(const char**)context;
    return UI_OK;
}

static ui_node* template_content(ui_node* host, unsigned index, const char* expected)
{
    ui_node *row = NULL, *content = NULL;
    char text[64];
    uint32_t size = sizeof(text);
    if (ui_node_get_child(host, UI_VISUAL_TREE, index, &row) != UI_OK ||
        ui_node_get_child(row, UI_VISUAL_TREE, 0, &content) != UI_OK ||
        ui_node_get_text(content, text, &size) != UI_OK || strcmp(text, expected) != 0) {
        return NULL;
    }
    return content;
}

static ui_result select_folder(void* context, uint64_t identity, const char* label,
                               const ui_model* item, const char** key)
{
    const ui_template_selector_context* info = ui_current_template_selector_context();
    if (!info || !info->host || info->column != UINT32_MAX) return UI_ERROR_INVALID_STATE;
    if (!identity || strcmp(label, "same") || !item) return UI_ERROR_INVALID_ARGUMENT;
    *key = item == context ? "Folder" : NULL;
    return context ? UI_OK : UI_ERROR_INVALID_STATE;
}

static int content_repaints(ui_app* app, ui_node* content)
{
    uint32_t w, h, next_w, next_h;
    if (!content || ui_app_poll(app, 0) != UI_OK) return 0;
    const uint8_t* frame = ui_app_pixels(app, &w, &h);
    if (!frame || !w || !h) return 0;
    const size_t bytes = (size_t)w * h * 4;
    uint8_t* previous = malloc(bytes);
    if (!previous) return 0;
    memcpy(previous, frame, bytes);
    const int changed = ui_node_set_text(content, "new template content") == UI_OK &&
        ui_app_poll(app, 0) == UI_OK && (frame = ui_app_pixels(app, &next_w, &next_h)) != NULL &&
        w == next_w && h == next_h && memcmp(frame, previous, bytes) != 0;
    free(previous);
    return changed;
}

static int verify_selector(ui_app* app, const char* resource)
{
    const char xml[] = "<Window xmlns='urn:sunfleck:v1'>"
        "<Window.Resources><DataTemplate DataType='Entry'><TextBlock Text='typed'/></DataTemplate></Window.Resources>"
        "<ItemsControl Id='files'>"
        "<ItemsControl.ItemTemplateSelector Path='Kind'>"
        "<DataTemplate Key='Folder'><TextBlock Text='directory'/></DataTemplate>"
        "</ItemsControl.ItemTemplateSelector>"
        "<ItemsControl.ItemTemplate><DataTemplate><TextBlock Text='file'/></DataTemplate>"
        "</ItemsControl.ItemTemplate></ItemsControl></Window>";
    ui_fleck_diagnostic diagnostic = {0};
    ui_node* host = NULL;
    ui_model *items = NULL, *rows[2] = {NULL, NULL};
    const char* labels[] = {"same", "same"};
    const char* kinds[] = {"Folder", "File"};
    if (!reject(app, "<Window xmlns='urn:sunfleck:v1'><ItemsControl>"
        "<ItemsControl.ItemTemplateSelector Path='Bad..Path'></ItemsControl.ItemTemplateSelector>"
        "</ItemsControl></Window>", UI_FLECK_ATTRIBUTE, 1)) return 70;
    if (!reject(app, "<Window xmlns='urn:sunfleck:v1'><ListView><ListView.ItemsPanel><UniformGrid Columns='0'/></ListView.ItemsPanel></ListView></Window>", UI_FLECK_VALUE, 1) ||
        !reject(app, "<Window xmlns='urn:sunfleck:v1'><ListView><ListView.ItemsPanel><WrapPanel/></ListView.ItemsPanel></ListView></Window>", UI_FLECK_ELEMENT, 1) ||
        !reject(app, "<Window xmlns='urn:sunfleck:v1'><ItemsControl><ItemsControl.ItemsPanel><StackPanel/></ItemsControl.ItemsPanel><ItemsControl.ItemsPanel><WrapPanel/></ItemsControl.ItemsPanel></ItemsControl></Window>", UI_FLECK_ATTRIBUTE, 1)) return 705;
    if (!reject(app, "<Window xmlns='urn:sunfleck:v1'><ListView ItemContainerStyle='Missing'/></Window>", UI_FLECK_VALUE, 1) ||
        !reject(app, "<Window xmlns='urn:sunfleck:v1'><StackPanel><StackPanel.Resources><Style Key='Wrong' TargetType='TextBlock'/></StackPanel.Resources>"
            "<ListView ItemContainerStyle='Wrong'/></StackPanel></Window>", UI_FLECK_VALUE, 1) ||
        !reject(app, "<Window xmlns='urn:sunfleck:v1'><StackPanel><StackPanel.Resources><Style Key='Row' TargetType='ListItem'/></StackPanel.Resources>"
            "<ListView><ListView.ItemContainerStyleSelector Path='Kind'><StyleCase Value='X' Style='Row'/><StyleCase Value='X' Style='Row'/>"
            "</ListView.ItemContainerStyleSelector></ListView></StackPanel></Window>", UI_FLECK_ATTRIBUTE, 1)) return 706;
    if (!reject(app, "<Window xmlns='urn:sunfleck:v1'><ContentControl><ContentControl.ContentTemplate><DataTemplate><TextBlock/></DataTemplate>"
            "</ContentControl.ContentTemplate><TextBlock/></ContentControl></Window>", UI_FLECK_ELEMENT, 1) ||
        !reject(app, "<Window xmlns='urn:sunfleck:v1'><ListView><ListView.ContentTemplate><DataTemplate><TextBlock/></DataTemplate>"
            "</ListView.ContentTemplate></ListView></Window>", UI_FLECK_ATTRIBUTE, 1)) return 707;
    if (!reject(app, "<Window xmlns='urn:sunfleck:v1'><DataGrid SelectionMode='Many'/></Window>", UI_FLECK_VALUE, 1) ||
        !reject(app, "<Window xmlns='urn:sunfleck:v1'><ListView SelectionMode='Multiple'/></Window>", UI_FLECK_ATTRIBUTE, 1)) return 704;
    if (!reject(app, "<Window xmlns='urn:sunfleck:v1'><DataGrid><DataGrid.RowTemplate>"
        "<Grid><Border/></Grid></DataGrid.RowTemplate></DataGrid></Window>", UI_FLECK_ELEMENT, 1) ||
        !reject(app, "<Window xmlns='urn:sunfleck:v1'><DataGrid><DataGrid.RowTemplate>"
        "<Grid><DataGridCellsPresenter/><DataGridCellsPresenter/></Grid>"
        "</DataGrid.RowTemplate></DataGrid></Window>", UI_FLECK_ELEMENT, 1)) return 701;
    if (!reject(app, "<Window xmlns='urn:sunfleck:v1'><DataGrid><DataGrid.Columns>"
        "<DataGridTemplateColumn><DataGridTemplateColumn.CellTemplateSelector Path='Kind'>"
        "<DataTemplate Key='A'><TextBlock/></DataTemplate><DataTemplate Key='A'><TextBlock/></DataTemplate>"
        "</DataGridTemplateColumn.CellTemplateSelector></DataGridTemplateColumn></DataGrid.Columns></DataGrid></Window>",
        UI_FLECK_ATTRIBUTE, 1)) return 702;
    if (!reject(app, "<Window xmlns='urn:sunfleck:v1'><DataGrid><DataGrid.Columns><DataGridTemplateColumn>"
        "<DataGridTemplateColumn.CellTemplate><DataTemplate><TextBlock/></DataTemplate></DataGridTemplateColumn.CellTemplate>"
        "<DataGridTemplateColumn.CellEditingTemplate><DataTemplate><TextBox/></DataTemplate>"
        "</DataGridTemplateColumn.CellEditingTemplate></DataGridTemplateColumn></DataGrid.Columns></DataGrid></Window>",
        UI_FLECK_ELEMENT, 1)) return 703;
    const char multi_input[] = "<Window xmlns='urn:sunfleck:v1'><DataGrid><DataGrid.Columns><DataGridTemplateColumn>"
        "<DataGridTemplateColumn.CellTemplate><DataTemplate><TextBlock/></DataTemplate></DataGridTemplateColumn.CellTemplate>"
        "<DataGridTemplateColumn.CellEditingTemplate><DataTemplate><StackPanel>"
        "<CheckBox Value='{Binding Active, Mode=TwoWay}'/><SpinBox Value='{Binding Count, Mode=TwoWay}'/>"
        "</StackPanel></DataTemplate></DataGridTemplateColumn.CellEditingTemplate>"
        "</DataGridTemplateColumn></DataGrid.Columns></DataGrid></Window>";
    const ui_app_options options = {sizeof(options), UI_API_VERSION, UI_SOFTWARE, UI_HEADLESS};
    ui_app* editor = NULL;
    if (ui_app_create(&options, &editor) != UI_OK) return 704;
    const ui_result accepted = ui_app_load_fleck(editor, multi_input, sizeof(multi_input)-1, &diagnostic);
    ui_app_destroy(editor);
    if (accepted != UI_OK) return 704;
    ui_result status;
    if (resource) {
        unsigned char bytes[16384];
        FILE* file = fopen(resource, "rb");
        if (!file) return 78;
        const size_t size = fread(bytes, 1, sizeof(bytes), file);
        const int failed = ferror(file);
        fclose(file);
        if (failed || size == sizeof(bytes)) return 79;
        status = ui_app_load_fleck_resource(app, bytes, size, &diagnostic);
    } else {
        status = ui_app_load_fleck(app, xml, sizeof(xml)-1, &diagnostic);
    }
    if (status != UI_OK) {
        fprintf(stderr, "Selector: %s at %u\n", diagnostic.message, diagnostic.column);
        return 71;
    }
    if (ui_app_find_fleck_node(app, "files", &host) != UI_OK ||
        ui_model_create(app, &items) != UI_OK || ui_model_enable_text_collection(items) != UI_OK) return 72;
    for (unsigned i = 0; i < 2; ++i) {
        ui_model_property field = {sizeof(field), 1, "Kind", UI_VALUE_STRING, read_kind, reject_kind_write, &kinds[i]};
        if (ui_model_create(app, &rows[i]) != UI_OK || ui_model_add_property(rows[i], &field) != UI_OK) return 73;
    }
    if (ui_model_set_data_type(rows[0], "Entry") != UI_OK ||
        ui_model_set_data_type(rows[0], "Other") != UI_ERROR_INVALID_STATE) return 740;
    if (ui_collection_splice_models(items, 0, 0, labels, rows, 2) != UI_OK) return 741;
    if (ui_node_set_items_source(host, items) != UI_OK) return 742;
    ui_node* table = NULL;
    if (resource && (ui_app_find_fleck_node(app, "table", &table) != UI_OK ||
        ui_node_set_items_source(table, items) != UI_OK)) return 744;
    if (ui_app_open_window(app) != UI_OK || ui_app_poll(app, 0) != UI_OK) return 743;
    if (table) {
        ui_node *row = NULL, *layers = NULL, *cells = NULL, *cell = NULL;
        char label[32];
        uint32_t length = sizeof(label);
        if (ui_node_get_child(table, UI_VISUAL_TREE, 0, &row) != UI_OK ||
            ui_node_get_child(row, UI_VISUAL_TREE, 0, &layers) != UI_OK ||
            ui_node_get_child(layers, UI_VISUAL_TREE, 1, &cells) != UI_OK ||
            ui_node_get_child(cells, UI_VISUAL_TREE, 0, &cell) != UI_OK ||
            ui_node_get_text(cell, label, &length) != UI_OK || strcmp(label, "folder cell")) return 745;
        ui_node* editor = NULL;
        length = sizeof(label);
        if (ui_data_grid_begin_edit(row, 0, &editor) != UI_OK ||
            ui_node_get_text(editor, label, &length) != UI_OK || strcmp(label, "Folder") ||
            ui_data_grid_finish_edit(editor, 0) != UI_OK || ui_app_poll(app, 0) != UI_OK) return 746;
    }
    ui_node* second = template_content(host, 1, "file");
    if (!second || !template_content(host, 0, "directory")) return 75;
    ui_node* row = NULL;
    uint64_t before = 0, after = 0;
    if (ui_node_get_child(host, UI_VISUAL_TREE, 0, &row) != UI_OK ||
        ui_node_get_debug_id(row, &before) != UI_OK) return 751;
    kinds[0] = "File";
    if (ui_model_notify_property_changed(rows[0], "Kind") != UI_OK || ui_app_poll(app, 0) != UI_OK ||
        !template_content(host, 0, "file") || template_content(host, 1, "file") != second) return 76;
    if (ui_node_get_child(host, UI_VISUAL_TREE, 0, &row) != UI_OK ||
        ui_node_get_debug_id(row, &after) != UI_OK || before != after) return 761;
    if (ui_node_set_item_template_selector(host, select_folder, rows[1]) != UI_OK ||
        !template_content(host, 0, "file") || !template_content(host, 1, "directory")) return 762;
    if (ui_node_set_item_template_selector(host, select_folder, NULL) != UI_ERROR_INVALID_STATE ||
        !template_content(host, 1, "directory")) return 763;
    if (ui_node_set_item_template_selector(host, NULL, NULL) != UI_OK ||
        !template_content(host, 1, "file")) return 764;
    if (ui_node_set_item_template(host, NULL, NULL, 0) != UI_OK ||
        !content_repaints(app, template_content(host, 0, "typed"))) return 765;
    ui_node* plain = NULL;
    char text[16];
    uint32_t size = sizeof(text);
    if (ui_node_get_child(host, UI_VISUAL_TREE, 1, &plain) != UI_OK ||
        ui_node_get_text(plain, text, &size) != UI_OK || strcmp(text, "same")) return 766;
    if (ui_node_set_items_source(host, NULL) != UI_OK || ui_model_destroy(items) != UI_OK ||
        ui_model_destroy(rows[0]) != UI_OK || ui_model_destroy(rows[1]) != UI_OK) return 77;
    return 0;
}

static int verify(ui_app* app)
{
    if (!reject(app, "<!DOCTYPE Window SYSTEM 'https://example.org/x'><Window/>",
                UI_FLECK_FORBIDDEN, 1) ||
        !reject(app, "<Window xmlns='urn:sunfleck:v1'>\n<Button Content='&external;'/></Window>",
                UI_FLECK_FORBIDDEN, 2) ||
        !reject(app, "<Window xmlns='urn:sunfleck:v1'>\n<Missing/></Window>", UI_FLECK_ELEMENT, 2) ||
        !reject(app, "<Window xmlns='urn:sunfleck:v1'>\n<Button Unknown='a'/></Window>",
                UI_FLECK_ATTRIBUTE, 2) ||
        !reject(app, "<Window xmlns='urn:sunfleck:v1' Width='wide'><Button/></Window>",
                UI_FLECK_VALUE, 1) ||
        !reject(app, "<Window xmlns='urn:sunfleck:v1'><StackPanel></Grid></Window>",
                UI_FLECK_SYNTAX, 1) ||
        !reject(app, "<Window xmlns='urn:sunfleck:v1'><Button Content='\xff'/></Window>",
                UI_FLECK_SYNTAX, 1) ||
        !reject(app, "<Window xmlns='urn:sunfleck:v1'><ListView><Button/></ListView></Window>",
                UI_FLECK_ELEMENT, 1) ||
        !reject(app, "<Window xmlns='urn:sunfleck:v1'><Panel><Label Anchor='absent'/></Panel></Window>",
                UI_FLECK_VALUE, 1) ||
        !reject(app, "<Window xmlns='urn:sunfleck:v1'><Panel><Button Id='same'/><Button Id='same'/></Panel></Window>",
                UI_FLECK_VALUE, 1)) {
        return 1;
    }
    char deep[4096] = "<Window xmlns='urn:sunfleck:v1'>";
    for (int i = 0; i < 64; ++i) {
        strcat(deep, "<StackPanel>");
    }
    if (!reject(app, deep, UI_FLECK_LIMIT, 1)) {
        return 2;
    }
    const size_t limit = 1024 * 1024 + 1;
    char* large = malloc(limit);
    ui_fleck_diagnostic diagnostic;
    if (!large) {
        return 3;
    }
    const ui_result status = ui_app_load_fleck(app, large, limit, &diagnostic);
    free(large);
    if (status != UI_ERROR_INVALID_ARGUMENT || diagnostic.code != UI_FLECK_LIMIT) {
        return 3;
    }
    const char valid[] = "\xef\xbb\xbf<?xml version='1.0' encoding='UTF-8'?>"
        "<!-- example --><Window xmlns='urn:sunfleck:v1' Width='400' Height='240'>"
        "<StackPanel Spacing='12' Padding='16'><TextBlock Text='A &amp; &#x4e2d;'/>"
        "<Button Content='Continue'/></StackPanel></Window>";
    if (ui_app_load_fleck(app, valid, sizeof(valid) - 1, &diagnostic) != UI_OK ||
        diagnostic.code != UI_FLECK_NONE ||
        !reject(app, "<Window xmlns='urn:sunfleck:v1' Width='wide'><Button/></Window>",
                UI_FLECK_VALUE, 1) ||
        ui_app_open_window(app) != UI_OK || ui_app_poll(app, 0) != UI_OK) {
        return 4;
    }
    uint32_t width = 0, height = 0;
    const uint8_t* pixels = ui_app_pixels(app, &width, &height);
    ui_theme palette;
    if (!pixels || width != 400 || height != 240 || ui_theme_init(&palette, 0, 0) != UI_OK ||
        pixels[(100 * width + 35) * 4] != (palette.colors[UI_THEME_CARD] >> 16) ||
        pixels[(100 * width + 32) * 4] != (palette.colors[UI_THEME_DIVIDER] >> 16) ||
        ui_app_load_fleck(app, valid, sizeof(valid) - 1, &diagnostic) != UI_ERROR_INVALID_STATE) {
        return 5;
    }
    return 0;
}

static void count_action(ui_node* node, void* context)
{
    (void)node;
    ++*(unsigned*)context;
}

static int text_is(ui_node* node, const char* expected)
{
    char text[32];
    uint32_t size = sizeof(text);
    return ui_node_get_text(node, text, &size) == UI_OK && strcmp(text, expected) == 0;
}

static ui_result load_with_context(ui_app* app, const void* page, size_t size, int binary,
                                   const ui_fleck_data_context* context, ui_fleck_diagnostic* diagnostic)
{
    return binary ? ui_app_load_fleck_resource_with_context(app, page, size, context, diagnostic)
        : ui_app_load_fleck_with_context(app, page, size, context, diagnostic);
}

static int verify_bindings(ui_app* app, const void* page, size_t size, int binary)
{
    ui_fleck_diagnostic diagnostic;
    ui_text_source* source = NULL;
    ui_command* command = NULL;
    ui_node *label = NULL, *button = NULL;
    const char* text_name = binary ? "count" : "CountText";
    const char* command_name = binary ? "increment" : "IncrementCount";
    unsigned calls = 0, override_calls = 0, first_calls = 0;
    ui_result status = binary ? ui_app_load_fleck_resource(app, page, size, &diagnostic)
        : ui_app_load_fleck(app, page, size, &diagnostic);
    if (status != UI_ERROR_INVALID_ARGUMENT || diagnostic.code != UI_FLECK_VALUE ||
        ui_text_source_create(app, "Initial", &source) != UI_OK ||
        ui_command_create(app, count_action, &first_calls, &command) != UI_OK ||
        0) {
        return 6;
    }
    ui_node* first_label = NULL;
    ui_text_source* first_source = source;
    const ui_fleck_text_export first_text_exports[] = {{text_name, first_source}};
    const ui_fleck_command_export first_command_exports[] = {{command_name, command}};
    const ui_fleck_data_context first_context = {first_text_exports, 1, first_command_exports, 1};
    if (load_with_context(app, page, size, binary, &first_context, &diagnostic) != UI_OK ||
        ui_app_find_fleck_node(app, "count", &first_label) != UI_OK || !text_is(first_label, "Initial")) {
        return 9;
    }

    if (ui_text_source_create(app, "Second", &source) != UI_OK ||
        ui_command_create(app, count_action, &calls, &command) != UI_OK) {
        return 9;
    }
    const ui_fleck_text_export text_exports[] = {{text_name, source}};
    const ui_fleck_command_export command_exports[] = {{command_name, command}};
    const ui_fleck_data_context context = {text_exports, 1, command_exports, 1};
    const ui_fleck_data_context empty = {0};
    ui_node* current = NULL;
    if (load_with_context(app, page, size, binary, &context, &diagnostic) != UI_OK ||
        ui_app_find_fleck_node(app, "count", &label) != UI_OK ||
        ui_app_find_fleck_node(app, "increment", &button) != UI_OK ||
        !text_is(label, "Second") || !text_is(first_label, "Initial") ||
        load_with_context(app, page, size, binary, &empty, &diagnostic) != UI_ERROR_INVALID_ARGUMENT ||
        diagnostic.code != UI_FLECK_VALUE ||
        ui_app_find_fleck_node(app, "count", &current) != UI_OK || current != label ||
        ui_text_source_set(first_source, "First changed") != UI_OK ||
        !text_is(first_label, "First changed") || !text_is(label, "Second") ||
        ui_text_source_set(source, "Updated") != UI_OK || !text_is(label, "Updated") ||
        ui_app_open_window(app) != UI_OK || ui_app_poll(app, 0) != UI_OK ||
        ui_app_activate_button(app) != UI_OK || calls != 1 || first_calls != 0 ||
        ui_node_set_action(button, count_action, &override_calls) != UI_OK ||
        ui_app_activate_button(app) != UI_OK || calls != 1 || first_calls != 0 || override_calls != 1 ||
        ui_node_set_text(label, "Literal") != UI_OK ||
        ui_text_source_set(source, "Ignored") != UI_OK || !text_is(label, "Literal")) {
        return 7;
    }
    return 0;
}

static int verify_resource(ui_app* app, const char* path)
{
    unsigned char page[4096];
    FILE* file = fopen(path, "rb");
    if (!file) {
        return 8;
    }
    const size_t size = fread(page, 1, sizeof(page), file);
    const int failed = ferror(file);
    fclose(file);
    return failed || size == sizeof(page) ? 8 : verify_bindings(app, page, size, 1);
}

int main(int argc, char** argv)
{
    const ui_app_options options = {sizeof(options), UI_API_VERSION, UI_SOFTWARE, UI_HEADLESS};
    ui_app* app = NULL;
    if (ui_app_create(&options, &app) != UI_OK) {
        return 1;
    }
    if (argc == 3 && strcmp(argv[1], "--selector") == 0) {
        const int check = verify_selector(app, argv[2]);
        ui_app_destroy(app);
        if (check) fprintf(stderr, "Binary selector check %d failed\n", check);
        return check;
    }
    int result = argc == 2 ? verify_resource(app, argv[1]) : verify(app);
    if (!result && argc != 2) {
        ui_app_destroy(app);
        if (ui_app_create(&options, &app) != UI_OK) return 1;
        result = verify_selector(app, NULL);
        if (result) fprintf(stderr, "Template selector check %d failed\n", result);
    }
    ui_app_destroy(app);
    if (result || argc == 2) {
        return result;
    }

    const char page[] = "<Window xmlns='urn:sunfleck:v1'><StackPanel>"
        "<TextBlock Id='count' Text='{Binding CountText, Mode=OneWay}'/>"
        "<Button Id='increment' Command='{Binding IncrementCount}'/></StackPanel></Window>";
    if (ui_app_create(&options, &app) != UI_OK) {
        return 1;
    }
    result = verify_bindings(app, page, sizeof(page) - 1, 0);
    ui_app_destroy(app);
    return result;
}
