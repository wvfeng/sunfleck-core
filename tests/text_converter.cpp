#include <sunfleck/binding.hpp>
#include <sunfleck/observable_collection.hpp>
#include <charconv>
#include <cstdio>

using namespace sunfleck;

#define REQUIRE(test) do { if (!(test)) throw std::runtime_error(#test); } while (0)
#define OK(call) REQUIRE((call) == UI_OK)

struct RecordId {
    const unsigned number;
    explicit RecordId(unsigned n) : number(n) {}
};

template<> struct sunfleck::TextConverter<RecordId> {
    static std::string format(const RecordId& id) { return "R-" + std::to_string(id.number); }
    static RecordId parse(std::string_view text) {
        if (!text.starts_with("R-")) throw std::invalid_argument("missing prefix");
        unsigned number{};
        auto end = text.data() + text.size();
        auto result = std::from_chars(text.data() + 2, end, number);
        if (result.ec != std::errc{} || result.ptr != end) throw std::invalid_argument("invalid ID");
        return RecordId(number);
    }
};

struct InvalidFormat { std::string text; };
template<> struct sunfleck::TextConverter<InvalidFormat> {
    static std::string format(const InvalidFormat& id) { return id.text; }
    static InvalidFormat parse(std::string_view text) { return {std::string(text)}; }
};

static_assert(TextConvertible<RecordId>);
static_assert(!std::is_default_constructible_v<RecordId>);
static_assert(!std::is_copy_assignable_v<RecordId>);
static_assert(PropertyModel::kind<RecordId>() == UI_VALUE_STRING);
static_assert(PropertyModel::kind<std::optional<RecordId>>() == UI_VALUE_STRING);

template<class F>
static void invalid(F action)
{
    try {
        action();
        REQUIRE(false);
    } catch (const Error& error) {
        REQUIRE(error.result() == UI_ERROR_INVALID_ARGUMENT);
    }
}

static void values()
{
    REQUIRE(PropertyModel::parse<RecordId>("R-23").number == 23);
    REQUIRE(!PropertyModel::parse<std::optional<RecordId>>(""));
    ui_binding_value value{};
    std::string storage;
    PropertyModel::encode(RecordId{0}, value, storage);
    REQUIRE(storage == "R-0" && PropertyModel::decode<RecordId>(value).number == 0);
    PropertyModel::encode(std::optional<RecordId>{}, value, storage);
    REQUIRE(storage.empty() && !PropertyModel::decode<std::optional<RecordId>>(value));
    invalid([&]{ PropertyModel::encode(InvalidFormat{std::string("A\0B", 3)}, value, storage); });
    invalid([&]{ PropertyModel::encode(std::optional<InvalidFormat>{InvalidFormat{}}, value, storage); });
    value = {};
    value.kind = UI_VALUE_STRING;
    invalid([&]{ (void)PropertyModel::decode<RecordId>(value); });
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
    unsigned current = 7, writes = 0;
    std::optional<RecordId> extra;
    PropertyModel model(app);
    model.property("Id", [&]{ return RecordId(current); }, [&](RecordId id){ ++writes; current = id.number; });
    model.property("Label", [&]{ return RecordId(current); });
    model.property("Extra", [&]() -> const auto& { return extra; }, [&](std::optional<RecordId> id){
        if (id) extra.emplace(*id); else extra.reset();
    });
    app.loadFleck(R"(<Window xmlns="urn:sunfleck:v1"><StackPanel>
        <TextBox Id="field"/><TextBox Id="optional"/><TextBlock Id="label"/>
    </StackPanel></Window>)");
    auto field = app.findFleckNode("field");
    auto optional = app.findFleckNode("optional");
    auto label = app.findFleckNode("label");
    invalid([&]{ model.bind(field, UI_PROPERTY_TEXT, "Label", UI_BIND_TWO_WAY); });
    model.bind(label, UI_PROPERTY_TEXT, "Label", UI_BIND_ONE_WAY);
    auto live = field.setBinding(UI_PROPERTY_TEXT, Binding("Id").source(model));
    auto delayed = optional.setBinding(UI_PROPERTY_TEXT,
        Binding("Extra").source(model).updateSourceTrigger(UI_UPDATE_EXPLICIT));
    open(app);
    REQUIRE(label.text() == "R-7" && field.text() == "R-7" && optional.text().empty());
    current = 18;
    model.notify("Id");
    model.notify("Label");
    REQUIRE(field.text() == "R-18" && label.text() == "R-18" && writes == 0);
    type(app, field, "R-");
    REQUIRE(live.hasError() && field.text() == "R-" && writes == 0 && current == 18);
    type(app, field, "R-19");
    REQUIRE(!live.hasError() && writes == 1 && current == 19);
    for (const auto* draft : {"bad", "R-9x", "R-42949672960"}) {
        type(app, optional, draft);
        REQUIRE(ui_node_update_source(optional.nativeHandle(), UI_PROPERTY_TEXT) == UI_ERROR_INVALID_ARGUMENT);
        REQUIRE(delayed.hasError() && delayed.isPending() && optional.text() == draft && !extra);
    }
    type(app, optional, "R-0");
    delayed.updateSource();
    REQUIRE(!delayed.hasError() && extra && extra->number == 0);
    type(app, optional, "");
    delayed.updateSource();
    REQUIRE(!extra && optional.text().empty() && !model.takeError());
}

static void group()
{
    App app(UI_SOFTWARE, true);
    unsigned a = 1, b = 3, writes = 0;
    PropertyModel model(app);
    model.property("First", [&]{ return RecordId(a); }, [&](RecordId id){ ++writes; a = id.number; });
    model.property("Last", [&]{ return RecordId(b); }, [&](RecordId id){ ++writes; b = id.number; });
    app.loadFleck(R"(<Window xmlns="urn:sunfleck:v1"><StackPanel Id="root">
        <TextBox Id="first"/><TextBox Id="last"/>
    </StackPanel></Window>)");
    auto first = app.findFleckNode("first");
    auto last = app.findFleckNode("last");
    BindingGroup group(app.findFleckNode("root"), "Range");
    first.setBinding(UI_PROPERTY_TEXT, Binding("First").source(model));
    last.setBinding(UI_PROPERTY_TEXT, Binding("Last").source(model));
    group.addValidationRule([&](const BindingGroup& proposed) -> std::string {
        return proposed.getValue<RecordId>(model, "First").number <=
               proposed.getValue<RecordId>(model, "Last").number ? "" : "Reversed range";
    });
    open(app);
    group.beginEdit();
    type(app, first, "R-8");
    type(app, last, "R-");
    REQUIRE(!group.commitEdit() && writes == 0 && last.text() == "R-");
    type(app, last, "R-7");
    REQUIRE(!group.commitEdit() && writes == 0 && a == 1 && b == 3);
    type(app, last, "R-10");
    REQUIRE(group.commitEdit() && writes == 2 && a == 8 && b == 10 && !model.takeError());
}

static void selection()
{
    App app(UI_SOFTWARE, true);
    ObservableCollection<RecordId> values;
    values.add(RecordId{3}, "same");
    values.add(RecordId{5}, "same");
    struct Row {
        PropertyModel model;
        explicit Row(App& host) : model(host) {}
        PropertyModel& properties() { return model; }
    };
    auto rows = values.bind(app, [](App& host, RecordId&){ return std::make_unique<Row>(host); });
    unsigned selected = 5;
    PropertyModel model(app);
    model.property("Selected", [&]{ return RecordId(selected); }, [&](RecordId id){ selected = id.number; });
    auto combo = app.createNode(UI_COMBO_BOX);
    combo.setItemsSource(rows->nativeHandle());
    auto expression = combo.setBinding(UI_PROPERTY_SELECTED_ITEM, Binding("Selected").source(model));
    REQUIRE(combo.value() == 1);
    combo.setValue(0);
    expression.updateSource();
    REQUIRE(selected == 3);
}

int main() try
{
    values();
    editors();
    group();
    selection();
    return 0;
} catch (const std::exception& error) {
    std::fprintf(stderr, "C++ text converter: %s\n", error.what());
    return 1;
}
