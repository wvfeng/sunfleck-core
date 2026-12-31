#include <sunfleck/property_model.hpp>
#include <sunfleck/components.hpp>
#include <cstdio>
#include <stdexcept>
#include <string>

using namespace sunfleck;
#define CHECK(expression) do { if (!(expression)) throw std::runtime_error(std::to_string(__LINE__) + ": " #expression); } while (false)

static ui_binding_value number(int64_t value) {
    ui_binding_value data{};
    data.kind = UI_VALUE_INT;
    data.integer = value;
    return data;
}

static void owners() {
    App app(UI_SOFTWARE, true);
    auto button = app.createNode(UI_BUTTON);
    auto editor = app.createNode(UI_TEXT_BOX);
    auto label = app.createNode(UI_LABEL);
    auto metadata = propertyMetadata(number(2));
    auto units = app.registerProperty("Button", "Units", metadata);
    ui_property_id unchanged = 123;
    CHECK(ui_app_register_property(app.nativeHandle(), "urn:sunfleck:v1", "Button", "Units", &metadata, &unchanged) == UI_ERROR_INVALID_ARGUMENT);
    CHECK(unchanged == 123);
    ui_binding_value out{};
    CHECK(ui_node_get_registered_property(editor.nativeHandle(), units.id, &out) == UI_ERROR_INVALID_ARGUMENT);
    auto invalid = metadata;
    invalid.default_value.kind = UI_VALUE_BOOL;
    invalid.default_value.integer = 1;
    CHECK(ui_app_add_property_owner(app.nativeHandle(), units.id, "urn:sunfleck:v1", "TextBox", &invalid) == UI_ERROR_INVALID_ARGUMENT);
    app.addPropertyOwner(units, "TextBox");
    app.overridePropertyMetadata(units, "TextBox", propertyMetadata(number(4)));
    CHECK(editor.resolveProperty("Units") == units);
    CHECK(button.describeProperty(units).default_value.integer == 2 && editor.describeProperty(units).default_value.integer == 4);
    CHECK(ui_app_override_property_metadata(app.nativeHandle(), units.id, "urn:sunfleck:v1", "TextBox", &metadata) == UI_ERROR_INVALID_STATE);
    CHECK(ui_node_get_registered_property(label.nativeHandle(), units.id, &out) == UI_ERROR_INVALID_ARGUMENT);
    editor.setPropertyValue(units, number(5));
    CHECK(button.propertyValue(units).integer == 2 && editor.propertyValue(units).integer == 5);
    editor.clearProperty(units);
    CHECK(editor.propertyValue(units).integer == 4);
    App other(UI_SOFTWARE, true);
    auto alien = other.createNode(UI_BUTTON);
    CHECK(ui_node_get_registered_property(alien.nativeHandle(), units.id, &out) == UI_ERROR_INVALID_ARGUMENT);

    std::string copied = "original";
    ui_binding_value text{};
    text.kind = UI_VALUE_STRING;
    text.string = copied.c_str();
    auto tag = app.registerAttachedProperty("Layout", "Tag", propertyMetadata(text));
    copied.assign(200, 'x');
    CHECK(std::string(button.propertyValue(tag).string) == "original");
    auto same = app.registerAttachedProperty("Other", "Tag", propertyMetadata(number(3)));
    CHECK(ui_node_resolve_property(button.nativeHandle(), "Tag", &unchanged) == UI_ERROR_INVALID_ARGUMENT);
    CHECK(button.resolveProperty("Layout.Tag") == tag && button.resolveProperty("Other.Tag") == same);
    CHECK(button.propertyValue(same).integer == 3);

    constexpr std::string_view view = R"(<UserControl xmlns="urn:sunfleck:v1" Class="Demo.Measure" Namespace="urn:demo">
        <TextBlock Id="caption" Text="Measure"/>
    </UserControl>)";
    const ui_fleck_resource_entry resource{"measure.fleck", view.data(), view.size()};
    CHECK(ui_app_register_fleck_resources(app.nativeHandle(), &resource, 1, nullptr) == UI_OK);
    auto custom = FrameworkElement::create(app, "urn:demo", "Measure");
    app.addPropertyOwner(units, "Measure", nullptr, "urn:demo");
    CHECK(custom.node().resolveProperty("Units") == units);
    CHECK(custom.node().propertyValue(units).integer == 2);
    custom.node().setPropertyValue(units, number(8));
    CHECK(custom.node().propertyValue(units).integer == 8 && button.propertyValue(units).integer == 2);
    CHECK(ui_node_get_registered_property(custom.findNode("caption").nativeHandle(), units.id, &out) == UI_ERROR_INVALID_ARGUMENT);
}

static void inherited() {
    App app(UI_SOFTWARE, true);
    auto panel = app.createNode(UI_STACK_PANEL);
    auto bridge = app.createNode(UI_PANEL);
    auto child = app.createNode(UI_BUTTON);
    auto next = app.createNode(UI_STACK_PANEL);
    auto metadata = propertyMetadata(number(1), UI_PROPERTY_INHERITS | UI_PROPERTY_BINDABLE |
        UI_PROPERTY_ANIMATABLE | UI_PROPERTY_TWO_WAY | UI_PROPERTY_AFFECTS_MEASURE);
    auto level = app.registerAttachedProperty("Layout", "Level", metadata);
    int changed = 0;
    auto guarded = metadata;
    guarded.default_value = number(3);
    guarded.context = &changed;
    guarded.validate = [](ui_node*, const ui_binding_value* input, void*) {
        return input->integer < 20 ? UI_OK : UI_ERROR_INVALID_ARGUMENT;
    };
    guarded.coerce = [](ui_node*, const ui_binding_value* input, ui_binding_value* output, void*) {
        *output = number(input->integer < 0 ? 0 : input->integer);
        return UI_OK;
    };
    guarded.changed = [](ui_node*, ui_property_id, const ui_binding_value* oldValue, const ui_binding_value* newValue, void* context) {
        if (oldValue->integer != newValue->integer) ++*static_cast<int*>(context);
    };
    app.overridePropertyMetadata(level, "Button", guarded);
    panel.setPropertyValue(level, number(6));
    panel.append(bridge);
    bridge.append(child);
    CHECK(child.propertyValue(level).integer == 6 && changed == 1);
    changed = 0;
    CHECK(child.propertySource(level) == UI_PROPERTY_SOURCE_INHERITED);
    child.setPropertyLayer(level, UI_PRECEDENCE_ANIMATION, number(11));
    panel.setPropertyValue(level, number(8));
    CHECK(child.propertyValue(level).integer == 11 && child.basePropertyValue(level).integer == 8);
    CHECK(changed == 1);
    child.clearPropertyLayer(level, UI_PRECEDENCE_ANIMATION);
    CHECK(child.propertyValue(level).integer == 8 && changed == 2);
    auto bad = number(20);
    CHECK(ui_node_set_registered_property(panel.nativeHandle(), level.id, UI_PRECEDENCE_LOCAL, &bad) == UI_ERROR_INVALID_ARGUMENT);
    CHECK(child.propertyValue(level).integer == 8 && panel.propertyValue(level).integer == 8 && changed == 2);
    child.setPropertyValue(level, number(-2));
    CHECK(child.propertyValue(level).integer == 0);
    child.clearProperty(level);
    CHECK(child.propertyValue(level).integer == 8);

    next.setPropertyValue(level, bad);
    CHECK(ui_node_move_to(bridge.nativeHandle(), next.nativeHandle(), UINT32_MAX) == UI_ERROR_INVALID_ARGUMENT);
    CHECK(child.propertyValue(level).integer == 8);
    next.setPropertyValue(level, number(13));
    bridge.moveTo(next);
    CHECK(child.propertyValue(level).integer == 13);
    bridge.detach();
    CHECK(child.propertySource(level) == UI_PROPERTY_SOURCE_DEFAULT && child.propertyValue(level).integer == 3);

    int sourceValue = 7;
    PropertyModel source(app);
    source.property("Count", [&] { return sourceValue; }, [&](int n) { sourceValue = n; });
    panel.setDataContext(source.nativeHandle());
    bridge.bindContext(level, "Count", UI_BIND_TWO_WAY);
    panel.append(bridge);
    CHECK(bridge.propertySource(level) == UI_PROPERTY_SOURCE_BINDING && child.propertyValue(level).integer == 7);
    bridge.setPropertyValue(level, number(4));
    CHECK(sourceValue == 4 && child.propertyValue(level).integer == 4);
    sourceValue = 9;
    source.notify("Count");
    CHECK(child.propertyValue(level).integer == 9);
    bridge.detach();
    CHECK(child.propertyValue(level).integer == 3);
    sourceValue = 15;
    source.notify("Count");
    CHECK(child.propertyValue(level).integer == 3);
}

static void inheritedBeforeFirstRead() {
    App app(UI_SOFTWARE, true);
    auto root = app.createNode(UI_STACK_PANEL);
    auto panel = app.createNode(UI_PANEL);
    auto child = app.createNode(UI_BUTTON);
    root.append(panel);
    panel.append(child);
    auto metadata = propertyMetadata(number(1), UI_PROPERTY_INHERITS);
    auto level = app.registerAttachedProperty("Layout", "Level", metadata);
    auto limited = metadata;
    limited.coerce = [](ui_node*, const ui_binding_value* value, ui_binding_value* output, void*) {
        *output = number(value->integer > 5 ? 5 : value->integer);
        return UI_OK;
    };
    app.overridePropertyMetadata(level, "Panel", limited);
    auto guarded = metadata;
    struct Source { ui_node* root; ui_property_id level; bool blocked = false; } source{root.nativeHandle(), level.id};
    guarded.context = &source;
    guarded.validate = [](ui_node* node, const ui_binding_value* value, void* context) {
        auto& state = *static_cast<Source*>(context);
        if (value->integer == 5 && !state.blocked) {
            auto nested = number(2);
            state.blocked = ui_node_set_registered_property(state.root, state.level, UI_PRECEDENCE_LOCAL, &nested) == UI_ERROR_INVALID_STATE
                && ui_node_detach(node) == UI_ERROR_INVALID_STATE;
        }
        return value->integer <= 5 ? UI_OK : UI_ERROR_INVALID_ARGUMENT;
    };
    app.overridePropertyMetadata(level, "Button", guarded);
    root.setPropertyValue(level, number(8));
    CHECK(source.blocked && root.propertyValue(level).integer == 8);
    CHECK(child.propertyValue(level).integer == 5);
    CHECK(panel.propertyValue(level).integer == 5 && child.propertyValue(level).integer == 5);

    auto fresh = app.createNode(UI_BUTTON);
    CHECK(ui_node_append(root.nativeHandle(), fresh.nativeHandle()) == UI_ERROR_INVALID_ARGUMENT);
    CHECK(fresh.propertySource(level) == UI_PROPERTY_SOURCE_DEFAULT);
    panel.append(fresh);
    CHECK(fresh.propertyValue(level).integer == 5);

    auto other = app.createNode(UI_STACK_PANEL);
    auto unread = app.createNode(UI_BUTTON);
    other.append(unread);
    const auto bad = number(8);
    CHECK(ui_node_set_registered_property(other.nativeHandle(), level.id, UI_PRECEDENCE_LOCAL, &bad) == UI_ERROR_INVALID_ARGUMENT);
    CHECK(other.propertySource(level) == UI_PROPERTY_SOURCE_DEFAULT);
    CHECK(unread.propertySource(level) == UI_PROPERTY_SOURCE_DEFAULT);
    other.setPropertyValue(level, number(4));
    CHECK(unread.propertyValue(level).integer == 4);
}

static void coercedWriteback() {
    App app(UI_SOFTWARE, true);
    auto button = app.createNode(UI_BUTTON);
    auto metadata = propertyMetadata(number(0), UI_PROPERTY_BINDABLE | UI_PROPERTY_TWO_WAY | UI_PROPERTY_ANIMATABLE);
    metadata.coerce = [](ui_node*, const ui_binding_value* value, ui_binding_value* output, void*) {
        *output = number(value->integer > 10 ? 10 : value->integer);
        return UI_OK;
    };
    metadata.validate = [](ui_node*, const ui_binding_value* value, void*) {
        return value->integer >= 0 ? UI_OK : UI_ERROR_INVALID_ARGUMENT;
    };
    auto units = app.registerProperty("Button", "Units", metadata);
    int count = 3, writes = 0;
    PropertyModel source(app);
    source.property("Count", [&] { return count; }, [&](int n) { count = n; ++writes; });
    button.bindProperty(units, source.nativeHandle(), "Count", UI_BIND_TWO_WAY);
    button.setPropertyValue(units, number(18));
    CHECK(count == 10 && writes == 1 && button.propertyValue(units).integer == 10);
    button.setPropertyLayer(units, UI_PRECEDENCE_ANIMATION, number(7));
    button.setPropertyValue(units, number(4));
    CHECK(count == 4 && writes == 2 && button.propertyValue(units).integer == 7);
    button.setPropertyValue(units, number(18));
    CHECK(count == 10 && writes == 3 && button.propertyValue(units).integer == 7);
    const auto bad = number(-1);
    CHECK(ui_node_set_registered_property(button.nativeHandle(), units.id, UI_PRECEDENCE_LOCAL, &bad) == UI_ERROR_INVALID_ARGUMENT);
    CHECK(count == 10 && writes == 3 && button.propertyValue(units).integer == 7);
    button.clearPropertyLayer(units, UI_PRECEDENCE_ANIMATION);
    CHECK(button.propertyValue(units).integer == 10 && writes == 3);
}

static void lazyDependencies() {
    App app(UI_SOFTWARE, true);
    auto button = app.createNode(UI_BUTTON);
    auto threshold = app.registerProperty("Button", "Threshold", propertyMetadata(number(1)));
    auto thresholdId = threshold.id;
    auto metadata = propertyMetadata(number(0));
    metadata.context = &thresholdId;
    metadata.coerce = [](ui_node* node, const ui_binding_value* value, ui_binding_value* output, void* context) {
        ui_binding_value minimum{};
        auto status = ui_node_get_registered_property(node, *static_cast<ui_property_id*>(context), &minimum);
        if (status != UI_OK) return status;
        *output = number(value->integer < minimum.integer ? minimum.integer : value->integer);
        return UI_OK;
    };
    auto order = app.registerProperty("Button", "Order", metadata);
    CHECK(button.propertyValue(order).integer == 1);
    auto cycle = app.registerProperty("Button", "Cycle", metadata);
    thresholdId = cycle.id;
    ui_binding_value out{};
    CHECK(ui_node_get_registered_property(button.nativeHandle(), cycle.id, &out) == UI_ERROR_INVALID_STATE);
    thresholdId = threshold.id;
    CHECK(button.propertyValue(cycle).integer == 1);
}

static void refresh() {
    App app(UI_SOFTWARE, true);
    constexpr auto first = R"(<Window xmlns="urn:sunfleck:v1"><Grid>
        <StackPanel Id="left"><Button Id="child"/></StackPanel><StackPanel Id="right"/>
    </Grid></Window>)";
    constexpr auto second = R"(<Window xmlns="urn:sunfleck:v1"><Grid>
        <StackPanel Id="left"/><StackPanel Id="right"><Button Id="child"/></StackPanel>
    </Grid></Window>)";
    app.loadFleck(first);
    app.openWindow();
    auto left = app.findFleckNode("left");
    auto right = app.findFleckNode("right");
    auto child = app.findFleckNode("child");
    auto metadata = propertyMetadata(number(0), UI_PROPERTY_BINDABLE | UI_PROPERTY_INHERITS);
    auto level = app.registerAttachedProperty("Layout", "Level", metadata);
    int calls = 0;
    metadata.context = &calls;
    metadata.validate = [](ui_node*, const ui_binding_value* value, void*) {
        return value->integer > 9 ? UI_ERROR_INVALID_ARGUMENT : UI_OK;
    };
    metadata.changed = [](ui_node*, ui_property_id, const ui_binding_value*, const ui_binding_value*, void* context) {
        ++*static_cast<int*>(context);
    };
    app.overridePropertyMetadata(level, "Button", metadata);
    left.setPropertyValue(level, number(3));
    right.setPropertyValue(level, number(10));
    CHECK(child.propertyValue(level).integer == 3 && calls == 1);
    calls = 0;
    auto units = app.registerProperty("Button", "Units", propertyMetadata(number(1)));
    int count = 5;
    PropertyModel model(app);
    model.property("Count", [&] { return count; });
    child.bindContext(units, "Count");
    CHECK(ui_app_refresh_fleck(app.nativeHandle(), second, std::char_traits<char>::length(second),
                               model.nativeHandle(), nullptr) == UI_ERROR_INVALID_ARGUMENT);
    CHECK(child.propertyValue(level).integer == 3 && child.propertyValue(units).integer == 1 && calls == 0);
    right.setPropertyValue(level, number(7));
    app.refreshFleck(second, model.nativeHandle());
    CHECK(child.nativeHandle() == app.findFleckNode("child").nativeHandle());
    CHECK(child.propertyValue(level).integer == 7 && child.propertyValue(units).integer == 5 && calls == 1);
    count = 6;
    model.notify("Count");
    CHECK(child.propertyValue(units).integer == 6);
    app.refreshFleck(first);
    CHECK(child.propertyValue(level).integer == 3 && child.propertyValue(units).integer == 1 && calls == 2);

    constexpr auto added = R"(<Window xmlns="urn:sunfleck:v1"><Grid>
        <StackPanel Id="left"><Button Id="child"/></StackPanel><StackPanel Id="right"><Button Id="fresh"/></StackPanel>
    </Grid></Window>)";
    right.setPropertyValue(level, number(10));
    CHECK(ui_app_refresh_fleck(app.nativeHandle(), added, std::char_traits<char>::length(added),
                               nullptr, nullptr) == UI_ERROR_INVALID_ARGUMENT);
    CHECK(child.propertyValue(level).integer == 3 && calls == 2);
    right.setPropertyValue(level, number(6));
    app.refreshFleck(added);
    CHECK(app.findFleckNode("fresh").propertyValue(level).integer == 6 && calls == 3);
}

int main() try {
    owners();
    inherited();
    inheritedBeforeFirstRead();
    coercedWriteback();
    lazyDependencies();
    refresh();
    return 0;
} catch (const std::exception& ex) {
    std::fprintf(stderr, "Extended properties: %s\n", ex.what());
    return 1;
}
