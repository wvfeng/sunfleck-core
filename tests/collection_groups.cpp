#include <sunfleck/fleck_page.hpp>
#include "../src/ui_tree.h"
#include <cstdio>
#include <stdexcept>

using namespace sunfleck;
#define CHECK(expr) do { if (!(expr)) throw std::runtime_error(std::to_string(__LINE__) + ": " #expr); } while (false)

static void native_paths()
{
    App app(UI_SOFTWARE,true);
    PropertyModel a(app), b(app), c(app), rows(app), view(app);
    std::string region = "B";
    a.property("Region",[&] { return region; });
    b.property("Region",[] { return std::string("A"); });
    c.property("Region",[] { return std::string("A"); });
    a.property("Kind",[] { return std::string("X"); });
    b.property("Kind",[] { return std::string("Y"); });
    c.property("Kind",[] { return std::string("X"); });
    rows.enableTextCollection();
    const char* labels[] = {"duplicate","duplicate","duplicate","duplicate"};
    ui_model* models[] = {a.nativeHandle(),b.nativeHandle(),c.nativeHandle(),a.nativeHandle()};
    rows.spliceModels(0,0,labels,models);
    view.setCollectionView(rows);
    const auto duplicate = rows.item(3).first;
    CHECK(view.moveCurrentToIdentity(duplicate));
    view.setGroupPaths({"Region","Kind"});
    CHECK(view.groupCount() == 5 && view.group(0).key == "A" && view.group(0).count == 2);
    CHECK(view.groupRange(1).level == 1 && view.group(1).key == "X" && view.group(2).key == "Y");
    CHECK(view.group(3).first == 2 && view.group(4).count == 2 && view.item(0) == rows.item(2));
    CHECK(view.currentPosition() == 3 && view.item(3).first == duplicate);
    const char* invalid[] = {"Missing"};
    CHECK(ui_collection_set_group_paths(view.nativeHandle(),invalid,1) == UI_ERROR_INVALID_ARGUMENT);
    CHECK(view.groupCount() == 5 && view.currentPosition() == 3);
    region = "A";
    a.notify("Region");
    CHECK(view.groupCount() == 3 && view.group(1).count == 3 && view.group(2).first == 3);
    CHECK(view.currentPosition() == 2 && view.item(2).first == duplicate);
    view.setGroupPaths({});
    CHECK(!view.groupCount() && view.currentPosition() == 3);
    view.setGroupByLabel(true);
    CHECK(view.groupCount() == 1 && view.group(0).count == 4);
}

static void virtual_headers()
{
    App app(UI_SOFTWARE,true);
    PropertyModel rows(app);
    rows.enableTextCollection();
    std::vector<const char*> labels(2000,"data");
    rows.spliceItems(0,0,labels);
    std::vector<ui_collection_group_range> groups;
    for (uint32_t i=0; i<labels.size(); i+=20) {
        groups.push_back({"Area",i,20,0});
        groups.push_back({"First",i,10,1});
        groups.push_back({"Last",i+10,10,1});
    }
    auto list = app.createNode(UI_LIST_VIEW);
    list.setItemsSource(rows.nativeHandle());
    app.setRoot(list);
    app.openWindow();
    CHECK(ui_host_resize(app.nativeHandle(),520,300,120) == UI_OK);
    app.poll(0);
    const auto id = rows.item(0).first;
    const auto baseline = list.realizedItem(id)->nativeHandle()->bounds.top;
    const auto extent = list.scrollMetrics().extent_height;
    CHECK(ui_collection_set_group_ranges(rows.nativeHandle(),groups.data(),uint32_t(groups.size())) == UI_OK);
    const ui_collection_group_range invalid[] = {{"Area",0,2000,0},{"Partial",0,1,1}};
    CHECK(ui_collection_set_group_ranges(rows.nativeHandle(),invalid,2) == UI_ERROR_INVALID_ARGUMENT);
    app.poll(0);
    CHECK(rows.groupCount() == groups.size() && rows.itemCount() == 2000);
    const auto bounds = list.realizedItem(id)->nativeHandle()->bounds;
    CHECK(bounds.top >= baseline+2*(bounds.bottom-bounds.top)-2 && list.scrollMetrics().extent_height > extent);
    const auto end = rows.item(1999).first;
    list.revealItem(end);
    app.poll(0);
    CHECK(list.revealStatus() == UI_REVEAL_COMPLETED && list.realizedItem(end));
    CHECK(list.childCount(UI_VISUAL_TREE) < 32 && !list.realizedItem(id));
    const auto last = list.realizedItem(end)->nativeHandle()->visible;
    CHECK(last.bottom > last.top && last.bottom <= 300);
}

struct Product : ObservableObject {
    std::string region, kind;
    int rank;
    Product(std::string area, std::string type, int value) : region(std::move(area)), kind(std::move(type)), rank(value) {}
    void setRank(int next) { setProperty(rank,next,"rank"); }
    void setKind(std::string next) { setProperty(kind,std::move(next),"kind"); }
};

static void typed_projection()
{
    App app(UI_SOFTWARE,true);
    ObservableCollection<Product> source;
    source.emplaceBack("row","B","X",2);
    source.emplaceBack("row","A","Y",1);
    source.emplaceBack("row","A","X",3);
    CollectionView<Product> view(source);
    view.setGroupLevels({[](const auto& row) { return row.region; },[](const auto& row) { return row.kind; }});
    view.setFilter([](const Product& row) { return row.rank >= 0; });
    view.setSort([](const Product& a,const Product& b) { return a.rank < b.rank; });
    auto bound = view.bind(app,[](App& owner,Product& product) {
        return std::make_unique<FleckPage<Product>>(owner,product);
    });
    CHECK(view.groups().size() == 2 && view.groups()[0].children.size() == 2 && bound->groupCount() == 5);
    auto selected = bound->item(0);
    CHECK(view.moveCurrentToFirst());
    source[1].setKind("X");
    CHECK(view.groups()[0].children.size() == 1 && bound->groupRange(1).count == 2);
    CHECK(bound->item(1) == selected && view.currentItem() == &source[2]);
    source[1].setRank(-1);
    CHECK(view.size() == 2 && bound->item(0) == selected && view.groups()[1].children[0].first == 1);
    source[1].setRank(6);
    CHECK(view.size() == 3 && bound->item(0) == selected && view.groups()[1].children[0].first == 2);
    source[0].setKind("Z");
    CHECK(bound->groupRange(3).key == "Z" && view.currentItem() == &source[2]);
    view.setGroupLevels({});
    CHECK(view.groups().empty() && !bound->groupCount());
}

static void nested_notifications()
{
    ObservableCollection<Product> source;
    for (int i=0; i<2048; ++i) source.emplaceBack("row","A","X",i);
    CollectionView<Product> view(source);
    int filters = 0, keys = 0, comparisons = 0;
    view.deferRefresh([&] {
        view.setFilter([&](const auto& row) { ++filters; return row.rank >= 0; });
        view.setSort([&](const auto& a,const auto& b) { ++comparisons; return a.rank < b.rank; });
        view.setGroupLevels({[&](const auto& row) { ++keys; return row.region; },
                             [&](const auto& row) { ++keys; return row.kind; }});
    });
    filters = keys = comparisons = 0;
    source[0].setRank(3000);
    CHECK(filters == 1 && keys == 2 && comparisons < 32 && &view[2047] == &source[0]);
    CHECK(view.moveCurrentToLast());
    int events = 0;
    auto changes = view.subscribeCollectionChanged([&](const auto&) {
        if (++events == 1) source[1].setKind("Z");
    });
    source[0].setRank(0);
    CHECK(events == 2 && &view[0] == &source[0] && &view[2047] == &source[1]);
    CHECK(view.currentItem() == &source[0] && view.currentPosition() == 0);
    CHECK(view.groups()[0].children.size() == 2 && view.groups()[0].children[1].first == 2047);
    bool edited = false;
    auto currency = view.subscribeCurrentChanged([&] {
        if (!std::exchange(edited,true)) source[1].setKind("X");
    });
    CHECK(view.moveCurrentToLast());
    CHECK(edited && view.currentItem() == &source[1] && view.currentPosition() == 1);
    CHECK(view.groups()[0].children.size() == 1 && view.groups()[0].children[0].count == 2048);
}

int main() try {
    native_paths();
    virtual_headers();
    typed_projection();
    nested_notifications();
    return 0;
} catch (const std::exception& error) {
    std::fprintf(stderr,"Collection groups: %s\n",error.what());
    return 1;
}
