#include <sunfleck/property_model.hpp>
#include "../src/fleck.h"
#include <cstdio>
#include <stdexcept>

using namespace sunfleck;

#define CHECK(expr) do { if (!(expr)) throw std::runtime_error(std::to_string(__LINE__) + ": " #expr); } while (false)
#define OK(expr) CHECK((expr) == UI_OK)

struct Record {
    int quantity = 7;
    int writes = 0;
    int commands = 0;
    int observed = 0;
    static void save(ui_node*, void* context)
    {
        auto& record = *static_cast<Record*>(context);
        ++record.commands;
        record.observed = record.quantity;
    }
};

enum class Editor { text, explicitText, onBlur, explicitUpdate };

static void exercise(Editor mode, bool compiled)
{
    App app(UI_SOFTWARE, true);
    Record record;
    PropertyModel item(app), items(app);
    item.property("Quantity", [&] { return record.quantity; }, [&](int value) {
        ++record.writes;
        record.quantity = value;
    });
    items.enableTextCollection();
    const char* labels[] = {"row"};
    ui_model* rows[] = {item.nativeHandle()};
    items.spliceModels(0, 0, labels, rows);
    const bool plain = mode == Editor::text || mode == Editor::explicitText;
    const bool deferred = mode == Editor::explicitUpdate || mode == Editor::explicitText;
    const auto trigger = deferred ? "Explicit" : "LostFocus";
    const auto column = plain
        ? std::string(R"(<DataGridTextColumn Header="Qty" Binding="{Binding Quantity, Mode=TwoWay, UpdateSourceTrigger=)") +
          trigger + R"(}"/>)"
        : std::string(R"(<DataGridTemplateColumn Header="Qty" Binding="{Binding Quantity}">
            <DataGridTemplateColumn.CellTemplate>
              <DataTemplate><TextBlock Text="{Binding Quantity}"/></DataTemplate>
            </DataGridTemplateColumn.CellTemplate>
            <DataGridTemplateColumn.CellEditingTemplate>
              <DataTemplate><Border><TextBox Text="{Binding Quantity, Mode=TwoWay, UpdateSourceTrigger=)") +
              trigger + R"(}"/></Border></DataTemplate>
            </DataGridTemplateColumn.CellEditingTemplate>
          </DataGridTemplateColumn>)";
    const auto xml = std::string(R"(<Window xmlns="urn:sunfleck:v1"><StackPanel>
        <Button Id="save" Content="Save"/>
        <DataGrid Id="grid" Height="150"><DataGrid.Columns>)") + column +
        "</DataGrid.Columns></DataGrid></StackPanel></Window>";
    if (compiled) {
        fleck::Page page;
        ui_fleck_diagnostic diagnostic{};
        CHECK(fleck::parse(xml, page, diagnostic));
        const auto bytes = fleck::compile_resource(page);
        OK(ui_app_load_fleck_resource(app.nativeHandle(), bytes.data(), bytes.size(), &diagnostic));
    } else {
        app.loadFleck(xml);
    }
    auto grid = app.findFleckNode("grid");
    auto button = app.findFleckNode("save");
    grid.setItemsSource(items.nativeHandle());
    ui_command* command = nullptr;
    OK(ui_command_create(app.nativeHandle(), Record::save, &record, &command));
    OK(ui_node_bind_command(button.nativeHandle(), command));
    grid.setCommandBinding("Save", command);
    grid.setInputBinding(UI_KEY_F8, 0, UI_EVENT_BUBBLE, "Save");
    app.openWindow();
    OK(ui_host_resize(app.nativeHandle(), 500, 280, 96));
    OK(ui_host_focus(app.nativeHandle(), 1));
    app.poll(0);
    auto begin = [&] {
        app.poll(0);
        auto row = grid.child(UI_VISUAL_TREE, 0);
        auto input = plain
            ? row.child(UI_VISUAL_TREE, 0).child(UI_VISUAL_TREE, 0)
            : row.beginCellEdit(0);
        app.poll(0);
        input.focus();
        app.poll(0);
        return input;
    };
    auto edit = [&](const std::string& draft) {
        ui_host_text_state text{};
        text.struct_size = sizeof(text);
        text.version = 1;
        OK(ui_host_text_read(app.nativeHandle(), &text));
        CHECK(text.active);
        const auto length = static_cast<uint32_t>(draft.size());
        OK(ui_host_text_update(app.nativeHandle(), text.session, text.revision,
                               draft.c_str(), length, length, length, 0));
    };
    auto gesture = [&] {
        uint32_t handled = 0;
        OK(ui_host_key_gesture(app.nativeHandle(), UI_KEY_F8, 0, &handled));
        CHECK(handled);
    };

    // Neither focus loss nor another Poll precedes a directly invoked command.
    auto input = begin();
    edit("11");
    CHECK(record.quantity == 7 && !record.writes);
    app.activateButton();
    CHECK(record.commands == 1 && record.observed == 11 && record.writes == 1);
    input = begin();
    edit("12x");
    button.focus();
    app.poll(0);
    app.activateButton();
    gesture();
    CHECK(record.commands == 1 && record.quantity == 11 && record.writes == 1);
    CHECK(input.text() == "12x" && input.validation(UI_PROPERTY_TEXT).code == "invalid_source_value");
    edit("12");
    gesture();
    CHECK(record.commands == 2 && record.observed == 12 && record.writes == 2);
    input = begin();
    edit("13");
    button.focus();
    app.poll(0);
    CHECK(record.quantity == (deferred ? 12 : 13) && record.writes == (deferred ? 2 : 3));
    app.activateButton();
    CHECK(record.commands == 3 && record.observed == 13 && record.writes == 3);

    input = begin();
    edit("bad");
    CHECK(ui_data_grid_finish_edit(input.nativeHandle(), 1) == UI_ERROR_INVALID_ARGUMENT);
    CHECK(ui_data_grid_finish_edit(input.nativeHandle(), 1) == UI_ERROR_INVALID_ARGUMENT);
    CHECK(input.text() == "bad" && record.writes == 3);
    input.finishCellEdit(false);
    CHECK(input.text() == "13" && input.validation(UI_PROPERTY_TEXT).status == UI_OK);
    app.activateButton();
    CHECK(record.commands == 4 && record.observed == 13 && record.writes == 3);
    input = begin();
    edit("21");
    input.finishCellEdit(true);
    app.activateButton();
    CHECK(record.commands == 5 && record.observed == 21 && record.writes == 4);
    app.poll(0);
    CHECK(record.writes == 4);
    input = begin();
    edit("23");
    const auto point = button.toWindow({5, 5});
    OK(ui_host_pointer(app.nativeHandle(), UI_POINTER_DOWN, int32_t(point.x), int32_t(point.y)));
    OK(ui_host_pointer(app.nativeHandle(), UI_POINTER_UP, int32_t(point.x), int32_t(point.y)));
    app.poll(0);
    CHECK(record.commands == 6 && record.observed == 23 && record.writes == 5);

    // The key route must stop at the editor rather than activating a parent.
    input = begin();
    edit("24x");
    uint32_t handled = 0;
    CHECK(ui_host_key_down(app.nativeHandle(), UI_KEY_ENTER, 0, 0, &handled) == UI_ERROR_INVALID_ARGUMENT);
    CHECK(handled && input.hasFocus() && input.text() == "24x" && record.quantity == 23);
    CHECK(app.hostKeyDown(UI_KEY_ESCAPE));
    CHECK(input.text() == "23" && input.validation(UI_PROPERTY_TEXT).status == UI_OK);
    input = begin();
    edit("24");
    CHECK(app.hostKeyDown(UI_KEY_ENTER));
    app.poll(0);
    CHECK(record.quantity == 24 && record.writes == 6 && record.commands == 6);
    OK(ui_command_destroy(command));
}

int main() try
{
    for (bool compiled : {false, true}) {
        for (auto mode : {Editor::text, Editor::explicitText, Editor::onBlur, Editor::explicitUpdate})
            exercise(mode, compiled);
    }
    return 0;
} catch (const std::exception& error) {
    std::fprintf(stderr, "Grid command commit: %s\n", error.what());
    return 1;
}
