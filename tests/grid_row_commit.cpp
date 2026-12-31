#include <sunfleck/property_model.hpp>
#include <cstdio>
#include <stdexcept>

using namespace sunfleck;
#define CHECK(expr) do { if (!(expr)) throw std::runtime_error(std::to_string(__LINE__) + ": " #expr); } while (false)
#define OK(expr) CHECK((expr) == UI_OK)

struct Values {
    int first = 7, second = 8;
    int writes = 0, saves = 0;
    int saved_first = 0, saved_second = 0;
    static void save(ui_node*, void* context) {
        auto& values = *static_cast<Values*>(context);
        ++values.saves;
        values.saved_first = values.first;
        values.saved_second = values.second;
    }
};

static void exercise(bool explicit_update)
{
    App app(UI_SOFTWARE,true);
    Values value;
    PropertyModel model(app), items(app);
    ui_node* nested = nullptr;
    ui_result reentry = UI_OK;
    model.property("First",[&] { return value.first; },[&](int n) {
        ++value.writes;
        value.first = n;
        if (nested) reentry = ui_node_update_source(nested,UI_PROPERTY_TEXT);
    });
    model.property("Second",[&] { return value.second; },[&](int n) { ++value.writes; value.second = n; });
    items.enableTextCollection();
    const char* labels[] = {"one"};
    ui_model* models[] = {model.nativeHandle()};
    items.spliceModels(0,0,labels,models);
    const std::string trigger = explicit_update ? "Explicit" : "LostFocus";
    app.loadFleck(std::string(R"(<Window xmlns="urn:sunfleck:v1"><StackPanel>
        <Button Id="save" Content="Save"/>
        <DataGrid Id="grid" Height="150"><DataGrid.Columns>
          <DataGridTextColumn Header="First" Binding="{Binding First, Mode=TwoWay, UpdateSourceTrigger=)") +
        trigger + R"(}"/>
          <DataGridTextColumn Header="Second" Binding="{Binding Second, Mode=TwoWay, UpdateSourceTrigger=)" +
        trigger + R"(}"/>
        </DataGrid.Columns></DataGrid></StackPanel></Window>)");
    auto grid = app.findFleckNode("grid");
    auto button = app.findFleckNode("save");
    grid.setItemsSource(items.nativeHandle());
    ui_command* command = nullptr;
    OK(ui_command_create(app.nativeHandle(),Values::save,&value,&command));
    OK(ui_node_bind_command(button.nativeHandle(),command));
    grid.setCommandBinding("Save",command);
    grid.setInputBinding(UI_KEY_F8,0,UI_EVENT_BUBBLE,"Save");
    app.openWindow();
    OK(ui_host_resize(app.nativeHandle(),520,260,96));
    OK(ui_host_focus(app.nativeHandle(),1));
    app.poll(0);
    auto row = grid.child(UI_VISUAL_TREE,0);
    auto cells = row.child(UI_VISUAL_TREE,0);
    auto first = cells.child(UI_VISUAL_TREE,0), second = cells.child(UI_VISUAL_TREE,1);
    CHECK(ui_data_grid_finish_row_edit(nullptr,1) == UI_ERROR_INVALID_ARGUMENT);
    CHECK(ui_data_grid_finish_row_edit(grid.nativeHandle(),1) == UI_ERROR_INVALID_ARGUMENT);
    CHECK(ui_data_grid_finish_row_edit(row.nativeHandle(),2) == UI_ERROR_INVALID_ARGUMENT);
    auto edit = [&](Node input,const std::string& draft) {
        input.focus();
        app.poll(0);
        ui_host_text_state text{};
        text.struct_size = sizeof(text);
        text.version = 1;
        OK(ui_host_text_read(app.nativeHandle(),&text));
        CHECK(text.active);
        const auto length = static_cast<uint32_t>(draft.size());
        OK(ui_host_text_update(app.nativeHandle(),text.session,text.revision,draft.c_str(),length,length,length,0));
    };
    edit(first,"11");
    edit(second,"12x");
    CHECK(!value.writes);
    button.focus();
    app.poll(0);
    app.activateButton();
    CHECK(value.first == 7 && value.second == 8 && !value.writes && !value.saves);
    CHECK(first.text() == "11" && second.text() == "12x" && second.hasFocus());
    CHECK(second.validation(UI_PROPERTY_TEXT).code == "invalid_source_value");
    CHECK(ui_data_grid_finish_row_edit(row.nativeHandle(),1) == UI_ERROR_INVALID_ARGUMENT);
    CHECK(!value.writes && !value.saves);
    edit(second,"12");
    uint32_t handled = 0;
    OK(ui_host_key_gesture(app.nativeHandle(),UI_KEY_F8,0,&handled));
    CHECK(handled && value.writes == 2 && value.saves == 1);
    CHECK(value.saved_first == 11 && value.saved_second == 12);
    row.finishRowEdit(true);
    CHECK(value.writes == 2);
    edit(first,"13");
    edit(second,"oops");
    row.finishRowEdit(false);
    CHECK(first.text() == "11" && second.text() == "12" && value.writes == 2);
    edit(first,"14");
    edit(second,"15");
    nested = second.nativeHandle();
    row.finishRowEdit(true);
    CHECK(reentry == UI_ERROR_INVALID_STATE);
    CHECK(value.first == 14 && value.second == 15 && value.writes == 4 && value.saves == 1);
    OK(ui_command_destroy(command));
}

int main() try {
    exercise(true);
    exercise(false);
    return 0;
} catch (const std::exception& error) {
    std::fprintf(stderr,"Grid row commit: %s\n",error.what());
    return 1;
}
