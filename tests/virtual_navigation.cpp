#include <sunfleck/property_model.hpp>
#include <cmath>
#include <cstdio>
#include <stdexcept>
#include <vector>

using namespace sunfleck;

#define CHECK(expr) do { if (!(expr)) throw std::runtime_error(std::to_string(__LINE__) + ": " #expr); } while (false)
#define OK(expr) CHECK((expr) == UI_OK)

struct Changes {
    int count = 0;
    uint32_t flags = 0;
    ui_scroll_metrics last{};
    static void changed(void* context, ui_node*, uint32_t flags, const ui_scroll_metrics* metrics)
    {
        auto& self = *static_cast<Changes*>(context);
        ++self.count;
        self.flags = flags;
        self.last = *metrics;
    }
};

static void open(App& app)
{
    app.openWindow();
    OK(ui_host_resize(app.nativeHandle(), 500, 280, 120));
    OK(ui_host_focus(app.nativeHandle(), 1));
    app.poll(0);
}

static void list_navigation()
{
    App app(UI_SOFTWARE, true);
    PropertyModel rows(app), view(app), alternate(app);
    rows.enableTextCollection();
    std::vector<const char*> labels(10000,"other");
    labels[9000] = "target";
    rows.spliceItems(0,0,labels);
    view.setCollectionView(rows);
    const auto id = view.item(9000).first;
    auto list = app.createNode(UI_LIST_VIEW);
    list.setItemsSource(view.nativeHandle());
    app.setRoot(list);
    Changes changes;
    list.onScrollChanged(Changes::changed,&changes);
    open(app);
    CHECK((changes.flags & UI_SCROLL_VIEWPORT_CHANGED) && (changes.flags & UI_SCROLL_EXTENT_CHANGED));
    CHECK(changes.last.max_top > 100000 && !list.realizedItem(id));
    CHECK(list.revealStatus() == UI_REVEAL_NONE);
    list.revealItem(view.item(10).first);
    list.revealItem(id,UINT32_MAX,UI_REVEAL_FOCUS);
    CHECK(list.revealStatus() == UI_REVEAL_PENDING);
    rows.moveItems(9000,1,7000);
    app.poll(0);
    CHECK(list.revealStatus() == UI_REVEAL_COMPLETED);
    CHECK(list.realizedItem(id) && list.realizedItem(id)->hasFocus());
    CHECK(list.realizedItem(id)->itemIdentity() == id);
    CHECK(list.childCount(UI_VISUAL_TREE) < 32);
    CHECK((changes.flags & UI_SCROLL_PROGRAMMATIC) && !(changes.flags & UI_SCROLL_USER));
    CHECK(changes.last.top == list.scrollMetrics().top && changes.last.top > 100000);
    const auto previous = changes.count;
    app.poll(0);
    CHECK(previous == changes.count);
    list.scrollTo(0,80);
    app.poll(0);
    CHECK(changes.last.top == 80 && (changes.flags & UI_SCROLL_PROGRAMMATIC));
    OK(ui_host_scroll(app.nativeHandle(),100,100,50));
    app.poll(0);
    CHECK(changes.last.top == 120 && (changes.flags & UI_SCROLL_USER) && !(changes.flags & UI_SCROLL_PROGRAMMATIC));
    const auto viewport = changes.last.viewport_height;
    OK(ui_host_resize(app.nativeHandle(),500,400,120));
    app.poll(0);
    CHECK(changes.last.viewport_height > viewport && (changes.flags & UI_SCROLL_VIEWPORT_CHANGED));
    list.revealItem(id,UINT32_MAX,UI_REVEAL_FOCUS);
    view.setCollectionView(rows, UI_COLLECTION_SOURCE_ORDER, "other");
    app.poll(0);
    CHECK(list.revealStatus() == UI_REVEAL_UNAVAILABLE && !list.realizedItem(id));
    CHECK((changes.flags & UI_SCROLL_EXTENT_CHANGED) && !(changes.flags & UI_SCROLL_USER));
    view.setCollectionView(rows);
    list.revealItem(id,UINT32_MAX,UI_REVEAL_FOCUS);
    rows.spliceItems(7000,1,{});
    app.poll(0);
    CHECK(list.revealStatus() == UI_REVEAL_UNAVAILABLE && !list.realizedItem(id));
    alternate.enableTextCollection();
    alternate.spliceItems(0,0,labels);
    list.revealItem(view.item(0).first,UINT32_MAX,UI_REVEAL_FOCUS);
    view.setCollectionView(alternate);
    app.poll(0);
    CHECK(list.revealStatus() == UI_REVEAL_UNAVAILABLE);
    list.revealItem(view.item(0).first,UINT32_MAX,UI_REVEAL_FOCUS);
    list.setItemsSource(rows.nativeHandle());
    app.poll(0);
    CHECK(list.revealStatus() == UI_REVEAL_UNAVAILABLE);
    list.onScrollChanged(nullptr);
    const auto count = changes.count;
    list.scrollTo(0,0);
    app.poll(0);
    CHECK(changes.count == count);
    CHECK(ui_node_reveal_item(list.nativeHandle(),1,0,UI_REVEAL_ONLY) == UI_ERROR_INVALID_ARGUMENT);
}

static void grid_navigation()
{
    App app(UI_SOFTWARE, true);
    PropertyModel rows(app), ordinary(app), special(app);
    int first = 1, other = 9;
    ordinary.property("Value",[&] { return other; },[&](int value) { other = value; });
    special.property("Value",[&] { return first; },[&](int value) { first = value; });
    rows.enableTextCollection();
    std::vector<const char*> labels(1000,"row");
    std::vector<ui_model*> models(labels.size(),ordinary.nativeHandle());
    models[950] = special.nativeHandle();
    rows.spliceModels(0,0,labels,models);
    const auto id = rows.item(950).first;
    auto grid = app.createNode(UI_DATA_GRID);
    std::vector<ui_data_grid_column> columns(60,{"Value","Value",105,1});
    grid.setGridColumns(columns.data(),static_cast<uint32_t>(columns.size()));
    grid.setColumnSize(57,"Auto");
    grid.setItemsSource(rows.nativeHandle());
    app.setRoot(grid);
    open(app);
    CHECK(!grid.realizedItem(id,57));
    grid.revealItem(id,57,UI_REVEAL_EDIT);
    app.poll(0);
    CHECK(grid.revealStatus() == UI_REVEAL_COMPLETED);
    CHECK(grid.realizedItem(id,57) && grid.realizedItem(id,57)->hasFocus());
    CHECK(grid.realizedItem(id,57)->text() == "1" && !grid.realizedItem(id,0));
    CHECK(grid.scrollMetrics().left > 5000 && grid.scrollMetrics().top > 1000);
    CHECK(grid.childCount(UI_VISUAL_TREE) < 32);
    CHECK(grid.realizedItem(id)->child(UI_VISUAL_TREE,0).childCount(UI_VISUAL_TREE) < 12);
    grid.revealItem(id,2,UI_REVEAL_FOCUS);
    grid.sortColumn(0);
    app.poll(0);
    CHECK(grid.revealStatus() == UI_REVEAL_COMPLETED);
    CHECK(grid.realizedItem(id,2) && grid.realizedItem(id,2)->hasFocus());
    CHECK(grid.scrollMetrics().top == 0 && grid.scrollMetrics().left < 300);
    grid.revealItem(id,2,UI_REVEAL_FOCUS);
    grid.setColumnSize(2,"0");
    app.poll(0);
    CHECK(grid.revealStatus() == UI_REVEAL_UNAVAILABLE && !grid.realizedItem(id,2));
    grid.setItemsSource(nullptr);
    app.poll(0);
    CHECK(grid.scrollMetrics().left == 0 && grid.scrollMetrics().max_left == 0);
}

static void template_navigation()
{
    App app(UI_SOFTWARE,true);
    PropertyModel row(app), rows(app);
    int value = 42;
    row.property("Quantity",[&] { return value; },[&](int next) { value = next; });
    rows.enableTextCollection();
    std::vector<const char*> labels(100,"row");
    std::vector<ui_model*> contexts(100,row.nativeHandle());
    rows.spliceModels(0,0,labels,contexts);
    app.loadFleck(R"(<Window xmlns="urn:sunfleck:v1"><DataGrid Id="grid" Height="180">
      <DataGrid.Columns>
        <DataGridTemplateColumn Header="Quantity" Binding="{Binding Quantity}">
          <DataGridTemplateColumn.CellTemplate>
            <DataTemplate><TextBlock Text="{Binding Quantity}"/></DataTemplate>
          </DataGridTemplateColumn.CellTemplate>
          <DataGridTemplateColumn.CellEditingTemplate>
            <DataTemplate><Border><TextBox Text="{Binding Quantity, Mode=TwoWay}"/></Border></DataTemplate>
          </DataGridTemplateColumn.CellEditingTemplate>
        </DataGridTemplateColumn>
      </DataGrid.Columns>
    </DataGrid></Window>)");
    auto grid = app.findFleckNode("grid");
    grid.setItemsSource(rows.nativeHandle());
    open(app);
    const auto target = rows.item(99).first;
    grid.revealItem(target,0,UI_REVEAL_FOCUS);
    app.poll(0);
    CHECK(grid.revealStatus() == UI_REVEAL_NOT_FOCUSABLE);
    grid.revealItem(target,0,UI_REVEAL_EDIT);
    app.poll(0);
    CHECK(grid.revealStatus() == UI_REVEAL_COMPLETED);
    app.poll(0);
    auto cell = grid.realizedItem(target,0);
    CHECK(cell && cell->child(UI_VISUAL_TREE,0).hasFocus());
    ui_host_text_state text{};
    text.struct_size = sizeof(text);
    text.version = 1;
    OK(ui_host_text_read(app.nativeHandle(),&text));
    CHECK(text.active && std::string(text.text,text.text_size) == "42");
}

static void viewport_changes()
{
    App app(UI_SOFTWARE,true);
    app.loadFleck(R"(<Window xmlns="urn:sunfleck:v1">
        <ScrollView Id="view" Width="100" Height="100" HorizontalScrollBarVisibility="Auto">
            <Canvas Id="canvas" Width="200" Height="400"/>
        </ScrollView>
    </Window>)");
    auto view = app.findFleckNode("view");
    Changes changes;
    view.onScrollChanged(Changes::changed,&changes);
    open(app);
    view.scrollTo(30.25,999);
    app.poll(0);
    CHECK(changes.last.left == 30.25 && changes.last.top == changes.last.max_top);
    CHECK(std::abs(changes.last.extent_height - changes.last.viewport_height - changes.last.max_top) < 0.001);
    const auto before = changes.count;
    app.findFleckNode("canvas").setHeight(180.);
    app.poll(0);
    CHECK(changes.count == before + 1 && changes.last.top == changes.last.max_top);
    CHECK((changes.flags & UI_SCROLL_EXTENT_CHANGED) && (changes.flags & UI_SCROLL_OFFSET_CHANGED));
    CHECK(!(changes.flags & (UI_SCROLL_PROGRAMMATIC | UI_SCROLL_USER)));
}

int main()
{
    try {
        list_navigation();
        grid_navigation();
        template_navigation();
        viewport_changes();
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr,"%s\n",error.what());
        return 1;
    }
}
