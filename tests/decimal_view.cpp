#include <sunfleck/property_model.hpp>
#include <cstdio>
#include <optional>
#include <stdexcept>
#include <vector>

using namespace sunfleck;

#define CHECK(expr) do { if (!(expr)) throw std::runtime_error(std::to_string(__LINE__) + ": " #expr); } while (false)

namespace {
struct Row {
    std::optional<decimal> amount;
    PropertyModel model;

    Row(App& app, const char* text) : model(app)
    {
        if (text) amount.emplace(text);
        model.property("Amount",[this] { return amount; });
        model.property("Label",[] { return std::string("10"); });
    }

    void set(std::optional<decimal> value)
    {
        amount = value;
        model.notify("Amount");
    }
};

void exercise()
{
    App app(UI_SOFTWARE,true);
    Row ten(app,"10"), two(app,"2"), missing(app,nullptr), scaled(app,"1.00"), one(app,"1");
    Row high(app,"1234567890123456789012345678901235"), low(app,"1234567890123456789012345678901234");
    Row negative(app,"-1");
    int notifications = 0;
    PropertyModel rows(app), view(app);
    rows.enableTextCollection();
    const char* labels[] = {"keep","keep","other","keep","keep","keep","keep","other"};
    ui_model* models[] = {
        ten.model.nativeHandle(), two.model.nativeHandle(), missing.model.nativeHandle(),
        scaled.model.nativeHandle(), one.model.nativeHandle(), high.model.nativeHandle(),
        low.model.nativeHandle(), negative.model.nativeHandle()
    };
    rows.spliceModels(0,0,labels,models);
    std::vector<uint64_t> ids;
    for (uint32_t i = 0; i < rows.itemCount(); ++i) ids.push_back(rows.item(i).first);
    auto check_view = [&](std::initializer_list<uint32_t> order) {
        CHECK(view.itemCount() == order.size());
        uint32_t index = 0;
        for (auto source : order) {
            CHECK(view.item(index).first == ids[source]);
            CHECK(view.itemModel(index) == models[source]);
            ++index;
        }
    };

    view.setDecimalView(rows,"Amount");
    check_view({2,7,3,4,1,0,6,5});
    CHECK(view.moveCurrentToIdentity(ids[0]) && view.currentPosition() == 5);
    view.setCurrentHandlers(nullptr,[](void* context) { ++*static_cast<int*>(context); },&notifications);
    ten.set(decimal("0.5"));
    check_view({2,7,0,3,4,1,6,5});
    CHECK(view.current().identity == ids[0] && view.currentPosition() == 2 && notifications == 1);
    ten.model.notify("Label");
    CHECK(notifications == 1);
    ten.set(decimal("10"));
    CHECK(view.current().identity == ids[0] && view.currentPosition() == 5 && notifications == 2);
    view.setCurrentHandlers(nullptr,nullptr,nullptr);

    view.setDecimalView(rows,"Amount",UI_COLLECTION_DESCENDING);
    check_view({5,6,0,1,3,4,7,2});
    view.setDecimalView(rows,"Amount",UI_COLLECTION_ASCENDING,"keep");
    check_view({3,4,1,0,6,5});
    CHECK(ui_collection_set_decimal_view(view.nativeHandle(),rows.nativeHandle(),"Label",UI_COLLECTION_ASCENDING,"")
          == UI_ERROR_INVALID_ARGUMENT);
    check_view({3,4,1,0,6,5});
    rows.moveItems(4,1,3);
    check_view({4,3,1,0,6,5});
    rows.moveItems(3,1,4);
    check_view({3,4,1,0,6,5});

    auto grid = app.createNode(UI_DATA_GRID);
    const ui_data_grid_column column{"Amount","Amount",350,0};
    grid.setGridColumns(&column,1);
    grid.setItemsSource(rows.nativeHandle());
    // A selection set before the first layout survives a queued sort.
    grid.setSelectedItems({ids[1]});
    CHECK(grid.selectedItems() == std::vector<uint64_t>{ids[1]});
    app.setRoot(grid);
    app.openWindow();
    CHECK(ui_host_resize(app.nativeHandle(),600,700,96) == UI_OK);
    unsigned sort_pass = 0;
    auto check_grid = [&](std::initializer_list<uint32_t> order) {
        ++sort_pass;
        app.poll(0);
        CHECK(grid.childCount(UI_VISUAL_TREE) == order.size());
        uint32_t index = 0;
        for (auto source : order) {
            CHECK(grid.child(UI_VISUAL_TREE,index).itemIdentity() == ids[source]);
            ++index;
        }
        const auto selected = grid.selectedItems();
        if (selected != std::vector<uint64_t>{ids[1]}) {
            throw std::runtime_error("selection changed on sort pass " + std::to_string(sort_pass) +
                ", expected " + std::to_string(ids[1]) + ", got " +
                (selected.empty() ? "empty" : std::to_string(selected.front())));
        }
    };
    grid.sortColumn(0);
    check_grid({2,7,3,4,1,0,6,5});
    grid.sortColumn(0,true);
    check_grid({5,6,0,1,3,4,7,2});
    two.set(decimal("1234567890123456789012345678901236"));
    check_grid({1,5,6,0,3,4,7,2});
    check_view({3,4,0,6,5,1});
    two.set(std::nullopt);
    check_grid({5,6,0,3,4,7,1,2});
    check_view({1,3,4,0,6,5});
    two.set(decimal("2"));
    check_grid({5,6,0,1,3,4,7,2});
    check_view({3,4,1,0,6,5});
}
}

int main()
{
    try {
        exercise();
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr,"%s\n",error.what());
        return 1;
    }
}
