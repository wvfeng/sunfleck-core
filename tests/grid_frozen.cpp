#include <sunfleck/property_model.hpp>
#include "../src/fleck.h"
#include "../src/ui_tree.h"
#include <cstdio>
#include <stdexcept>

using namespace sunfleck;
#define CHECK(expr) do { if (!(expr)) throw std::runtime_error(std::to_string(__LINE__) + ": " #expr); } while (false)
#define OK(expr) CHECK((expr) == UI_OK)

static void open(App& app, unsigned dpi)
{
    app.openWindow();
    OK(ui_host_resize(app.nativeHandle(), 520*dpi/96, 300*dpi/96, dpi));
    OK(ui_host_focus(app.nativeHandle(), 1));
    app.poll(0);
}

static void gesture(App& app, int x, int y, int delta = 0)
{
    OK(ui_host_pointer(app.nativeHandle(), UI_POINTER_DOWN, x, y));
    if (delta) OK(ui_host_pointer(app.nativeHandle(), UI_POINTER_MOVE, x+delta, y));
    OK(ui_host_pointer(app.nativeHandle(), UI_POINTER_UP, x+delta, y));
    app.poll(0);
}

static void virtual_columns(unsigned dpi)
{
    App app(UI_SOFTWARE, true);
    PropertyModel rows(app);
    rows.enableTextCollection();
    std::vector<const char*> labels(500, "row");
    rows.spliceItems(0, 0, labels);
    const auto id = rows.item(0).first;
    auto grid = app.createNode(UI_DATA_GRID);
    CHECK(grid.frozenColumnCount() == 0);
    CHECK(ui_data_grid_set_frozen_column_count(app.createNode(UI_GRID).nativeHandle(), 1) == UI_ERROR_INVALID_ARGUMENT);
    CHECK(ui_data_grid_get_frozen_column_count(grid.nativeHandle(), nullptr) == UI_ERROR_INVALID_ARGUMENT);
    grid.setFrozenColumnCount(3);
    std::vector<std::string> fields(160);
    std::vector<ui_data_grid_column> columns;
    for (unsigned i = 0; i < fields.size(); ++i) {
        fields[i] = "Field" + std::to_string(i);
        columns.push_back({fields[i].c_str(),fields[i].c_str(),110,0});
    }
    columns[0].width = 80;
    columns[1].width = 0;
    columns[2].width = 60;
    grid.setGridColumns(columns.data(), static_cast<uint32_t>(columns.size()));
    CHECK(grid.frozenColumnCount() == 3);
    OK(ui_data_grid_set_cell_provider(grid.nativeHandle(), [](void*,uint64_t,uint32_t,const char* path) {
        return path;
    }, nullptr));
    grid.setItemsSource(rows.nativeHandle());
    app.setRoot(grid);
    open(app, dpi);
    const auto& table = *grid.nativeHandle()->table;
    const auto cell = [&](uint32_t column) { return grid.realizedItem(id,column).value(); };
    const auto origin = cell(0).nativeHandle()->bounds.left;
    const auto px = [&](int dip) { return int(dip*dpi/96); };
    grid.scrollTo(704,0);
    app.poll(0);
    CHECK(grid.childCount(UI_VISUAL_TREE) < 32 && table.visible < 12);
    CHECK(!grid.realizedItem(id,1) && !grid.realizedItem(id,3));
    CHECK(cell(0).text() == "Field0" && cell(2).text() == "Field2" && cell(9).text() == "Field9");
    CHECK(cell(0).nativeHandle()->bounds.left == origin && cell(2).nativeHandle()->bounds.left == origin+px(80));
    CHECK(cell(9).nativeHandle()->bounds.left == origin+px(96));
    CHECK(cell(9).nativeHandle()->visible.left == origin+px(140));
    CHECK(grid.nativeHandle()->horizontal_bar.left == origin+px(140));
    gesture(app, origin+px(80), table.header.top+8, px(24));
    CHECK(grid.columnWidth(0) == 104 && grid.columnWidth(9) == 110);
    CHECK(cell(2).nativeHandle()->bounds.left == origin+px(104));
    CHECK(cell(9).nativeHandle()->visible.left == origin+px(164));
    gesture(app, cell(9).nativeHandle()->bounds.right, table.header.top+8, px(16));
    CHECK(grid.columnWidth(9) == 126 && grid.columnWidth(0) == 104);
    grid.revealItem(id,150);
    app.poll(0);
    CHECK(grid.revealStatus() == UI_REVEAL_COMPLETED && cell(150).text() == "Field150");
    const auto scrolled = grid.scrollMetrics().left;
    grid.revealItem(id,0);
    app.poll(0);
    CHECK(grid.revealStatus() == UI_REVEAL_COMPLETED && grid.scrollMetrics().left == scrolled);
    CHECK(cell(0).nativeHandle()->bounds.left == origin && !grid.realizedItem(id,9));
    grid.setFrozenColumnCount(UINT32_MAX);
    app.poll(0);
    CHECK(table.visible < 12 && grid.scrollMetrics().max_left == 0 && !grid.realizedItem(id,150));
    grid.setFrozenColumnCount(0);
    grid.scrollTo(704,0);
    app.poll(0);
    CHECK(!grid.realizedItem(id,0) && grid.scrollMetrics().left == 704);
}

static void template_editor(bool compiled)
{
    App app(UI_SOFTWARE,true);
    int value = 7;
    PropertyModel item(app), rows(app);
    item.property("Quantity", [&] { return value; }, [&](int next) { value = next; });
    item.property("Name", [] { return std::string("row"); });
    rows.enableTextCollection();
    const char* labels[] = {"row"};
    ui_model* models[] = {item.nativeHandle()};
    rows.spliceModels(0,0,labels,models);
    const auto id = rows.item(0).first;
    constexpr auto xml = R"(<Window xmlns="urn:sunfleck:v1"><DataGrid Id="grid" FrozenColumnCount="1" Height="170">
      <DataGrid.RowTemplate><Grid><Border IsHitTestVisible="false"/><DataGridCellsPresenter/></Grid></DataGrid.RowTemplate>
      <DataGrid.Columns>
        <DataGridTemplateColumn Header="Qty" Binding="{Binding Quantity}" Width="96">
          <DataGridTemplateColumn.CellTemplate>
            <DataTemplate><TextBlock Text="{Binding Quantity}"/></DataTemplate>
          </DataGridTemplateColumn.CellTemplate>
          <DataGridTemplateColumn.CellEditingTemplate>
            <DataTemplate><Border><TextBox Text="{Binding Quantity, Mode=TwoWay, UpdateSourceTrigger=Explicit}"/></Border></DataTemplate>
          </DataGridTemplateColumn.CellEditingTemplate>
        </DataGridTemplateColumn>
        <DataGridTextColumn Header="First" Binding="{Binding Name}" Width="320"/>
        <DataGridTextColumn Header="Second" Binding="{Binding Name}" Width="320"/>
        <DataGridTextColumn Header="Third" Binding="{Binding Name}" Width="320"/>
      </DataGrid.Columns>
    </DataGrid></Window>)";
    if (compiled) {
        fleck::Page page;
        ui_fleck_diagnostic diagnostic{};
        CHECK(fleck::parse(xml,page,diagnostic));
        const auto bytes = fleck::compile_resource(page);
        OK(ui_app_load_fleck_resource(app.nativeHandle(),bytes.data(),bytes.size(),&diagnostic));
    } else app.loadFleck(xml);
    auto grid = app.findFleckNode("grid");
    CHECK(grid.frozenColumnCount() == 1);
    grid.setItemsSource(rows.nativeHandle());
    open(app,96);
    grid.scrollTo(387,0);
    app.poll(0);
    const auto& table = *grid.nativeHandle()->table;
    const auto box = grid.realizedItem(id,0).value().nativeHandle()->visible;
    gesture(app,box.right+18,table.header.top+8);
    CHECK(table.sort_column == 2);
    gesture(app,box.left+18,table.header.top+8);
    CHECK(table.sort_column == 0);
    gesture(app,box.right-20,box.top+8);
    app.poll(0);
    auto editor = [&] { return grid.realizedItem(id,0).value().child(UI_VISUAL_TREE,0); };
    CHECK(editor().hasFocus());
    const auto original = editor().debugId();
    ui_host_text_state text{};
    text.struct_size = sizeof(text);
    text.version = 1;
    OK(ui_host_text_read(app.nativeHandle(),&text));
    CHECK(text.active);
    OK(ui_host_text_update(app.nativeHandle(),text.session,text.revision,"41",2,2,2,0));
    grid.scrollTo(0,0);
    grid.setColumnWidth(0,124);
    app.poll(0);
    CHECK(editor().debugId() == original && editor().hasFocus() && editor().text() == "41" && value == 7);
    CHECK(editor().nativeHandle()->bounds.left == box.left && editor().nativeHandle()->bounds.right == box.left+124);
    editor().finishCellEdit(true);
    app.poll(0);
    CHECK(value == 41 && grid.realizedItem(id,0)->text() == "41");
    grid.setColumnSize(0,"Auto");
    grid.setColumnSize(1,"*");
    app.poll(0);
    CHECK(grid.columnWidth(0) >= 16 && grid.realizedItem(id,0)->nativeHandle()->bounds.left == box.left);
}

static void scrolling_editors()
{
    App app(UI_SOFTWARE,true);
    int quantity = 7, price = 8, discount = 9;
    PropertyModel item(app), rows(app);
    item.property("Quantity", [&] { return quantity; }, [&](int next) { quantity = next; });
    item.property("Price", [&] { return price; }, [&](int next) { price = next; });
    item.property("Discount", [&] { return discount; }, [&](int next) { discount = next; });
    rows.enableTextCollection();
    const char* labels[] = {"row"};
    ui_model* models[] = {item.nativeHandle()};
    rows.spliceModels(0,0,labels,models);
    const auto id = rows.item(0).first;
    app.loadFleck(R"(<Window xmlns="urn:sunfleck:v1"><DataGrid Id="grid" FrozenColumnCount="1" Height="170">
      <DataGrid.RowTemplate><Grid><Border IsHitTestVisible="false"/><DataGridCellsPresenter/></Grid></DataGrid.RowTemplate>
      <DataGrid.Columns>
        <DataGridTextColumn Header="Fixed" Binding="{Binding Quantity}" Width="80"/>
        <DataGridTextColumn Header="Before" Binding="{Binding Discount, Mode=TwoWay, UpdateSourceTrigger=Explicit}" Width="120"/>
        <DataGridTemplateColumn Header="Order" Binding="{Binding Quantity}" Width="200">
          <DataGridTemplateColumn.CellTemplate>
            <DataTemplate><TextBlock Text="{Binding Quantity}"/></DataTemplate>
          </DataGridTemplateColumn.CellTemplate>
          <DataGridTemplateColumn.CellEditingTemplate>
            <DataTemplate><StackPanel Orientation="Horizontal">
              <TextBox Width="90" Text="{Binding Quantity, Mode=TwoWay, UpdateSourceTrigger=Explicit}"/>
              <TextBox Width="90" Text="{Binding Price, Mode=TwoWay, UpdateSourceTrigger=Explicit}"/>
            </StackPanel></DataTemplate>
          </DataGridTemplateColumn.CellEditingTemplate>
        </DataGridTemplateColumn>
        <DataGridTextColumn Header="After" Binding="{Binding Discount, Mode=TwoWay, UpdateSourceTrigger=Explicit}" Width="120"/>
        <DataGridTextColumn Header="Last" Binding="{Binding Price}" Width="320"/>
      </DataGrid.Columns>
    </DataGrid></Window>)");
    auto grid = app.findFleckNode("grid");
    grid.setItemsSource(rows.nativeHandle());
    open(app,96);
    auto edit = [&](const char* draft) {
        ui_host_text_state state{};
        state.struct_size = sizeof(state);
        state.version = 1;
        OK(ui_host_text_read(app.nativeHandle(),&state));
        CHECK(state.active);
        OK(ui_host_text_update(app.nativeHandle(),state.session,state.revision,draft,2,2,2,0));
    };
    auto row = grid.realizedItem(id).value();
    const auto first = row.beginCellEdit(2).debugId();
    app.poll(0);
    const auto second = row.cellEditInput(1).debugId();
    edit("31");
    CHECK(app.hostKeyDown(UI_KEY_TAB));
    app.poll(0);
    edit("42");
    grid.scrollTo(128,0);
    app.poll(0);
    CHECK(!grid.realizedItem(id,1) && grid.realizedItem(id,2)->nativeHandle()->grid.cell.column == 1);
    CHECK(row.cellEditInput(0).debugId() == first && row.cellEditInput(0).text() == "31");
    CHECK(row.cellEditInput(1).debugId() == second && row.cellEditInput(1).text() == "42");
    CHECK(row.cellEditInput(1).hasFocus() && quantity == 7 && price == 8);
    row.cellEditInput(1).finishCellEdit(true);
    app.poll(0);
    CHECK(quantity == 31 && price == 42);

    // Identical binding paths do not make the two scrolling text columns interchangeable.
    auto plain = grid.realizedItem(id,3).value();
    const auto original = plain.debugId();
    plain.focus();
    app.poll(0);
    edit("53");
    grid.scrollTo(0,0);
    app.poll(0);
    plain = grid.realizedItem(id,3).value();
    CHECK(plain.debugId() == original && plain.hasFocus() && plain.text() == "53" && discount == 9);
    CHECK(plain.nativeHandle()->grid.cell.column == 3 && grid.realizedItem(id,1)->text() == "9");
    plain.finishCellEdit(true);
    CHECK(discount == 53);

    // Replacing columns must still locate the presenter after the decorative Border.
    const ui_data_grid_column replacement[] = {{"Discount","Updated",130,1},{"Quantity","Quantity",100,1}};
    grid.setGridColumns(replacement,2);
    app.poll(0);
    CHECK(grid.frozenColumnCount() == 1);
    CHECK(grid.realizedItem(id,0).value().text() == "53");
    CHECK(grid.realizedItem(id,1).value().text() == "31");
}

int main() try {
    for (auto dpi : {96u,120u,144u,192u}) virtual_columns(dpi);
    template_editor(false);
    template_editor(true);
    scrolling_editors();
    fleck::Page page;
    ui_fleck_diagnostic diagnostic{};
    CHECK(!fleck::parse(R"(<Window xmlns="urn:sunfleck:v1"><DataGrid FrozenColumnCount="-1"/></Window>)",page,diagnostic));
    CHECK(!fleck::parse(R"(<Window xmlns="urn:sunfleck:v1"><Grid FrozenColumnCount="1"/></Window>)",page,diagnostic));
    return 0;
} catch (const std::exception& error) {
    std::fprintf(stderr,"Frozen columns: %s\n",error.what());
    return 1;
}
