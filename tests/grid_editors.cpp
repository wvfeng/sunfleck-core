#include <sunfleck/property_model.hpp>
#include "../src/fleck.h"
#include <cstdio>
#include <stdexcept>
#include <vector>

using namespace sunfleck;
#define CHECK(expr) do { if (!(expr)) throw std::runtime_error(std::to_string(__LINE__) + ": " #expr); } while (false)
#define OK(expr) CHECK((expr) == UI_OK)

static void exercise(bool compiled)
{
    App app(UI_SOFTWARE, true);
    PropertyModel first(app), last(app), rows(app);
    int index = 0, quantity = 7, writes = 0, otherIndex = 1, otherQuantity = 83;
    first.property("Index", [&] { return index; }, [&](int v) { ++writes; index = v; });
    first.property("Quantity", [&] { return quantity; }, [&](int v) { ++writes; quantity = v; });
    last.property("Index", [&] { return otherIndex; }, [&](int v) { otherIndex = v; });
    last.property("Quantity", [&] { return otherQuantity; }, [&](int v) { otherQuantity = v; });
    rows.enableTextCollection();
    std::vector<const char*> labels(128, "row");
    std::vector<ui_model*> models(128, last.nativeHandle());
    models.front() = first.nativeHandle();
    rows.spliceModels(0, 0, labels, models);
    const auto xml = R"(<Window xmlns="urn:sunfleck:v1">
      <DataGrid Id="grid" Height="180"><DataGrid.Columns>
        <DataGridTemplateColumn Header="Order" Binding="{Binding Quantity}" Width="320">
          <DataGridTemplateColumn.CellTemplate>
            <DataTemplate><TextBlock Text="{Binding Quantity}"/></DataTemplate>
          </DataGridTemplateColumn.CellTemplate>
          <DataGridTemplateColumn.CellEditingTemplate>
            <DataTemplate><StackPanel Orientation="Horizontal">
              <ComboBox Width="100" SelectedIndex="{Binding Index, Mode=TwoWay}">
                <ListItem Text="First"/><ListItem Text="Second"/>
              </ComboBox>
              <Border Width="100"><TextBox Text="{Binding Quantity, Mode=TwoWay}"/></Border>
            </StackPanel></DataTemplate>
          </DataGridTemplateColumn.CellEditingTemplate>
        </DataGridTemplateColumn>
      </DataGrid.Columns></DataGrid>
    </Window>)";
    auto* host = app.nativeHandle();
    if (compiled) {
        fleck::Page page;
        ui_fleck_diagnostic diagnostic{};
        CHECK(fleck::parse(xml, page, diagnostic));
        const auto bytes = fleck::compile_resource(page);
        OK(ui_app_load_fleck_resource(host, bytes.data(), bytes.size(), &diagnostic));
    } else app.loadFleck(xml);
    auto grid = app.findFleckNode("grid");
    grid.setItemsSource(rows.nativeHandle());
    app.openWindow();
    OK(ui_host_resize(host, 480, 260, 96));
    OK(ui_host_focus(host, 1));
    app.poll(0);
    const auto firstId = rows.item(0).first, lastId = rows.item(127).first;
    auto row = grid.child(UI_VISUAL_TREE, 0);
    ui_node* missing = nullptr;
    CHECK(ui_data_grid_get_edit_input(row.nativeHandle(), 0, &missing) == UI_ERROR_INVALID_STATE && !missing);
    auto begin = [&] {
        auto choice = row.beginCellEdit(0);
        app.poll(0);
        CHECK(choice.hasFocus() && choice.nativeHandle() == row.cellEditInput(0).nativeHandle());
        CHECK(ui_data_grid_get_edit_input(row.nativeHandle(), 2, &missing) == UI_ERROR_INVALID_ARGUMENT && !missing);
        return choice;
    };
    auto edit = [&](const std::string& draft) {
        ui_host_text_state state{};
        state.struct_size = sizeof(state);
        state.version = 1;
        OK(ui_host_text_read(host, &state));
        CHECK(state.active);
        const auto length = static_cast<uint32_t>(draft.size());
        OK(ui_host_text_update(host, state.session, state.revision, draft.c_str(), length, length, length, 0));
    };

    auto choice = begin();
    auto amount = row.cellEditInput(1);
    CHECK(app.hostKeyDown(UI_KEY_DOWN) && choice.value() == 1);
    CHECK(app.hostKeyDown(UI_KEY_TAB));
    app.poll(0);
    CHECK(amount.hasFocus() && !index && !writes);
    edit("12x");
    CHECK(app.hostKeyDown(UI_KEY_TAB, UI_KEY_SHIFT));
    app.poll(0);
    CHECK(choice.hasFocus() && !writes);
    CHECK(ui_data_grid_finish_edit(choice.nativeHandle(), 1) == UI_ERROR_INVALID_ARGUMENT);
    CHECK(amount.hasFocus() && amount.text() == "12x" && choice.value() == 1);
    CHECK(amount.validation(UI_PROPERTY_TEXT).code == "invalid_source_value" && !writes);
    edit("12");
    CHECK(app.hostKeyDown(UI_KEY_ENTER));
    app.poll(0);
    CHECK(index == 1 && quantity == 12 && writes == 2);

    choice = begin();
    amount = row.cellEditInput(1);
    CHECK(app.hostKeyDown(UI_KEY_UP) && choice.value() == 0);
    CHECK(app.hostKeyDown(UI_KEY_TAB));
    edit("17");
    CHECK(app.hostKeyDown(UI_KEY_ESCAPE));
    CHECK(choice.value() == 1 && amount.text() == "12" && writes == 2);
    app.poll(0);

    choice = begin();
    CHECK(app.hostKeyDown(UI_KEY_UP) && app.hostKeyDown(UI_KEY_TAB));
    edit("18");
    row.focus();
    app.poll(0);
    CHECK(index == 0 && quantity == 18 && writes == 4);

    // A retired row cannot lend its editor or draft to a recycled container.
    choice = begin();
    CHECK(app.hostKeyDown(UI_KEY_DOWN) && app.hostKeyDown(UI_KEY_TAB));
    edit("19");
    grid.revealItem(lastId, 0, UI_REVEAL_EDIT);
    app.poll(0);
    app.poll(0);
    CHECK(!grid.realizedItem(firstId) && grid.revealStatus() == UI_REVEAL_COMPLETED);
    auto lastRow = grid.realizedItem(lastId);
    CHECK(lastRow && lastRow->cellEditInput(0).value() == 1 && lastRow->cellEditInput(1).text() == "83");
    CHECK(!index && quantity == 18 && writes == 4 && otherIndex == 1 && otherQuantity == 83);
    lastRow->cellEditInput(1).finishCellEdit(false);
}

static void selected_value()
{
    App app(UI_SOFTWARE, true);
    PropertyModel a(app), b(app), options(app), item(app), rows(app);
    a.property("Code", [] { return 21; });
    b.property("Code", [] { return 35; });
    options.enableTextCollection();
    const char* labels[] = {"Small", "Large"};
    ui_model* choices[] = {a.nativeHandle(), b.nativeHandle()};
    options.spliceModels(0, 0, labels, choices);
    int code = 21;
    item.property("Options", [&] { return options.nativeHandle(); });
    item.property("Choice", [&] { return code; }, [&](int value) { code = value; });
    rows.enableTextCollection();
    const char* label[] = {"row"};
    ui_model* models[] = {item.nativeHandle()};
    rows.spliceModels(0, 0, label, models);
    app.loadFleck(R"(<Window xmlns="urn:sunfleck:v1">
      <DataGrid Id="grid"><DataGrid.Columns>
        <DataGridTemplateColumn Header="Size" Binding="{Binding Choice}">
          <DataGridTemplateColumn.CellTemplate>
            <DataTemplate><TextBlock Text="{Binding Choice}"/></DataTemplate>
          </DataGridTemplateColumn.CellTemplate>
          <DataGridTemplateColumn.CellEditingTemplate>
            <DataTemplate><ComboBox ItemsSource="{Binding Options}" SelectedValuePath="Code"
                SelectedValue="{Binding Choice, Mode=TwoWay}"/></DataTemplate>
          </DataGridTemplateColumn.CellEditingTemplate>
        </DataGridTemplateColumn>
      </DataGrid.Columns></DataGrid>
    </Window>)");
    auto grid = app.findFleckNode("grid");
    grid.setItemsSource(rows.nativeHandle());
    app.openWindow();
    OK(ui_host_focus(app.nativeHandle(), 1));
    app.poll(0);
    auto row = grid.child(UI_VISUAL_TREE, 0);
    auto input = row.beginCellEdit(0);
    app.poll(0);
    CHECK(input.value() == 0 && app.hostKeyDown(UI_KEY_DOWN) && input.value() == 1 && code == 21);
    input.finishCellEdit(true);
    app.poll(0);
    CHECK(code == 35);
    input = row.beginCellEdit(0);
    app.poll(0);
    CHECK(input.value() == 1 && app.hostKeyDown(UI_KEY_UP));
    input.finishCellEdit(false);
    CHECK(code == 35 && input.value() == 1);
    app.poll(0);
}

int main() try
{
    exercise(false);
    exercise(true);
    selected_value();
    return 0;
} catch (const std::exception& error) {
    std::fprintf(stderr, "DataGrid editors: %s\n", error.what());
    return 1;
}
