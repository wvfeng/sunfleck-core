#include <sunfleck/decimal.hpp>
#include <sunfleck/binding.hpp>
#include <sunfleck/observable_collection.hpp>
#include <cstdio>

using namespace sunfleck;
using namespace sunfleck::literals;

#define REQUIRE(test) do { if (!(test)) throw std::runtime_error(#test); } while (0)
#define OK(call) REQUIRE((call) == UI_OK)

static_assert(!std::is_constructible_v<decimal, double>);
static_assert(!std::is_convertible_v<double, decimal>);
static_assert(std::is_trivially_copyable_v<decimal>);
static_assert(PropertyModel::kind<decimal>() == UI_VALUE_DECIMAL);
static_assert(PropertyModel::kind<std::optional<decimal>>() == UI_VALUE_DECIMAL);

static void values()
{
    REQUIRE(decimal{} == 0);
    REQUIRE(0.1_dec + 0.2_dec == 0.3_dec);
    REQUIRE(1.00_dec == 1 && 2_dec < 10_dec);
    REQUIRE(decimal{INT64_MIN}.toInt() == INT64_MIN);
    REQUIRE(decimal{UINT64_MAX}.toUInt() == UINT64_MAX);
    constexpr std::string_view digits = "1234567890123456789012345678901234";
    const decimal number{digits};
    REQUIRE(decimal{number.toString()} == number);
    REQUIRE(decimal{number.nativeValue()} == number);
    REQUIRE((2.345_dec).round(2) == 2.34_dec);
    REQUIRE((-2.345_dec).round(2, UI_DECIMAL_HALF_UP) == -2.35_dec);
    REQUIRE((1_dec).divExact(8) == "0.125"_dec);
    try {
        (void)(1_dec).divExact(3);
        REQUIRE(false);
    } catch (const Error& error) {
        REQUIRE(error.result() == UI_ERROR_DECIMAL_INEXACT);
    }
    decimal value{2};
    value += 3;
    value *= 1.5_dec;
    value -= 1;
    value /= 2;
    REQUIRE(value == 3.25_dec);
    try {
        value /= 0;
        REQUIRE(false);
    } catch (const Error& error) {
        REQUIRE(error.result() == UI_ERROR_DIVIDE_BY_ZERO && value == 3.25_dec);
    }
}

static void open(App& app)
{
    app.openWindow();
    OK(ui_host_resize(app.nativeHandle(), 520, 360, 96));
    OK(ui_host_focus(app.nativeHandle(), 1));
    app.poll(0);
}

static void type(App& app, Node editor, const std::string& text)
{
    // A cell template created by beginCellEdit must be laid out before focus.
    app.poll(0);
    editor.focus();
    app.poll(0);
    ui_host_text_state state{};
    state.struct_size = sizeof(state);
    state.version = 1;
    OK(ui_host_text_read(app.nativeHandle(), &state));
    REQUIRE(state.active);
    const auto n = static_cast<uint32_t>(text.size());
    OK(ui_host_text_update(app.nativeHandle(), state.session, state.revision, text.c_str(), n, n, n, 0));
    app.poll(0);
}

static void editors()
{
    App app(UI_SOFTWARE, true);
    ObservableProperty<decimal> value{1.5_dec};
    std::optional<decimal> extra;
    PropertyModel model(app);
    model.observable("Value", value);
    model.setDecimalSeparator("Value", ',');
    model.property("Extra", [&]{ return extra; }, [&](std::optional<decimal> v){ extra = v; });
    app.loadFleck(R"(<Window xmlns="urn:sunfleck:v1"><StackPanel>
        <TextBox Id="field"/><TextBox Id="other"/><TextBox Id="optional"/><TextBlock Id="mirror"/>
    </StackPanel></Window>)");
    auto field = app.findFleckNode("field");
    auto other = app.findFleckNode("other");
    auto optional = app.findFleckNode("optional");
    auto mirror = app.findFleckNode("mirror");
    auto live = field.setBinding(UI_PROPERTY_TEXT, Binding("Value").source(model));
    auto delayed = other.setBinding(UI_PROPERTY_TEXT,
        Binding("Value").source(model).updateSourceTrigger(UI_UPDATE_LOST_FOCUS));
    auto explicitEdit = optional.setBinding(UI_PROPERTY_TEXT,
        Binding("Extra").source(model).updateSourceTrigger(UI_UPDATE_EXPLICIT));
    model.bind(mirror, UI_PROPERTY_TEXT, "Value", UI_BIND_ONE_WAY);
    open(app);
    REQUIRE(field.text() == "1,5" && optional.text().empty());
    value = 7.25_dec;
    REQUIRE(field.text() == "7,25" && mirror.text() == "7,25");
    type(app, field, "-");
    REQUIRE(live.hasError() && field.text() == "-" && value.value() == 7.25_dec);
    type(app, field, "-2,50");
    REQUIRE(!live.hasError() && value.value() == -2.5_dec && mirror.text() == "-2,5");
    type(app, other, "3,75");
    REQUIRE(delayed.isPending() && value.value() == -2.5_dec);
    optional.focus();
    app.poll(0);
    REQUIRE(!delayed.isPending() && value.value() == 3.75_dec);
    type(app, optional, "1e");
    REQUIRE(ui_node_update_source(optional.nativeHandle(), UI_PROPERTY_TEXT) == UI_ERROR_INVALID_ARGUMENT);
    REQUIRE(explicitEdit.hasError() && explicitEdit.isPending() && optional.text() == "1e" && !extra);
    type(app, optional, "0");
    explicitEdit.updateSource();
    REQUIRE(!explicitEdit.hasError() && extra && *extra == 0);
    type(app, optional, "");
    explicitEdit.updateSource();
    REQUIRE(!extra && optional.text().empty());
    type(app, optional, "1E-29");
    explicitEdit.updateSource();
    REQUIRE(extra && *extra == 1e-29_dec);
    REQUIRE(!model.takeError());
}

static void group()
{
    App app(UI_SOFTWARE, true);
    PropertyModel first(app), second(app), root(app);
    decimal a{1}, b{2};
    auto* current = &first;
    first.property("Number", [&]{ return a; }, [&](decimal v){ a = v; });
    second.property("Number", [&]{ return b; }, [&](decimal v){ b = v; });
    root.property("Item", [&]{ return current->nativeHandle(); });
    app.loadFleck(R"(<Window xmlns="urn:sunfleck:v1"><StackPanel Id="root">
        <TextBox Id="x"/><TextBox Id="y"/>
    </StackPanel></Window>)");
    auto x = app.findFleckNode("x");
    auto y = app.findFleckNode("y");
    BindingGroup group(app.findFleckNode("root"), "Decimal");
    auto left = x.setBinding(UI_PROPERTY_TEXT, Binding("Item.Number").source(root));
    y.setBinding(UI_PROPERTY_TEXT, Binding("Item.Number").source(root));
    open(app);
    group.beginEdit();
    type(app, x, "5");
    REQUIRE(left.isPending() && a == 1);
    current = &second;
    root.notify("Item");
    REQUIRE(!left.isPending() && x.text() == "2" && a == 1 && b == 2);
    type(app, x, "3.500");
    type(app, y, "4");
    REQUIRE(!group.commitEdit() && b == 2);
    type(app, y, "3.5");
    group.addValidationRule([&](const BindingGroup& proposals) -> std::string {
        return proposals.getValue<decimal>(second, "Number") == 3.5_dec ? "" : "Wrong value";
    });
    REQUIRE(group.commitEdit() && a == 1 && b == 3.5_dec);
}

static void selection()
{
    App app(UI_SOFTWARE, true);
    ObservableCollection<decimal> values;
    values.add(0.1000000000000000000000000000000001_dec, "same");
    values.add(0.1000000000000000000000000000000002_dec, "same");
    struct Row {
        PropertyModel model;
        explicit Row(App& host) : model(host) {}
        PropertyModel& properties() { return model; }
    };
    auto rows = values.bind(app, [](App& host, decimal&){ return std::make_unique<Row>(host); });
    std::optional<decimal> selected = values[1];
    PropertyModel model(app);
    model.property("Selected", [&]{ return selected; }, [&](std::optional<decimal> v){ selected = v; });
    auto combo = app.createNode(UI_COMBO_BOX);
    combo.setItemsSource(rows->nativeHandle());
    auto expression = combo.setBinding(UI_PROPERTY_SELECTED_ITEM, Binding("Selected").source(model));
    REQUIRE(combo.value() == 1);
    combo.setValue(0);
    expression.updateSource();
    REQUIRE(selected && *selected == values[0]);
}

static void grid()
{
    App app(UI_SOFTWARE, true);
    PropertyModel item(app), items(app);
    decimal number{1};
    item.property("Value", [&]{ return number; }, [&](decimal v){ number = v; });
    items.enableTextCollection();
    const char* labels[] = {"row"};
    ui_model* rows[] = {item.nativeHandle()};
    items.spliceModels(0, 0, labels, rows);
    app.loadFleck(R"(<Window xmlns="urn:sunfleck:v1"><DataGrid Id="table">
      <DataGrid.Columns><DataGridTemplateColumn Header="Value" Binding="{Binding Value}">
        <DataGridTemplateColumn.CellTemplate>
          <DataTemplate><TextBlock Text="{Binding Value}"/></DataTemplate>
        </DataGridTemplateColumn.CellTemplate>
        <DataGridTemplateColumn.CellEditingTemplate>
          <DataTemplate><TextBox Text="{Binding Value, Mode=TwoWay}"/></DataTemplate>
        </DataGridTemplateColumn.CellEditingTemplate>
      </DataGridTemplateColumn></DataGrid.Columns>
    </DataGrid></Window>)");
    auto grid = app.findFleckNode("table");
    grid.setItemsSource(items.nativeHandle());
    open(app);
    auto row = grid.child(UI_VISUAL_TREE, 0);
    auto input = row.beginCellEdit(0);
    type(app, input, "9");
    input.finishCellEdit(false);
    app.poll(0);
    REQUIRE(number == 1);
    input = row.beginCellEdit(0);
    type(app, input, "1x");
    REQUIRE(ui_data_grid_finish_edit(input.nativeHandle(), 1) == UI_ERROR_INVALID_ARGUMENT);
    REQUIRE(ui_data_grid_finish_edit(input.nativeHandle(), 1) == UI_ERROR_INVALID_ARGUMENT);
    REQUIRE(input.text() == "1x" && number == 1);
    type(app, input, "0.1234567890123456789012345678901234");
    input.finishCellEdit(true);
    app.poll(0);
    REQUIRE(number == 0.1234567890123456789012345678901234_dec);
}

int main() try
{
    values();
    editors();
    group();
    selection();
    grid();
    return 0;
} catch (const std::exception& error) {
    std::fprintf(stderr, "Decimal C++ binding: %s\n", error.what());
    return 1;
}
