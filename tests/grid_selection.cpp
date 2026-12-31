#include <sunfleck/property_model.hpp>
#include "../src/fleck.h"
#include <cmath>
#include <cstdio>
#include <stdexcept>

using namespace sunfleck;
#define CHECK(expr) do { if (!(expr)) throw std::runtime_error(std::to_string(__LINE__) + ": " #expr); } while (false)
#define OK(expr) CHECK((expr) == UI_OK)

static void markup()
{
    fleck::Page page;
    ui_fleck_diagnostic diagnostic{};
    CHECK(!fleck::parse("<Window xmlns='urn:sunfleck:v1'><DataGrid SelectionUnit='Wrong'/></Window>",page,diagnostic));
    CHECK(fleck::parse("<Window xmlns='urn:sunfleck:v1'><DataGrid Id='g' SelectionUnit='Cell'/></Window>",page,diagnostic));
    App app(UI_SOFTWARE,true);
    const auto bytes = fleck::compile_resource(page);
    OK(ui_app_load_fleck_resource(app.nativeHandle(),bytes.data(),bytes.size(),&diagnostic));
    CHECK(app.findFleckNode("g").gridSelectionUnit() == UI_GRID_SELECTION_CELL);
}

static void selection(uint32_t frozen)
{
    App app(UI_SOFTWARE,true);
    PropertyModel source(app), view(app), ordinary(app), special(app);
    ordinary.property("Value",[] { return 7; });
    special.property("Value",[] { return 1; });
    source.enableTextCollection();
    std::vector<const char*> labels(500,"other");
    std::vector<ui_model*> models(labels.size(),ordinary.nativeHandle());
    labels[1] = "match";
    models[1] = special.nativeHandle();
    source.spliceModels(0,0,labels,models);
    view.setCollectionView(source);
    auto id = [&](uint32_t index) { return source.item(index).first; };
    auto grid = app.createNode(UI_DATA_GRID);
    constexpr uint32_t count = 24;
    std::vector<ui_data_grid_column> columns(count,{"Value","Value",80,0});
    grid.setGridColumns(columns.data(),count);
    grid.setFrozenColumnCount(frozen);
    grid.setItemsSource(view.nativeHandle());
    app.setRoot(grid);
    app.openWindow();
    auto* host = app.nativeHandle();
    OK(ui_host_resize(host,500,320,120));
    OK(ui_host_focus(host,1));
    app.poll(0);
    CHECK(grid.gridSelectionUnit() == UI_GRID_SELECTION_ROW);
    CHECK(ui_data_grid_select_cell(grid.nativeHandle(),id(0),0,0) == UI_ERROR_INVALID_STATE);
    grid.setSelectedItems({id(1)});
    grid.setGridSelectionUnit(UI_GRID_SELECTION_CELL);
    unsigned changes = 0;
    grid.onGridChanged([](void* context,ui_node*,ui_grid_change change,uint32_t,double,uint32_t) {
        if (change == UI_GRID_CELL_SELECTION_CHANGED) ++*static_cast<unsigned*>(context);
    }, &changes);
    app.poll(0);
    auto point = [&](uint32_t row, uint32_t column) {
        auto cell = grid.realizedItem(id(row),column);
        CHECK(cell);
        auto p = cell->toWindow({34,12});
        return std::pair{int(std::lround(p.x*1.25)),int(std::lround(p.y*1.25))};
    };
    auto pointer = [&](ui_pointer_action action, uint32_t row, uint32_t column) {
        const auto [x,y] = point(row,column);
        OK(ui_host_pointer(host,action,x,y));
    };
    auto pixel = [&](uint32_t row, uint32_t column) {
        const auto [x,y] = point(row,column);
        uint32_t w = 0, h = 0;
        const auto* pixels = ui_host_pixels(host,&w,&h);
        CHECK(pixels && uint32_t(x) < w && uint32_t(y) < h);
        auto* p = pixels + (size_t(y)*w+x)*4;
        return uint32_t(p[0])<<16 | uint32_t(p[1])<<8 | p[2];
    };
    const auto normal = pixel(1,1);
    pointer(UI_POINTER_DOWN,0,0);
    pointer(UI_POINTER_MOVE,2,2);
    pointer(UI_POINTER_UP,2,2);
    app.poll(0);
    CHECK(changes == 2 && pixel(1,1) != normal);
    CHECK(grid.cellSelection().anchor_identity == id(0) && grid.cellSelection().active_identity == id(2));
    CHECK(grid.isCellSelected(id(1),1) && !grid.isCellSelected(id(1),3) && !grid.isCellSelected(id(3),1));
    CHECK(grid.selectedItems() == std::vector<uint64_t>{id(1)});
    uint32_t capacity = 1;
    uint64_t single = 0;
    CHECK(ui_data_grid_selected_cell_rows(grid.nativeHandle(),&single,&capacity) == UI_ERROR_INVALID_ARGUMENT);
    CHECK(capacity == 3 && !single);
    CHECK(ui_data_grid_select_cell(grid.nativeHandle(),id(0),count,0) == UI_ERROR_INVALID_ARGUMENT);
    CHECK(ui_data_grid_select_cell(grid.nativeHandle(),UINT64_MAX,0,1) == UI_ERROR_INVALID_ARGUMENT);
    CHECK(changes == 2 && grid.selectedCellRows().size() == 3);

    auto key = [&](unsigned code, unsigned modifiers) {
        uint32_t handled = 0;
        OK(ui_host_key_down(host,code,modifiers,0,&handled));
        CHECK(handled);
        app.poll(0);
    };
    grid.setColumnSize(1,"0");
    app.poll(0);
    key(UI_KEY_LEFT,UI_KEY_SHIFT);
    CHECK(grid.cellSelection().active_column == 0 && !grid.isCellSelected(id(0),2));
    key(UI_KEY_END,UI_KEY_SHIFT);
    for (int i = 0; i < 4; ++i) key(UI_KEY_PAGE_DOWN,UI_KEY_SHIFT);
    const auto active = grid.cellSelection();
    CHECK(active.active_column == count-1 && active.anchor_identity == id(0));
    CHECK(grid.scrollMetrics().left > 0 && grid.scrollMetrics().top > 0);
    CHECK(!grid.realizedItem(id(0)) && grid.realizedItem(active.active_identity,count-1));
    CHECK(grid.isCellSelected(id(0),count-1) && grid.isCellSelected(active.active_identity,0));
    key(UI_KEY_UP,0);
    CHECK(grid.selectedCellRows().size() == 1 && grid.cellSelection().active_identity != active.active_identity);

    // Recycle both rows and columns while a pointer gesture is still active.
    grid.revealItem(id(0),0);
    app.poll(0);
    pointer(UI_POINTER_DOWN,0,0);
    grid.revealItem(id(420),20);
    app.poll(0);
    pointer(UI_POINTER_MOVE,420,20);
    pointer(UI_POINTER_UP,420,20);
    CHECK(grid.selectedCellRows().size() == 421 && grid.isCellSelected(id(220),13));
    CHECK(grid.childCount(UI_VISUAL_TREE) < 32);

    grid.selectCell(id(2),2);
    grid.selectCell(id(0),0,true);
    const auto selected = grid.selectedCellRows();
    grid.sortColumn(0);
    grid.revealItem(id(1),0);
    app.poll(0);
    CHECK(grid.child(UI_VISUAL_TREE,0).itemIdentity() == id(1));
    CHECK(grid.selectedCellRows() == selected && !grid.isCellSelected(id(3),0));
    view.setCollectionView(source,UI_COLLECTION_SOURCE_ORDER,"match");
    app.poll(0);
    CHECK(grid.selectedCellRows() == selected && grid.isCellSelected(id(0),2));
    view.setCollectionView(source);
    app.poll(0);
    CHECK(grid.selectedCellRows() == selected);
    const auto removed = id(0);
    source.spliceItems(0,1,{});
    app.poll(0);
    CHECK(!grid.isCellSelected(removed,0) && grid.selectedCellRows().size() == 2);
    CHECK(grid.cellSelection().active_identity != removed);
    grid.clearCellSelection();
    const auto cleared = changes;
    grid.clearCellSelection();
    CHECK(changes == cleared && !grid.cellSelection().active_identity && grid.selectedCellRows().empty());
    grid.setSelectedItems({id(1)});
    grid.selectCell(id(0),0);
    grid.setGridSelectionUnit(UI_GRID_SELECTION_ROW);
    CHECK(grid.selectedCellRows().empty() && grid.isRowSelected(id(1)));
    // Identities are local to the backing collection. Equal IDs from another
    // source do not refer to the same row.
    PropertyModel alternate(app);
    alternate.enableTextCollection();
    alternate.spliceModels(0,0,labels,models);
    grid.setGridSelectionUnit(UI_GRID_SELECTION_CELL);
    grid.selectCell(id(1),0);
    view.setCollectionView(alternate);
    app.poll(0);
    CHECK(grid.selectedCellRows().empty());
    grid.onGridChanged(nullptr);
}

int main() try {
    markup();
    selection(0);
    selection(1);
    return 0;
} catch (const std::exception& error) {
    std::fprintf(stderr,"Grid selection: %s\n",error.what());
    return 1;
}
