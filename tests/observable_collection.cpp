#include "observable_page.hpp"
#include "../src/ui_tree.h"
#include <atomic>
#include <chrono>
#include <cstdio>
#include <thread>

using namespace sunfleck;
using namespace std::chrono_literals;
#define CHECK(test) do { if (!(test)) throw std::runtime_error(#test); } while (false)
namespace Inventory {
class Leaf {
public:
    std::string title;
    ObservableCollection<Leaf> related;
    explicit Leaf(std::string text) : title(std::move(text)) {}
};
class Row {
public:
    ObservableProperty<std::string> name;
    ObservableCollection<Leaf> children;
    std::function<void()> onRemove;
    std::shared_ptr<int> lifetime = std::make_shared<int>(0);
    std::atomic<bool> *started = nullptr, *cancelled = nullptr;
    explicit Row(std::string text) : name(std::move(text)) {}
    void remove() { onRemove(); }
    void run(CancellationToken token) {
        *started = true;
        while (!token.cancelled()) std::this_thread::sleep_for(1ms);
        *cancelled = true;
    }
};
struct Group { ObservableCollection<Leaf> leaves; };
class Page {
public:
    Group* group = nullptr;
    ObservableCollection<Row> rows;
    SelectionCollection<Row> chosen{rows};
    SelectedItem<Row> selected{rows};
    ObservableProperty<std::string> argument{std::string("no")};
    ObservableProperty<bool> enabled{false};
    std::string saved;
    std::shared_ptr<RelayCommand> save = std::make_shared<RelayCommand>([this](const CommandParameter& p) { saved = std::get<std::string>(p); },
                      [this](const CommandParameter& p) { return enabled.value() && p == CommandParameter(std::string("yes")); });
    mvvm::RelayCommand<Row> edit{rows,[this](Row& row) { saved = row.name.value(); }};
    Page() { save->dependsOn(enabled); }
};
}
using namespace Inventory;
static_assert(INotifyCollectionChanged<ObservableCollection<Row>>);

class EditorForm : public ObservableValidator {
public:
    ObservableProperty<std::string> name;
    std::atomic<bool> started = false;
    bool fail = false;
    AsyncRelayCommand run{[this](const CommandParameter& value, CancellationToken token) {
        if (std::get<std::string>(value) != "work") throw std::runtime_error("wrong argument");
        started = true;
        if (fail) throw std::runtime_error("request failed");
        while (!token.cancelled()) std::this_thread::sleep_for(1ms);
        token.throwIfCancelled();
    }};
    EditorForm() {
        addRule("name",name,[](const auto& text) { return text.empty() ? "Required" : ""; });
        run.dependsOn(name);
    }
};

#include "editor_page.hpp"

namespace {
void validate_and_cancel()
{
    EditorForm form;
    App app(UI_SOFTWARE,true);
    try {
        app.loadFleck(R"(<Window xmlns="urn:sunfleck:v1"><DataGrid SelectionMode="Multiple" SelectedItem="{Binding item}"/></Window>)");
        CHECK(false);
    } catch (const Error& error) {
        CHECK(error.result() == UI_ERROR_INVALID_ARGUMENT);
    }
    auto page = generated::editor::load(app,form);
    auto ui = std::this_thread::get_id();
    int transitions = 0;
    auto sub = form.run.subscribePropertyChanged([&](auto path) {
        CHECK(ui == std::this_thread::get_id());
        if (path == "IsRunning") ++transitions;
    });
    auto cancel = app.findFleckNode("cancel");
    CHECK(!cancel.nativeHandle()->is_enabled() && !form.run.IsRunning());
    app.openWindow();
    app.poll(0);
    auto label = app.findFleckNode("name");
    CHECK(label.validation(UI_PROPERTY_TEXT).message == "Required");
    form.name = "valid";
    CHECK(label.validation(UI_PROPERTY_TEXT).status == UI_OK);
    app.activateButton();
    // CanExecuteChanged already removed the running command from hit testing.
    CHECK(ui_app_activate_button(app.nativeHandle()) == UI_OK);
    auto deadline = std::chrono::steady_clock::now()+3s;
    while (!form.started && std::chrono::steady_clock::now() < deadline) app.poll(1);
    CHECK(form.started && !app.findFleckNode("go").nativeHandle()->is_enabled());
    CHECK(form.run.IsRunning() && !form.run.canExecute() && cancel.nativeHandle()->is_enabled());
    CHECK(app.findFleckNode("active").nativeHandle()->is_enabled());
    form.run.CancelCommand.execute();
    while (page->busy() && std::chrono::steady_clock::now() < deadline) app.poll(1);
    CHECK(!page->busy() && !page->takeError() && app.findFleckNode("go").nativeHandle()->is_enabled());
    CHECK(!form.run.IsRunning() && form.run.Error().empty() && !cancel.nativeHandle()->is_enabled());
    form.fail = true;
    app.activateButton();
    while (page->busy() && std::chrono::steady_clock::now() < deadline) app.poll(1);
    CHECK(page->takeError() && form.run.Error() == "request failed");
    CHECK(app.findFleckNode("error").text() == "request failed");
    form.fail = false;
    app.activateButton();
    CHECK(form.run.IsRunning() && form.run.Error().empty() && transitions == 5);
    page.reset();
    CHECK(!form.run.IsRunning() && transitions == 6 && !form.run.CancelCommand.canExecute());
}

void stable_entities()
{
    Page page;
    auto& rows = page.rows;
    std::vector<CollectionChangedEventArgs> events;
    auto subscription = rows.subscribeCollectionChanged([&](const auto& e) { events.push_back(e); });
    auto& a = rows.emplaceBack("a","First");
    a.children.emplaceBack("child","Inner").related.emplaceBack("recursive","Grandchild");
    rows.emplaceBack("b","Second");
    App app(UI_SOFTWARE,true);
    auto bound = generated::inventory::bind(app,page);
    auto alias = generated::inventory::bind(app,page);
    auto model = rows.itemModel(0);
    alias.reset();
    CHECK(a.children[0].related.item(0).second == "recursive");
    const auto id = rows.item(0);
    const auto child = a.children.item(0);
    auto label = app.createNode(UI_TEXT_BLOCK);
    label.setDataContext(model);
    label.setBinding(UI_PROPERTY_TEXT,Binding("name"));
    CHECK(label.text() == "First");
    auto editor = app.createNode(UI_TEXT_BOX);
    editor.setDataContext(model);
    editor.setBinding(UI_PROPERTY_TEXT,Binding("name"));
    for (int i = 0; i < 64; ++i) { rows.emplaceBack(std::to_string(i),"extra"); }
    events.clear();
    rows.move(0,31,2);
    CHECK(&rows[31] == &a && rows.item(31) == id && rows.itemModel(31) == model);
    CHECK(rows[31].children.item(0) == child);
    CHECK(events.size() == 1 && events[0].action == CollectionChangedAction::Move &&
          events[0].oldIndex == 0 && events[0].newIndex == 31 && events[0].newCount == 2);
    a.name = "changed";
    CHECK(label.text() == "changed");
    editor.nativeHandle()->text = L"edited";
    binding_user_changed(*editor.nativeHandle(),UI_PROPERTY_TEXT);
    CHECK(label.text() == "edited" && a.name.value() == "edited" && events.size() == 1);
    rows.move(31,0,2);
    CHECK(rows.item(0) == id);
    auto original = rows.itemModel(0);
    const ui_collection_entry bad[] = {{0,nullptr,nullptr},{0,nullptr,nullptr}};
    CHECK(ui_collection_reconcile(rows.nativeHandle(),bad,2) == UI_ERROR_INVALID_ARGUMENT);
    CHECK(rows.itemModel(0) == original && rows.item(0) == id);
    auto weak = std::weak_ptr<int>(rows[0].lifetime);
    rows.removeAt(0,2);
    CHECK(weak.expired() && rows.size() == 64 && events.back().action == CollectionChangedAction::Remove);
    bound.reset();
    CHECK(rows[0].name.value() == "extra");
    auto rebound = generated::inventory::bind(app,page);
    CHECK(rows.itemCount() == 64 && rows.itemModel(0) != nullptr);
}

void nested_owner()
{
    App app(UI_SOFTWARE,true);
    Page page;
    Group first, second;
    first.leaves.emplaceBack("a","first");
    second.leaves.emplaceBack("b","second");
    page.group = &first;
    auto bound = generated::inventory::bind(app,page);
    auto list = app.createNode(UI_ITEMS_CONTROL);
    list.setDataContext(bound->properties().nativeHandle());
    list.setBinding(UI_PROPERTY_ITEMS_SOURCE,Binding("group.leaves"));
    CHECK(list.nativeHandle()->items_source == first.leaves.nativeHandle());
    page.group = &second;
    bound->notifyPropertyChanged("group.leaves");
    CHECK(list.nativeHandle()->items_source == second.leaves.nativeHandle());
    first.leaves.clear();
    CHECK(second.leaves.item(0).second == "b");
    page.group = nullptr;
    bound->notifyPropertyChanged("group.leaves");
    CHECK(!list.nativeHandle()->items_source);
}

struct Item {
    std::string name;
    int number;
    bool operator==(const Item&) const = default;
};
struct Record { std::string key; Item value; };

void selection()
{
    App app(UI_SOFTWARE,true);
    Page page;
    page.rows.emplaceBack("a","first");
    page.rows.emplaceBack("b","second");
    page.chosen.select(0);
    auto bound = generated::inventory::load(app,page);
    auto grid = app.findFleckNode("grid");
    app.openWindow();
    app.poll(0);
    const auto a = page.rows.item(0).first, b = page.rows.item(1).first;
    auto single = app.findFleckNode("single");
    auto save = app.findFleckNode("save");
    CHECK(!save.nativeHandle()->is_enabled());
    page.argument = std::string("yes");
    CHECK(!save.nativeHandle()->is_enabled());
    page.enabled = true;
    CHECK(save.nativeHandle()->is_enabled());
    app.poll(0);
    app.activateButton();
    CHECK(page.saved == "yes");
    page.argument = std::string("no");
    CHECK(!save.nativeHandle()->is_enabled());
    auto old = std::move(page.save);
    bound->notifyPropertyChanged("save");
    CHECK(!save.nativeHandle()->is_enabled());
    page.save = std::make_shared<RelayCommand>([&]{ page.saved = "new"; });
    bound->notifyPropertyChanged("save");
    old->notifyCanExecuteChanged();
    app.poll(0);
    app.activateButton();
    CHECK(page.saved == "new");
    auto edit = app.findFleckNode("edit");
    CHECK(single.selectedItems().empty() && !edit.nativeHandle()->is_enabled());
    page.selected.select(0);
    app.poll(0);
    CHECK(single.selectedItems() == std::vector<uint64_t>{a});
    CHECK(edit.nativeHandle()->is_enabled());
    page.edit.execute(page.rows.itemModel(0));
    CHECK(page.saved == "first");
    CHECK(!page.edit.canExecute(page.chosen.nativeHandle()));
    single.setSelectedItems({b});
    CHECK(page.selected.get() == &page.rows[1]);
    CHECK(grid.selectedItems() == std::vector<uint64_t>{a});
    grid.setSelectedItems({b});
    CHECK(page.chosen.size() == 1 && &page.chosen[0] == &page.rows[1]);
    page.chosen.select(0,true);
    app.poll(0);
    CHECK(grid.selectedItems().size() == 2);
    page.rows.move(1,0);
    CHECK(page.selected.get() == &page.rows[0]);
    CHECK(page.chosen.key(0) == "b" && page.chosen.itemModel(0) == page.rows.itemModel(0));
    page.rows.removeAt(0);
    CHECK(!page.selected.get());
    CHECK(!edit.nativeHandle()->is_enabled());
    CHECK(page.chosen.size() == 1 && page.chosen.containsKey("a"));
    page.rows.clear();
    CHECK(page.chosen.empty());
}

void collection_currency()
{
    App app(UI_SOFTWARE,true);
    PropertyModel labels(app);
    labels.enableTextCollection();
    auto text = app.createNode(UI_TEXT_BLOCK);
    labels.bind(text,UI_PROPERTY_TEXT,"/");
    CHECK(labels.isCurrentBeforeFirst() && labels.isCurrentAfterLast() && text.text().empty());
    const char* items[]{"alpha","beta","beta"};
    labels.spliceItems(0,0,items);
    CHECK(labels.currentPosition() == 0 && text.text() == "alpha");
    auto last = labels.item(2).first;
    struct Events { bool veto = true; int changed = 0, forced = 0; } events;
    labels.setCurrentHandlers([](void* context,int64_t,int cancelable) -> int {
        auto& events = *static_cast<Events*>(context);
        if (!cancelable) ++events.forced;
        return events.veto;
    },[](void* context){ ++static_cast<Events*>(context)->changed; },&events);
    CHECK(!labels.moveCurrentToLast() && labels.currentPosition() == 0 && events.changed == 0);
    events.veto = false;
    CHECK(labels.moveCurrentToIdentity(last) && labels.currentPosition() == 2 && text.text() == "beta");
    labels.moveItems(2,1,0);
    CHECK(labels.current().identity == last && labels.currentPosition() == 0 && events.forced == 1);
    CHECK(!labels.moveCurrentToPrevious() && labels.isCurrentBeforeFirst() && text.text().empty());
    CHECK(labels.moveCurrentToNext() && labels.moveCurrentToLast() && !labels.moveCurrentToNext());
    CHECK(labels.currentPosition() == 3 && labels.isCurrentAfterLast() && !labels.current().row);
    CHECK(ui_collection_move_current_to_position(labels.nativeHandle(),4,nullptr) == UI_ERROR_INVALID_ARGUMENT);
    labels.spliceItems(0,1,{});
    CHECK(labels.currentPosition() == 2 && labels.isCurrentAfterLast());
    labels.setCurrentHandlers(nullptr,nullptr,nullptr);
    PropertyModel sorted(app);
    sorted.setCollectionView(labels,UI_COLLECTION_ASCENDING);
    CHECK(sorted.currentPosition() == 0 && labels.isCurrentAfterLast());
    CHECK(sorted.moveCurrentToLast() && std::string(sorted.current().label) == "beta");
    labels.spliceItems(0,2,{});
    CHECK(sorted.isCurrentBeforeFirst() && sorted.isCurrentAfterLast());

    ObservableCollection<int> values;
    values.add(3);
    values.add(2);
    values.add(2);
    CollectionView<int> view(values);
    CHECK(view.moveCurrentTo(view[2]) && view.currentItem() == &values[2]);
    struct ScalarPage {
        PropertyModel model;
        explicit ScalarPage(App& owner) : model(owner) {}
        PropertyModel& properties() { return model; }
    };
    auto rows = view.bind(app,[](App& owner,int&) { return std::make_unique<ScalarPage>(owner); });
    auto peer = view.bind(app,[](App& owner,int&) { return std::make_unique<ScalarPage>(owner); });
    auto value = app.createNode(UI_TEXT_BLOCK);
    rows->bind(value,UI_PROPERTY_TEXT,"/");
    CHECK(value.text() == "2" && rows->currentPosition() == 2);
    auto combo = app.createNode(UI_COMBO_BOX);
    combo.setSynchronizedWithCurrentItem(true);
    combo.setItemsSource(rows->nativeHandle());
    CHECK(combo.isSynchronizedWithCurrentItem() && combo.value() == 2);
    auto changed = 0;
    auto subscription = view.subscribeCurrentChanged([&]{ ++changed; });
    auto cancel = view.subscribeCurrentChanging([](const CurrentChangingEventArgs& e){ e.cancel = e.isCancelable; });
    CHECK(!peer->moveCurrentToFirst() && view.currentPosition() == 2 && changed == 0);
    combo.setValue(0);
    CHECK(combo.value() == 2 && view.currentPosition() == 2 && changed == 0);
    cancel.reset();
    CHECK(peer->moveCurrentToFirst() && view.currentPosition() == 0 && value.text() == "3" && changed == 1);
    CHECK(combo.value() == 0);
    combo.setValue(1);
    CHECK(view.currentPosition() == 1 && peer->currentPosition() == 1 && changed == 2);
    combo.setSynchronizedWithCurrentItem(false);
    CHECK(view.moveCurrentToLast() && rows->current().row == rows->itemModel(2) && peer->currentPosition() == 2);
    CHECK(combo.value() == 1);
    PropertyModel page(app);
    std::optional<int> selected = 2;
    int writes = 0;
    page.property("Selected",[&]{ return selected; },[&](std::optional<int> n){ selected = n; ++writes; });
    auto select = combo.setBinding(UI_PROPERTY_SELECTED_ITEM,Binding("Selected").source(page));
    CHECK(combo.value() == 1);
    combo.setValue(2);
    select.updateSource();
    page.notify("Selected");
    CHECK(selected == 2 && combo.value() == 2 && writes == 0);
    combo.setValue(0);
    select.updateSource();
    CHECK(selected == 3 && writes == 1);
    selected.reset();
    page.notify("Selected");
    CHECK(!combo.nativeHandle()->selected_identity);
    selected = 2;
    page.notify("Selected");
    CHECK(combo.value() == 1 && combo.nativeHandle()->selected_identity == rows->item(1).first);
    select.clear();
    auto grid = app.createNode(UI_DATA_GRID);
    grid.setItemsSource(rows->nativeHandle());
    auto gridBinding = grid.setBinding(UI_PROPERTY_SELECTED_ITEM,Binding("Selected").source(page));
    grid.setSelectedItems({rows->item(0).first});
    CHECK(selected == 3);
    grid.setSelectedItems({});
    CHECK(!selected);
    gridBinding.clear();
    view.setSort(std::less<int>{});
    CHECK(view.currentItem() == &values[2] && view.currentPosition() == 1 && rows->currentPosition() == 1);
    view.setFilter([](int n){ return n == 3; });
    CHECK(view.currentPosition() == 0 && value.text() == "3");
    CHECK(!view.moveCurrentToNext() && value.text().empty() && rows->isCurrentAfterLast());
    CHECK(view.moveCurrentToPrevious() && value.text() == "3");
    values.clear();
    CHECK(!view.currentItem() && view.isCurrentBeforeFirst() && peer->isCurrentAfterLast());
}

void projections()
{
    App app(UI_SOFTWARE,true);
    ObservableCollection<Item> source;
    source.add({"beta",2},"b");
    source.add({"alpha",1},"a");
    CollectionView<Item> view(source), second(source);
    auto bound = view.bind(app,[](App& host,Item& item) {
        auto page = std::make_unique<FleckPage<Item>>(host,item);
        page->bindProperty("name",[](auto& row){ return row.name; });
        return page;
    });
    auto id = bound->item(0);
    auto* row = bound->itemModel(0);
    auto label = app.createNode(UI_TEXT_BLOCK);
    bound->bind(label,UI_PROPERTY_TEXT,"/name");
    CHECK(label.text() == "beta" && view.moveCurrentToLast() && label.text() == "alpha");
    CHECK(view.moveCurrentToFirst() && label.text() == "beta");
    PropertyModel page(app);
    std::string chosen = "alpha";
    page.property("Chosen",[&]{ return chosen; },[&](std::string key){ chosen = std::move(key); });
    auto combo = app.createNode(UI_COMBO_BOX);
    combo.setItemsSource(bound->nativeHandle());
    auto selection = combo.setBinding(UI_PROPERTY_SELECTED_ITEM,Binding("Chosen").source(page).selectedValuePath("name"));
    CHECK(combo.value() == 1);
    combo.setValue(0);
    selection.updateSource();
    CHECK(chosen == "beta");
    selection.clear();
    SelectedItem<Item> selected(view);
    selected.select(0);
    view.deferRefresh([&] {
        view.setSort([](const Item& a,const Item& b) { return a.number < b.number; });
        view.setGroupBy([](const Item& item) { return item.name.substr(0,1); });
        CHECK(view[0].name == "beta");
    });
    CHECK(&view[0] == &source[1] && &second[0] == &source[0]);
    CHECK(view.groups().size() == 2 && bound->item(1) == id && bound->itemModel(1) == row);
    CHECK(view.currentPosition() == 1 && bound->current().row == row && label.text() == "beta");
    view.setFilter([](const Item& item) { return item.number >= 2; });
    CHECK(view.size() == 1 && selected.get() == &source[0] && bound->item(0) == id);
    source.removeAt(0);
    CHECK(view.size() == 0 && !selected.get() && second.size() == 1);
}

void live_projection()
{
    struct Product : ObservableObject {
        int rank;
        ObservableProperty<std::string> group{"A"};
        explicit Product(int n) : rank(n) {}
        void setRank(int value) { setProperty(rank,value,"rank"); }
    };
    ObservableCollection<Product> source;
    for (int n = 0; n < 128; ++n) source.emplaceBack("duplicate",n);
    CollectionView<Product> view(source);
    view.observe(&Product::group);
    int filters = 0, groups = 0, comparisons = 0;
    view.deferRefresh([&] {
        view.setFilter([&](const Product& row) { ++filters; return row.rank >= 0; });
        view.setSort([&](const Product& a,const Product& b) { ++comparisons; return a.rank < b.rank; });
        view.setGroupBy([&](const Product& row) { ++groups; return row.group.value(); });
    });
    App app(UI_SOFTWARE,true);
    auto bound = view.bind(app,[](App& owner, Product& row) {
        return std::make_unique<FleckPage<Product>>(owner,row);
    });
    SelectedItem<Product> selected(view);
    selected.select(0);
    const auto first = bound->item(0);
    auto* model = bound->itemModel(0);
    std::vector<CollectionChangedAction> events;
    auto sub = view.subscribeCollectionChanged([&](const auto& change) { events.push_back(change.action); });
    filters = groups = comparisons = 0;
    source[0].setRank(200);
    CHECK(filters == 1 && groups == 1 && comparisons <= 16);
    CHECK(events.size() == 1 && events.back() == CollectionChangedAction::Move);
    CHECK(selected.get() == &source[0] && bound->item(127) == first && bound->itemModel(127) == model);
    source[1].group = "B";
    CHECK(view.groups().size() == 2 && view.groups()[1].first == 127 && &view[127] == &source[1]);
    source[0].setRank(-1);
    CHECK(!selected.get() && events.back() == CollectionChangedAction::Remove && view.groups()[1].first == 126);
    source[0].setRank(2);
    CHECK(events.back() == CollectionChangedAction::Add && &view[0] == &source[0]);
    source.move(0,2);
    CHECK(&view[0] == &source[1] && &view[1] == &source[2]);
    source[0].group = "A";
    CHECK(view.groups().size() == 1 && view.groups()[0].count == 128);
    filters = groups = 0;
    source.emplaceBack("another",5);
    CHECK(filters == 1 && groups == 1);
    source.removeAt(128);
    CHECK(filters == 1 && groups == 1);
    view.deferRefresh([&] { source[0].setRank(-1); source[1].setRank(-1); CHECK(view.size() == 128); });
    CHECK(view.size() == 126);
    batchUpdate([&] {
        source[100].setRank(0);
        source[90].setRank(1);
        source[2].setRank(300);
    });
    CHECK(&view[0] == &source[100] && &view[1] == &source[90] && &view[125] == &source[2]);
    source.replace(100,Product(-1));
    CHECK(view.size() == 125 && &view[0] == &source[90]);
    source[100].setRank(0);
    CHECK(view.size() == 126 && &view[0] == &source[100]);
    source.clear();
    CHECK(view.size() == 0 && view.groups().empty());
}

// Compare incremental edits with an independent stable projection. Repeated
// labels and equal ranks must not collapse distinct rows.
void projection_edits()
{
    ObservableCollection<Item> source;
    CollectionView<Item> view(source);
    view.setFilter([](const Item& item) { return item.number > 0; });
    view.setGroupBy([](const Item& item) { return item.name; });
    view.setSort([](const Item& a,const Item& b) { return a.number < b.number; });
    unsigned seed = 7;
    auto next = [&] { seed = seed * 1664525u + 1013904223u; return seed >> 8; };
    for (int step = 0; step < 512; ++step) {
        auto at = source.empty() ? 0 : next() % source.size();
        Item item{std::to_string(next()%4),int(next()%7)};
        switch (source.empty() ? 0 : next()%6) {
        case 0: source.insert(at,item,"same"); break;
        case 1: source.removeAt(at); break;
        case 2: source.replace(at,item); break;
        case 3: source.move(at,next()%source.size()); break;
        case 4: source[at] = item; source.notify(at); break;
        default: source.add(item,"same"); break;
        }
        std::vector<Item*> expected;
        for (size_t i = 0; i < source.size(); ++i) {
            if (source[i].number > 0) expected.push_back(&source[i]);
        }
        std::stable_sort(expected.begin(),expected.end(),[](auto a,auto b) {
            return a->name == b->name ? a->number < b->number : a->name < b->name;
        });
        CHECK(view.size() == expected.size());
        size_t pos = 0;
        for (const auto& group : view.groups()) {
            CHECK(group.first == pos && group.count > 0);
            for (size_t i = 0; i < group.count; ++i,++pos) {
                CHECK(pos < view.size() && &view[pos] == expected[pos] && view[pos].name == group.key);
            }
        }
        CHECK(pos == view.size());
    }
}

void shared_pages()
{
    App app(UI_SOFTWARE,true);
    ObservableCollection<Item> data;
    data.add({"first",1},"a");
    auto a = data.bind(app,[](App& owner, Item& item) {
        auto page = std::make_unique<FleckPage<Item>>(owner,item);
        page->bindProperty("name",[](auto& v){ return v.name; });
        return page;
    });
    auto b = data.bind(app,[](App& owner, Item& item) {
        auto page = std::make_unique<FleckPage<Item>>(owner,item);
        page->bindProperty("number",[](auto& v){ return v.number; });
        return page;
    });
    CHECK(a->itemModel(0) != b->itemModel(0));
    auto second = b->itemModel(0);
    std::vector<Record> records{{"b",{"second",2}},{"a",{"one",3}}};
    CHECK(data.reconcile(records,&Record::key,&Record::value));
    CHECK(b->itemModel(1) == second && a->itemCount() == 2);
    data.move(1,0);
    a.reset();
    CHECK(data.itemModel(0) == second);
    auto sub = data.subscribeCollectionChanged([](const CollectionChangedEventArgs& e) {
        CHECK(e.oldItems.get<Item>(0)->number == 3 && e.newItems.get<Item>(0)->number == 4);
    });
    data.replace(0,{"changed",4});
}
void snapshots()
{
    App app(UI_SOFTWARE,true);
    ObservableCollection<Item> data;
    int created = 0, events = 0;
    CollectionChangedEventArgs lastEvent;
    auto source = data.bind(app,[&](App& owner, Item& item) {
        ++created;
        auto row = std::make_unique<FleckPage<Item>>(owner,item);
        row->bindProperty("name",[](auto& v){ return v.name; });
        return row;
    });
    auto subscription = data.subscribeCollectionChanged([&](const auto& event) {
        lastEvent = event;
        CHECK(data.size() == source->itemCount());
        ++events;
    });
    std::vector<Record> records{{"same",{"first",1}},{"b",{"middle",2}},{"same",{"last",3}}};
    auto apply = [&] { return data.reconcile(records,&Record::key,&Record::value); };
    CHECK(apply());
    CHECK(lastEvent.action == CollectionChangedAction::Add && lastEvent.newCount == 3);
    auto first = data.item(0), last = data.item(2);
    auto* model = data.itemModel(0);
    auto label = app.createNode(UI_TEXT_BLOCK);
    label.setDataContext(model);
    label.setBinding(UI_PROPERTY_TEXT,Binding("name"));
    records[0].value.name = "edited";
    CHECK(!apply() && events == 1 && label.text() == "edited");
    std::swap(records[0],records[1]);
    CHECK(apply() && created == 3 && data.item(1) == first && data.item(2) == last);
    CHECK(data.itemModel(1) == model && label.text() == "edited");
    CHECK(lastEvent.action == CollectionChangedAction::Move && lastEvent.oldIndex == 0 &&
          lastEvent.newIndex == 1 && lastEvent.newCount == 1);
    data[1].name = "explicit";
    data.notify(1,"name");
    CHECK(label.text() == "explicit" && events == 2);
    data.replace(1,{"other",9});
    CHECK(data.item(1) != first && data.itemModel(1) != model && label.text().empty());
    data.insert(1,{"extra",2},"x");
    data.reset({{"test",5}});
    CHECK(data.size() == 1 && data[0].name == "test" && events == 5);
    data.clear();
    CHECK(data.empty() && source->itemCount() == 0);
    CHECK(apply());
    records.erase(records.begin()+2);
    CHECK(apply() && lastEvent.action == CollectionChangedAction::Remove && lastEvent.oldIndex == 2);
    records[1].key = "other";
    CHECK(apply() && lastEvent.action == CollectionChangedAction::Replace && lastEvent.newIndex == 1);
    auto reentrant = data.subscribeCollectionChanged([&](const auto&) {
        try { data.clear(); }
        catch (const Error& error) { CHECK(error.result() == UI_ERROR_INVALID_STATE); return; }
        CHECK(false);
    });
    data.add({"extra",3});
    CHECK(data.size() == 3);
}

// A native visual looks up its context by the collection's current index.
// Check both sides of each permutation, including mixed edits and new identities.
void permutations()
{
    App app(UI_SOFTWARE,true);
    ObservableCollection<Item> data;
    std::vector<Record> records;
    for (int i = 0; i < 5; ++i) {
        auto key = std::to_string(i);
        records.push_back({key,{key,i}});
    }
    auto apply = [&] { return data.reconcile(records,&Record::key,&Record::value); };
    CHECK(apply() && !apply()); // Snapshot before binding.
    auto source = data.bind(app,[](App& owner, Item& item) {
        return std::make_unique<FleckPage<Item>>(owner,item);
    });
    std::map<std::string,std::pair<uint64_t,ui_model*>> ids;
    for (uint32_t i = 0; i < data.size(); ++i) {
        ids.emplace(data.key(i),std::pair{data.item(i).first,data.itemModel(i)});
    }
    CollectionChangedEventArgs event;
    auto connection = data.subscribeCollectionChanged([&](const auto& change) { event = change; });
    do {
        apply();
        for (uint32_t i = 0; i < data.size(); ++i) {
            const auto& key = records[i].key;
            CHECK(data.key(i) == key && data.item(i).second == key);
            CHECK(data.item(i).first == ids.at(key).first);
            CHECK(source->itemModel(i) == ids.at(key).second && data.itemModel(i) == source->itemModel(i));
        }
    } while (std::next_permutation(records.begin(),records.end(),
        [](const Record& a, const Record& b) { return a.key < b.key; }));
    records.erase(records.begin()+1);
    records.insert(records.begin(),{"fresh",{"new",7}});
    CHECK(apply() && event.action == CollectionChangedAction::Reset);
    CHECK(data.item(0).second == "fresh" && data.item(1).first == ids.at("0").first);
    records[0] = {"1",{"again",8}};
    CHECK(apply() && data.item(0).first != ids.at("1").first);
}

void large_snapshots()
{
    App app(UI_SOFTWARE,true);
    ObservableCollection<Item> data;
    size_t live = 0, peak = 0;
    struct Tracked : FleckPage<Item> {
        size_t& count;
        Tracked(App& owner, Item& item, size_t& n) : FleckPage<Item>(owner,item), count(n) { ++count; }
        ~Tracked() { --count; }
    };
    std::vector<Record> records;
    for (int i = 0; i < 10000; ++i) { records.push_back({std::to_string(i),{"value",i}}); }
    auto started = std::chrono::steady_clock::now();
    auto source = data.bind(app,[&](App& owner, Item& item) {
        auto adapter = std::make_unique<Tracked>(owner,item,live);
        adapter->bindProperty("number",[](auto& row){ return row.number; });
        peak = std::max(peak,live);
        return adapter;
    });
    auto sync = [&] { data.reconcile(records,&Record::key,&Record::value); };
    sync();
    auto model = source->itemModel(0);
    for (int i = 0; i < 12; ++i) {
        std::reverse(records.begin(),records.end());
        sync();
        CHECK(live == records.size());
    }
    CHECK(model == source->itemModel(0) && peak == records.size());
    data.clear();
    CHECK(!live);
    auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now()-started);
    std::printf("10000 typed rows, 12 reversals: %lld ms, peak %zu, remaining %zu\n",
        static_cast<long long>(ms.count()),peak,live);
}

void variant_type()
{
    App app(UI_SOFTWARE,true);
    using Mixed = std::variant<Item, int>;
    ObservableCollection<Mixed> data;
    auto source = data.bind<Item>(app,[](App& owner, Item& item) {
        return std::make_unique<FleckPage<Item>>(owner,item);
    });
    data.add(Item{"valid",1},"key");
    auto id = data.item(0);
    try { data.replace(0,42); CHECK(false); }
    catch (const Error& error) { CHECK(error.result() == UI_ERROR_INVALID_ARGUMENT); }
    CHECK(data.item(0) == id && std::get<Item>(data[0]).name == "valid");
}

std::weak_ptr<int> removal(bool asynchronous, bool shutdown = false)
{
    App app(UI_SOFTWARE,true);
    Page page;
    auto bound = generated::inventory::bind(app,page);
    auto& rows = page.rows;
    auto button = app.createNode(UI_BUTTON);
    app.setRoot(button);
    app.openWindow();
    app.post([&] { rows.emplaceBack("active","Run"); });
    app.poll(0);
    auto& row = rows[0];
    std::weak_ptr<int> lifetime = row.lifetime;
    bool returned = false;
    std::atomic<bool> started = false, cancelled = false;
    row.started = &started;
    row.cancelled = &cancelled;
    row.onRemove = [&] {
        rows.emplaceBack("new","Replacement");
        rows.removeAt(0);
        returned = !lifetime.expired() && rows.size() == 1;
    };
    button.setDataContext(rows.itemModel(0));
    if (asynchronous) { button.setCommandMode(UI_COMMAND_ASYNC); }
    button.setBinding(UI_PROPERTY_COMMAND,Binding(asynchronous ? "run" : "remove"));
    app.poll(0);
    app.activateButton();
    if (asynchronous) {
        auto deadline = std::chrono::steady_clock::now()+3s;
        while (!started && std::chrono::steady_clock::now() < deadline) { std::this_thread::yield(); }
        CHECK(started);
        app.post([&] { rows.removeAt(0); });
    } else {
        CHECK(returned && rows[0].name.value() == "Replacement");
        rows.clear();
        if (shutdown) { CHECK(!lifetime.expired()); return lifetime; }
    }
    app.poll(0);
    CHECK(lifetime.expired() && rows.empty());
    if (asynchronous) { CHECK(cancelled); }
    return lifetime;
}
}

int main()
{
    try {
        validate_and_cancel();
        stable_entities();
        selection();
        collection_currency();
        projections();
        live_projection();
        projection_edits();
        shared_pages();
        nested_owner();
        snapshots();
        permutations();
        variant_type();
        large_snapshots();
        removal(false);
        CHECK(removal(false,true).expired());
        removal(true);
    } catch (const std::exception& error) {
        std::fprintf(stderr,"%s\n",error.what());
        return 1;
    }
}
