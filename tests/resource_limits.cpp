#include "../src/fleck.h"
#include "../src/ui_tree.h"
#include <cstdlib>
#include <source_location>
#include <iostream>
#include <string>
#include <sunfleck/property_model.hpp>
#include <sunfleck/ui.h>
#include <vector>
static void expect(ui_result r, ui_result wanted = UI_OK, std::source_location where = std::source_location::current()) {
    if (r != wanted) {
        std::cerr << where.line() << ": unexpected status " << r << " expected " << wanted << "\n";
        std::exit(1);
    }
}
struct App {
    ui_app *app = nullptr;
    App() {
        ui_app_options o{sizeof(o), UI_API_VERSION, UI_SOFTWARE, UI_HEADLESS};
        expect(ui_app_create(&o, &app));
    }
    ~App() { ui_app_destroy(app); }
    ui_model *model() {
        ui_model *m = nullptr;
        expect(ui_model_create(app, &m));
        return m;
    }
};
static ui_result get(void *, ui_binding_value *v) {
    v->kind = UI_VALUE_INT;
    v->integer = 1;
    return UI_OK;
}
static ui_result prop(ui_model *m, std::string key) {
    ui_model_property p{sizeof(p), 1, key.c_str(), UI_VALUE_INT, get, nullptr, nullptr};
    return ui_model_add_property(m, &p);
}
static ui_resource_usage usage(ui_app *app) {
    ui_resource_usage u{sizeof(u)};
    expect(ui_app_get_resource_usage(app, &u));
    return u;
}
static void require(bool value, const char *description) {
    if (!value) {
        std::cerr << description << "\n";
        std::exit(2);
    }
}
static void dock_layout_round_trip() {
    App app;
    ui_node *host = nullptr;
    ui_dock *dock = nullptr;
    expect(ui_node_create(app.app, UI_DOCK_HOST, &host));
    expect(ui_dock_create(host, &dock));
    ui_dock_item *last = nullptr;
    for (int i = 0; i < 513; ++i) {
        ui_node *content = nullptr;
        expect(ui_node_create(app.app, UI_TEXT_BLOCK, &content));
        auto id = "tab" + std::to_string(i);
        ui_dock_item_options options{sizeof(options), 1, id.c_str(), id.c_str(), content,
                                     UI_DOCK_DOCUMENT_KIND, UI_DOCK_DEFAULT_CAPABILITIES, 5000, 32};
        expect(ui_dock_register(dock, &options, &last));
    }
    auto save = [dock] {
        uint32_t size = 0;
        expect(ui_dock_save(dock, nullptr, &size));
        std::string layout(size, '\0');
        expect(ui_dock_save(dock, layout.data(), &size));
        require(size > 1 && layout.back() == '\0', "terminated dock layout");
        layout.pop_back();
        return layout;
    };
    expect(ui_dock_hide(last));
    const auto layout = save();
    expect(ui_dock_show(last));
    require(layout != save(), "last dock item changes saved layout");
    ui_fleck_diagnostic diagnostic{};
    expect(ui_dock_restore(dock, layout.data(), layout.size(), &diagnostic));
    ui_dock_state state{};
    expect(ui_dock_get_state(last, &state));
    require(state == UI_DOCK_HIDDEN && save() == layout, "restore all 513 dock items");
}

static void grid_resource_round_trip() {
    const std::string prefix(160, 'X');
    std::string xml = "<Window xmlns='urn:sunfleck:v1' Width='6000' Height='400'>"
                      "<DataGrid Id='table' Padding='128' Margin='8192'><DataGrid.Columns>";
    for (int i = 0; i < 513; ++i) {
        xml += "<DataGridTextColumn Width='5000' Binding='{Binding " + prefix + std::to_string(i) + "}'/>";
    }
    xml += "</DataGrid.Columns></DataGrid></Window>";
    ui_fleck_diagnostic diagnostic{};
    fleck::Page page;
    require(fleck::parse(xml, page, diagnostic), diagnostic.message);
    const auto resource = fleck::compile_resource(page);
    App app;
    expect(ui_app_load_fleck_resource(app.app, resource.data(), resource.size(), &diagnostic));
    ui_node *grid = nullptr;
    expect(ui_app_find_fleck_node(app.app, "table", &grid));
    require(grid->table && grid->table->columns.size() == 513, "compiled grid column count");
    for (size_t i = 0; i < grid->table->columns.size(); ++i) {
        const auto &column = grid->table->columns[i];
        require(column.path == prefix + std::to_string(i) && column.width == 5000, "compiled grid binding and width");
    }
}

int main() {
    dock_layout_round_trip();
    grid_resource_round_trip();
    {
        App a, b;
        auto source = a.model();
        expect(ui_model_enable_text_collection(source));
        std::vector<ui_model *> rows;
        for (int i = 0; i < 10000; ++i)
            rows.push_back(a.model());
        std::vector<const char *> labels(rows.size(), "item");
        expect(ui_collection_splice_models(source, 0, 0, labels.data(), rows.data(), 10000));
        expect(ui_collection_splice(source, 0, 10000, nullptr, 0));
        require(usage(a.app).models == 10001 && usage(b.app).models == 0, "borrowed models, per-app counts");
        for (auto *row : rows)
            expect(ui_model_destroy(row));
        for (int i = 0; i < 100; ++i) {
            auto *row = a.model();
            expect(ui_collection_splice_models(source, 0, 0, labels.data(), &row, 1));
            expect(ui_model_destroy(row));
            expect(ui_collection_splice(source, 0, 1, nullptr, 0));
        }
        require(usage(a.app).models == 1 && usage(a.app).peak_models == 10001, "model retirement");
    }
    {
        App a;
        auto m = a.model();
        for (int i = 0; i < 513; i++)
            expect(prop(m, "p" + std::to_string(i)));
        ui_model_property p{sizeof(p), 1, "extra", UI_VALUE_INT, get, nullptr, nullptr};
        expect(ui_model_add_properties(m, &p, 1));
        expect(ui_model_enable_text_collection(m));
        expect(prop(m, std::string(1024, 'p')));
        expect(prop(m, std::string(1025, 'p')), UI_ERROR_INVALID_ARGUMENT);
        for (int i = 0; i < 64; i++)
            expect(ui_model_begin_update(m));
        expect(ui_model_begin_update(m), UI_ERROR_INVALID_STATE);
        for (int i = 0; i < 64; i++)
            expect(ui_model_end_update(m));
        ui_text_source *s = nullptr;
        ui_command *c = nullptr;
        for (int i = 0; i < 513; ++i) {
            expect(ui_text_source_create(a.app, "", &s));
            expect(ui_command_create(a.app, [](ui_node *, void *) {}, nullptr, &c));
        }
        require(usage(a.app).sources == 513 && usage(a.app).commands == 513, "sources and commands");
    }
    {
        App a;
        expect(ui_app_open_window(a.app));
        ui_resource_limits limits{sizeof(limits)};
        expect(ui_app_get_resource_limits(a.app, &limits));
        require(!limits.model_capacity && limits.post_capacity == 1024 && limits.host_input_bytes == 1048576,
                "defaults");
        limits.model_capacity = 1;
        limits.post_capacity = 1025;
        expect(ui_app_set_resource_limits(a.app, &limits));
        auto *m = a.model();
        ui_model *extra = nullptr;
        expect(ui_model_create(a.app, &extra), UI_ERROR_INVALID_STATE);
        expect(ui_app_post(a.app, [](void *p) { expect(ui_model_destroy(static_cast<ui_model *>(p))); }, m, nullptr));
        int count = 0;
        auto task = [](void *p) { ++*static_cast<int *>(p); };
        for (int i = 1; i < 1025; i++)
            expect(ui_app_post(a.app, task, &count, nullptr));
        expect(ui_app_post(a.app, task, &count, nullptr), UI_ERROR_INVALID_STATE);
        limits.post_capacity = 1;
        expect(ui_app_set_resource_limits(a.app, &limits), UI_ERROR_INVALID_STATE);
        require(usage(a.app).posts == 1025, "pending");
        expect(ui_app_poll(a.app, 0));
        auto u = usage(a.app);
        require(count == 1024 && !u.posts && u.peak_posts == 1025 && u.rejected_posts == 1 && u.rejected_models == 1 &&
                    !u.models,
                "usage after poll");
        expect(ui_app_set_resource_limits(a.app, &limits));
        a.model();
    }
    {
        App a;
        ui_node *grid = nullptr;
        expect(ui_node_create(a.app, UI_DATA_GRID, &grid));
        std::vector<ui_data_grid_column> cols(513, {"Field", "Field", 16, 0});
        expect(ui_data_grid_set_columns(grid, cols.data(), 512));
        expect(ui_data_grid_set_columns(grid, cols.data(), 513));
        ui_node *g = nullptr;
        expect(ui_node_create(a.app, UI_GRID, &g));
        std::vector<ui_grid_track> tracks(257, {UI_GRID_STAR, 1});
        expect(ui_grid_set_tracks(g, tracks.data(), 256, nullptr, 0));
        expect(ui_grid_set_tracks(g, tracks.data(), 257, nullptr, 0));
        expect(ui_node_set_height(g, 4096));
        expect(ui_node_set_height(g, 4097));
        expect(ui_node_set_height(g, 10000001), UI_ERROR_INVALID_ARGUMENT);
        expect(ui_node_set_layout(g, 65, 10000000));
        ui_binding_value v{};
        v.kind = UI_VALUE_INT;
        v.integer = 10000000;
        expect(ui_node_set_property(g, UI_PROPERTY_HEIGHT, &v));
        v.integer++;
        expect(ui_node_set_property(g, UI_PROPERTY_HEIGHT, &v), UI_ERROR_INVALID_ARGUMENT);
    }
    {
        App a;
        ui_node *doc = nullptr;
        expect(ui_node_create(a.app, UI_DOCUMENT_VIEW, &doc));
        std::string json = R"({"version":1,"blocks":[]})";
        json.resize(16 * 1024 * 1024, ' ');
        expect(ui_document_load(doc, json.data(), json.size()));
        json += ' ';
        expect(ui_document_load(doc, json.data(), json.size()), UI_ERROR_INVALID_ARGUMENT);
    }
    {
        sunfleck::App a(UI_SOFTWARE, true);
        a.openWindow();
        auto *m = new sunfleck::PropertyModel(a);
        expect(ui_app_post(
            a.nativeHandle(), [](void *data) { delete static_cast<sunfleck::PropertyModel *>(data); }, m, nullptr));
        a.poll(0);
        require(usage(a.nativeHandle()).models == 0, "posted C++ destructor");
    }
    {
        App a;
        expect(ui_app_set_window_options(a.app, "wide", 8192, 2048));
        expect(ui_app_set_window_options(a.app, "too large", 8192, 2049), UI_ERROR_INVALID_ARGUMENT);
        ui_node *image = nullptr;
        expect(ui_node_create(a.app, UI_IMAGE, &image));
        std::vector<uint8_t> bytes(16384 * 4);
        expect(ui_node_set_image_rgba(image, bytes.data(), 16384, 1));
        expect(ui_node_set_image_rgba(image, bytes.data(), 16385, 1), UI_ERROR_INVALID_ARGUMENT);
        expect(ui_node_set_image_rgba(image, bytes.data(), 8192, 2049), UI_ERROR_INVALID_ARGUMENT);
    }
    {
        App a;
        auto source = a.model();
        expect(ui_model_enable_text_collection(source));
        std::vector<const char *> labels(100000, "row");
        expect(ui_collection_splice(source, 0, 0, labels.data(), 100000));
        ui_node *grid = nullptr;
        expect(ui_node_create(a.app, UI_DATA_GRID, &grid));
        ui_data_grid_column column{"Name", "", 80, 0};
        expect(ui_data_grid_set_columns(grid, &column, 1));
        unsigned calls = 0;
        expect(ui_data_grid_set_cell_provider(
            grid,
            [](void *context, uint64_t id, uint32_t index, const char *path) {
                require(id != 0 && index < 100000 && std::string(path) == "Name", "provider parameters");
                ++*static_cast<unsigned *>(context);
                return "value";
            },
            &calls));
        expect(ui_node_set_items_source(grid, source));
        expect(ui_app_set_root(a.app, grid));
        expect(ui_app_open_window(a.app));
        expect(ui_app_poll(a.app, 0));
        require(calls > 0 && calls < 1000 && usage(a.app).models == 1, "only realized cells fetched");
        ui_node *cell = grid;
        for (int level = 0; level < 3; ++level)
            expect(ui_node_get_child(cell, UI_VISUAL_TREE, 0, &cell));
        char text[32];
        uint32_t bytes = sizeof(text);
        expect(ui_node_get_text(cell, text, &bytes));
        require(std::string(text) == "value", "provider value");
    }
    for (int cols : {255, 256, 257, 512}) {
        App a;
        auto row = a.model();
        expect(prop(row, "Field"));
        auto source = a.model();
        expect(ui_model_enable_text_collection(source));
        const char *label = "row";
        expect(ui_collection_splice_models(source, 0, 0, &label, &row, 1));
        ui_node *grid = nullptr;
        expect(ui_node_create(a.app, UI_DATA_GRID, &grid));
        std::vector<ui_data_grid_column> columns(cols, {"Field", "", 16, 0});
        expect(ui_data_grid_set_columns(grid, columns.data(), cols));
        expect(ui_node_set_items_source(grid, source));
        expect(ui_app_set_root(a.app, grid));
        expect(ui_app_open_window(a.app));
        expect(ui_host_resize(a.app, 8192, 150, 72));
        expect(ui_app_poll(a.app, 0));
        uint32_t rows = 0, cells = 0;
        ui_node *first = nullptr;
        expect(ui_node_get_child_count(grid, UI_VISUAL_TREE, &rows));
        if (rows) {
            expect(ui_node_get_child(grid, UI_VISUAL_TREE, 0, &first));
            expect(ui_node_get_child_count(first, UI_VISUAL_TREE, &cells));
            if (cells == 1) {
                ui_node *content = nullptr;
                expect(ui_node_get_child(first, UI_VISUAL_TREE, 0, &content));
                expect(ui_node_get_child_count(content, UI_VISUAL_TREE, &cells));
                ui_node *last = nullptr;
                expect(ui_node_get_child(content, UI_VISUAL_TREE, cols - 1, &last));
                char value[16]{};
                uint32_t size = sizeof(value);
                expect(ui_node_get_text(last, value, &size));
                require(std::string(value) == "1", "last cell binding");
            }
        }
        if (cells != static_cast<unsigned>(cols)) std::cerr << "Expected " << cols << " got " << cells << '\n';
        require(rows == 1 && cells == static_cast<unsigned>(cols), "visible cells");
    }
    {
        App a;
        std::string xml = "<Window xmlns='urn:sunfleck:v1'><TextBlock Id='t' Text='abc' Width='100' Height='100' "
                          "MinWidth='1' MaxWidth='200' MinHeight='1' MaxHeight='200' Margin='1' "
                          "HorizontalAlignment='Left' VerticalAlignment='Top' FontSize='14' LineHeight='18' "
                          "Foreground='#ff000000' TextWrapping='Wrap' TextAlignment='Left' FontWeight='Bold'/></Window>";
        ui_fleck_diagnostic d{};
        expect(ui_app_load_fleck(a.app, xml.data(), xml.size(), &d));
        ui_node *text = nullptr;
        expect(ui_app_find_fleck_node(a.app, "t", &text));
        ui_binding_value weight{};
        expect(ui_node_get_property(text, UI_PROPERTY_FONT_WEIGHT, &weight));
        require(weight.integer == UI_FONT_BOLD, "attribute beyond the old 16-attribute limit");
    }
}
