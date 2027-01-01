#include <sunfleck/property_model.hpp>
#include "../src/accessible_grid.h"
#include "../src/ui_tree.h"
#include <cstdio>
#include <stdexcept>
#include <thread>

using namespace sunfleck;
#define CHECK(expr) do { if (!(expr)) throw std::runtime_error(std::to_string(__LINE__) + ": " #expr); } while (false)
#define OK(expr) CHECK((expr) == UI_OK)

static void open(App& app, unsigned dpi)
{
    app.openWindow();
    OK(ui_host_resize(app.nativeHandle(), 460 * dpi / 96, 250 * dpi / 96, dpi));
    OK(ui_host_focus(app.nativeHandle(), 1));
    app.poll(0);
}

struct Provider {
    ui_node* grid;
    uint32_t calls = 0;
    bool guarded = true;
    std::string value;
    static const char* read(void* data, uint64_t, uint32_t index, const char* path)
    {
        auto& source = *static_cast<Provider*>(data);
        ++source.calls;
        uint32_t rows, columns;
        if (ui_data_grid_accessible_size(source.grid, &rows, &columns) != UI_ERROR_INVALID_STATE) source.guarded = false;
        source.value = std::string(path) + " " + std::to_string(index);
        return source.value.c_str();
    }
};

static void virtual_cells(unsigned dpi)
{
    App app(UI_SOFTWARE, true);
    PropertyModel rows(app);
    rows.enableTextCollection();
    std::vector<const char*> labels(10000, "row");
    rows.spliceItems(0, 0, labels);
    auto grid = app.createNode(UI_DATA_GRID);
    auto* handle = grid.nativeHandle();
    const ui_data_grid_column columns[] = {
        {"Code", "编号", 90, 0}, {"Hidden", "Hidden", 0, 0}, {"Name", "Name", 160, 0},
        {"Team", "Team", 160, 0}, {"Office", "Office", 160, 0}, {"Total", "Total", 160, 0}
    };
    grid.setGridColumns(columns, 6);
    grid.setFrozenColumnCount(1);
    grid.setGridSelectionUnit(UI_GRID_SELECTION_CELL);
    Provider provider{handle};
    OK(ui_data_grid_set_cell_provider(handle, Provider::read, &provider));
    grid.setItemsSource(rows.nativeHandle());
    app.setRoot(grid);
    open(app, dpi);
    const auto [row_count, column_count] = grid.accessibleGridSize();
    CHECK(row_count == 10000 && column_count == 6);
    const auto first = rows.item(0).first, last = rows.item(9999).first;
    ui_rect header{}, hidden{};
    CHECK(grid.accessibleColumnHeader(0, &header) == "编号" && header.width == int(90 * dpi / 96));
    CHECK(grid.accessibleColumnHeader(1, &hidden) == "Hidden" && !hidden.width);
    auto cell = grid.accessibleCellInfo(0, 0);
    CHECK(cell.visible && cell.frozen && !cell.editing && cell.identity == first);
    CHECK(cell.bounds.y >= header.y + header.height && cell.bounds.width > 0);
    CHECK(grid.accessibleCell(0, 0) == "Code 0");
    auto view = accessible_grid::viewport(*handle);
    CHECK(!view.first_row && view.row_count && view.row_count < 20 && view.frozen_count == 1);
    const auto realized = grid.childCount(UI_VISUAL_TREE);
    const auto calls = provider.calls;
    CHECK(!grid.accessibleCellInfo(9999, 5).visible && provider.calls == calls);
    grid.selectCell(last, 5);
    CHECK(grid.accessibleCell(9999, 5, &cell) == "Total 9999");
    CHECK(cell.identity == last && !cell.visible && !cell.bounds.width && cell.selected && !cell.frozen);
    CHECK(provider.calls == calls + 2 && provider.guarded);
    CHECK(grid.childCount(UI_VISUAL_TREE) == realized && realized < 20 && !grid.realizedItem(last, 5));
    CHECK(grid.accessibleCell(9999, 1).empty() && provider.calls == calls + 2);
    CHECK(ui_data_grid_scroll_cell_into_view(handle, 0, 1) == UI_ERROR_INVALID_ARGUMENT);
    CHECK(ui_data_grid_scroll_cell_into_view(handle, row_count, 0) == UI_ERROR_INVALID_ARGUMENT);
    CHECK(ui_data_grid_accessible_cell(handle, 0, 6, nullptr, nullptr, &cell) == UI_ERROR_INVALID_ARGUMENT);
    CHECK(ui_data_grid_accessible_cell(handle, 0, 0, nullptr, nullptr, nullptr) == UI_ERROR_INVALID_ARGUMENT);
    size_t size = 1;
    char byte = '!';
    CHECK(ui_data_grid_accessible_header(handle, 0, &byte, &size, nullptr) == UI_ERROR_BUFFER_TOO_SMALL);
    CHECK(size == sizeof("编号") && byte == '!');
    ui_result wrong_thread = UI_OK;
    std::thread worker([&] { wrong_thread = ui_data_grid_accessible_cell(handle, 0, 0, nullptr, nullptr, &cell); });
    worker.join();
    CHECK(wrong_thread == UI_ERROR_WRONG_THREAD);

    grid.scrollTo(39, 0);
    app.poll(0);
    ui_rect partial{};
    CHECK(grid.accessibleColumnHeader(2, &partial) == "Name");
    CHECK(partial.x == header.x + header.width && partial.width < int(160 * dpi / 96));
    CHECK(grid.accessibleCellInfo(0, 2).bounds.x >= partial.x);
    grid.scrollCellIntoView(9999, 5);
    app.poll(0);
    CHECK(grid.revealStatus() == UI_REVEAL_COMPLETED);
    view = accessible_grid::viewport(*handle);
    CHECK(view.first_row + view.row_count == row_count && view.first_column + view.column_count == column_count);
    CHECK(grid.accessibleCell(9999, 5, &cell) == "Total 9999" && cell.selected && cell.visible);
    CHECK(cell.bounds.x >= header.x + header.width && !grid.accessibleCellInfo(0, 0).visible);
    const auto left = grid.scrollMetrics().left;
    CHECK(left > 0);
    grid.scrollCellIntoView(0, 0);
    app.poll(0);
    CHECK(grid.scrollMetrics().left == left && grid.accessibleCellInfo(0, 0).visible);
    CHECK(!grid.accessibleCellInfo(0, 0).selected && grid.accessibleCellInfo(9999, 5).selected);
}

static void ordered_view()
{
    App app(UI_SOFTWARE, true);
    PropertyModel a(app), b(app), c(app), rows(app), view(app);
    a.property("Rank", [] { return 7; });
    b.property("Rank", [] { return 1; });
    c.property("Rank", [] { return 20; });
    rows.enableTextCollection();
    const char* labels[] = {"keep A", "discard", "keep C"};
    ui_model* models[] = {a.nativeHandle(), b.nativeHandle(), c.nativeHandle()};
    rows.spliceModels(0, 0, labels, models);
    view.setCollectionView(rows, UI_COLLECTION_SOURCE_ORDER, "keep");
    auto grid = app.createNode(UI_DATA_GRID);
    const ui_data_grid_column column{"Rank", "Rank", 128, 0};
    grid.setGridColumns(&column, 1);
    grid.setItemsSource(view.nativeHandle());
    app.setRoot(grid);
    open(app, 96);
    const auto first = rows.item(0).first, last = rows.item(2).first;
    grid.setSelectedItems({first});
    CHECK(grid.accessibleGridSize().first == 2 && grid.accessibleCell(0, 0) == "7");
    grid.sortColumn(0, true);
    // A pending layout must not cause the old container to leak its label.
    ui_grid_accessible_cell info{};
    CHECK(grid.accessibleCell(0, 0, &info) == "20" && info.identity == last && !info.selected);
    CHECK(grid.accessibleCell(1, 0, &info) == "7" && info.identity == first && info.selected);
    app.poll(0);
    CHECK(grid.accessibleCell(0, 0, &info) == "20" && info.identity == last && info.visible);
    view.setCollectionView(rows, UI_COLLECTION_SOURCE_ORDER, "discard");
    app.poll(0);
    CHECK(grid.accessibleGridSize().first == 1 && grid.accessibleCell(0, 0) == "1");
}

static void editors()
{
    App app(UI_SOFTWARE, true);
    int quantity = 7;
    PropertyModel item(app), rows(app);
    item.property("Quantity", [&] { return quantity; }, [&](int value) { quantity = value; });
    item.property("Secret", [] { return std::string("never expose"); });
    rows.enableTextCollection();
    std::vector<const char*> labels(128, "row");
    std::vector<ui_model*> models(labels.size(), item.nativeHandle());
    rows.spliceModels(0, 0, labels, models);
    app.loadFleck(R"(<Window xmlns="urn:sunfleck:v1"><DataGrid Id="grid" Height="180">
      <DataGrid.RowTemplate><Grid><Border/><DataGridCellsPresenter/></Grid></DataGrid.RowTemplate>
      <DataGrid.Columns>
        <DataGridTemplateColumn Header="Quantity" Binding="{Binding Quantity}" Width="130">
          <DataGridTemplateColumn.CellTemplate><DataTemplate>
            <TextBlock Text="{Binding Quantity}"/>
          </DataTemplate></DataGridTemplateColumn.CellTemplate>
          <DataGridTemplateColumn.CellEditingTemplate><DataTemplate>
            <Border><TextBox Text="{Binding Quantity, Mode=TwoWay, UpdateSourceTrigger=Explicit}"/></Border>
          </DataTemplate></DataGridTemplateColumn.CellEditingTemplate>
        </DataGridTemplateColumn>
        <DataGridTemplateColumn Header="Secret" Binding="{Binding Secret}" Width="120">
          <DataGridTemplateColumn.CellTemplate><DataTemplate>
            <PasswordBox Text="sensitive"/>
          </DataTemplate></DataGridTemplateColumn.CellTemplate>
        </DataGridTemplateColumn>
      </DataGrid.Columns>
    </DataGrid></Window>)");
    auto grid = app.findFleckNode("grid");
    grid.setItemsSource(rows.nativeHandle());
    open(app, 96);
    CHECK(grid.accessibleCell(0, 0) == "7" && grid.accessibleCell(127, 0) == "7");
    CHECK(grid.accessibleCell(0, 1).empty() && grid.accessibleCell(127, 1).empty());
    auto row = grid.child(UI_VISUAL_TREE, 0);
    auto editor = row.beginCellEdit(0);
    app.poll(0);
    uint32_t r = UINT32_MAX, c = UINT32_MAX;
    CHECK(accessible_grid::locate(*grid.nativeHandle(), editor.nativeHandle(), r, c) && r == 0 && c == 0);
    CHECK(editor.hasFocus() && grid.accessibleCellInfo(0, 0).editing);
    ui_host_text_state state{};
    state.struct_size = sizeof(state);
    state.version = 1;
    OK(ui_host_text_read(app.nativeHandle(), &state));
    OK(ui_host_text_update(app.nativeHandle(), state.session, state.revision, "15", 2, 2, 2, 0));
    CHECK(grid.accessibleCell(0, 0) == "15" && quantity == 7);
    editor.finishCellEdit(false);
    app.poll(0);
    CHECK(!grid.accessibleCellInfo(0, 0).editing && grid.accessibleCell(0, 0) == "7");
}

int main() try {
    virtual_cells(96);
    virtual_cells(144);
    ordered_view();
    editors();
    return 0;
} catch (const std::exception& error) {
    std::fprintf(stderr, "Accessible DataGrid: %s\n", error.what());
    return 1;
}
