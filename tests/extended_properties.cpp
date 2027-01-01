#include <sunfleck/property_model.hpp>
#include <sunfleck/components.hpp>
#include <cstdio>
#include <iterator>
#include <stdexcept>
#include <string>
#include <vector>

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

static void rejectedAccess() {
    App app(UI_SOFTWARE, true);
    auto button = app.createNode(UI_BUTTON);
    PropertyModel model(app);
    model.property("Count", [] { return 3; });
    int calls = 0;
    auto metadata = propertyMetadata(number(1), UI_PROPERTY_BINDABLE);
    metadata.context = &calls;
    metadata.coerce = [](ui_node*, const ui_binding_value* input, ui_binding_value* output, void* context) {
        ++*static_cast<int*>(context);
        *output = *input;
        return UI_OK;
    };
    auto level = app.registerAttachedProperty("Layout", "Level", metadata);
    auto* node = button.nativeHandle();
    CHECK(ui_node_get_registered_property(node, level.id, nullptr) == UI_ERROR_INVALID_ARGUMENT);
    CHECK(ui_node_get_registered_base_property(node, level.id, nullptr) == UI_ERROR_INVALID_ARGUMENT);
    CHECK(ui_node_get_registered_property_source(node, level.id, nullptr) == UI_ERROR_INVALID_ARGUMENT);
    CHECK(ui_node_set_registered_property(node, level.id, UI_PRECEDENCE_LOCAL, nullptr) == UI_ERROR_INVALID_ARGUMENT);
    ui_registered_binding_options options{sizeof(options), 1, level.id, "Count", UI_BIND_ONE_WAY, UI_UPDATE_LOST_FOCUS, nullptr};
    CHECK(ui_node_bind_registered_property(node, model.nativeHandle(), &options) == UI_ERROR_INVALID_ARGUMENT);
    options.trigger = UI_UPDATE_PROPERTY_CHANGED;
    options.string_format = "{0}";
    CHECK(ui_node_bind_registered_context_property(node, &options) == UI_ERROR_INVALID_ARGUMENT);
    options.string_format = nullptr;
    options.mode = UI_BIND_TWO_WAY;
    CHECK(ui_node_bind_registered_property(node, model.nativeHandle(), &options) == UI_ERROR_INVALID_ARGUMENT);
    CHECK(calls == 0);
    app.overridePropertyMetadata(level, "Button", propertyMetadata(number(2), UI_PROPERTY_BINDABLE));
    CHECK(button.propertyValue(level).integer == 2 && calls == 0);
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

    auto unbound = app.createNode(UI_BUTTON);
    unbound.setPropertyValue(units, number(5));
    unbound.setPropertyLayer(units, UI_PRECEDENCE_ANIMATION, number(7));
    CHECK(ui_node_set_registered_property(unbound.nativeHandle(), units.id, UI_PRECEDENCE_LOCAL, &bad) == UI_ERROR_INVALID_ARGUMENT);
    CHECK(unbound.propertyValue(units).integer == 7 && unbound.basePropertyValue(units).integer == 5);
    button.setPropertyLayer(units, UI_PRECEDENCE_ANIMATION, number(7));
    count = -2;
    const ui_registered_binding_options options{sizeof(options), 1, units.id, "Count", UI_BIND_ONE_WAY, UI_UPDATE_PROPERTY_CHANGED, nullptr};
    CHECK(ui_node_bind_registered_property(unbound.nativeHandle(), source.nativeHandle(), &options) == UI_ERROR_INVALID_ARGUMENT);
    CHECK(ui_model_notify_property_changed(source.nativeHandle(), "Count") == UI_ERROR_INVALID_ARGUMENT);
    CHECK(unbound.basePropertyValue(units).integer == 5 && button.basePropertyValue(units).integer == 10);
    count = 6;
    source.notify("Count");
    CHECK(button.basePropertyValue(units).integer == 6 && button.propertyValue(units).integer == 7);
    button.clearPropertyLayer(units, UI_PRECEDENCE_ANIMATION);
    CHECK(button.propertyValue(units).integer == 6);
    unbound.clearPropertyLayer(units, UI_PRECEDENCE_ANIMATION);
    CHECK(unbound.propertyValue(units).integer == 5);
}

static void changedDependencies() {
    struct Changes {
        ui_property_id first, second;
        ui_result same = UI_OK, nested = UI_ERROR_INVALID_STATE, cycle = UI_OK;
        int calls = 0;
    } changes{};
    App app(UI_SOFTWARE, true);
    auto button = app.createNode(UI_BUTTON);
    auto metadata = propertyMetadata(number(0));
    metadata.context = &changes;
    metadata.changed = [](ui_node* node, ui_property_id id, const ui_binding_value*, const ui_binding_value* value, void* context) {
        auto& state = *static_cast<Changes*>(context);
        ++state.calls;
        auto write = [&](ui_property_id target, ui_binding_value next) {
            return ui_node_set_registered_property(node, target, UI_PRECEDENCE_LOCAL, &next);
        };
        if (id == state.first && value->integer == 1) {
            state.same = write(state.first, number(3));
            state.nested = write(state.second, number(2));
        } else if (id == state.second) {
            state.cycle = write(state.first, number(4));
        }
    };
    auto first = app.registerProperty("Button", "First", metadata);
    auto second = app.registerProperty("Button", "Second", metadata);
    changes.first = first.id;
    changes.second = second.id;
    button.setPropertyValue(first, number(1));
    CHECK(changes.nested == UI_OK && changes.same == UI_ERROR_INVALID_STATE && changes.cycle == UI_ERROR_INVALID_STATE);
    CHECK(changes.calls == 2 && button.propertyValue(first).integer == 1 && button.propertyValue(second).integer == 2);
    button.setPropertyValue(first, number(5));
    CHECK(changes.calls == 3 && button.propertyValue(first).integer == 5);
}

static void inheritedNotifications() {
    struct Changes {
        ui_node* root;
        ui_node* child;
        ui_result pending = UI_OK;
        int calls = 0;
    } changes{};
    App app(UI_SOFTWARE, true);
    auto root = app.createNode(UI_GRID), child = app.createNode(UI_BUTTON);
    root.append(child);
    changes.root = root.nativeHandle();
    changes.child = child.nativeHandle();
    auto metadata = propertyMetadata(number(0), UI_PROPERTY_INHERITS);
    metadata.context = &changes;
    metadata.changed = [](ui_node* node, ui_property_id id, const ui_binding_value*, const ui_binding_value* after, void* context) {
        auto& state = *static_cast<Changes*>(context);
        ++state.calls;
        if (node == state.root && after->integer == 1) {
            auto next = number(9);
            state.pending = ui_node_set_registered_property(state.child, id, UI_PRECEDENCE_LOCAL, &next);
            throw std::runtime_error("listener failed");
        }
    };
    auto level = app.registerAttachedProperty("Scope", "Level", metadata);
    auto one = number(1);
    CHECK(ui_node_set_registered_property(changes.root, level.id, UI_PRECEDENCE_LOCAL, &one) == UI_ERROR_INVALID_STATE);
    CHECK(changes.pending == UI_ERROR_INVALID_STATE && changes.calls == 2);
    CHECK(root.propertyValue(level).integer == 1 && child.propertyValue(level).integer == 1);
    root.setPropertyValue(level, number(2));
    CHECK(changes.calls == 4 && child.propertyValue(level).integer == 2);
}

static void inheritedBatch() {
    struct Trace {
        ui_node* root;
        ui_node* last;
        ui_result reentrant = UI_OK;
        std::vector<ui_node*> seen;
    } trace{};
    App app(UI_SOFTWARE, true);
    auto root = app.createNode(UI_STACK_PANEL), next = app.createNode(UI_STACK_PANEL);
    auto branch = app.createNode(UI_STACK_PANEL);
    root.append(branch);
    std::vector<ui_node*> expected{root.nativeHandle(), branch.nativeHandle()};
    for (int i = 0; i < 64; ++i) {
        auto child = app.createNode(UI_BUTTON);
        branch.append(child);
        expected.push_back(child.nativeHandle());
    }
    trace.root = expected.front();
    trace.last = expected.back();
    auto metadata = propertyMetadata(number(0), UI_PROPERTY_INHERITS | UI_PROPERTY_BINDABLE);
    metadata.context = &trace;
    metadata.validate = [](ui_node* node, const ui_binding_value* value, void* context) {
        return node == static_cast<Trace*>(context)->last && value->integer == 99 ? UI_ERROR_INVALID_ARGUMENT : UI_OK;
    };
    metadata.changed = [](ui_node* node, ui_property_id id, const ui_binding_value*, const ui_binding_value*, void* context) {
        auto& state = *static_cast<Trace*>(context);
        state.seen.push_back(node);
        if (node == state.root) {
            const auto local = number(5);
            state.reentrant = ui_node_set_registered_property(state.last, id, UI_PRECEDENCE_LOCAL, &local);
        }
    };
    auto level = app.registerAttachedProperty("Scope", "Level", metadata);
    root.setPropertyValue(level, number(7));
    CHECK(trace.seen == expected && trace.reentrant == UI_ERROR_INVALID_STATE);
    trace.seen.clear();
    const auto rejected = number(99);
    CHECK(ui_node_set_registered_property(trace.root, level.id, UI_PRECEDENCE_LOCAL, &rejected) == UI_ERROR_INVALID_ARGUMENT);
    CHECK(trace.seen.empty());
    for (auto* node : expected) {
        ui_binding_value value{};
        CHECK(ui_node_get_registered_property(node, level.id, &value) == UI_OK && value.integer == 7);
    }

    // The last slot receives both an inherited and a context binding update
    // in the same move. Only the final effective value should be published.
    auto last = branch.child(UI_LOGICAL_TREE, 63);
    last.bindContext(level, "Count", UI_BIND_ONE_WAY);
    int count = 12;
    PropertyModel model(app);
    model.property("Count", [&] { return count; });
    next.setDataContext(model.nativeHandle());
    next.setPropertyValue(level, number(3));
    trace.seen.clear();
    branch.moveTo(next);
    expected.erase(expected.begin());
    CHECK(trace.seen == expected && branch.propertyValue(level).integer == 3);
    CHECK(last.propertyValue(level).integer == 12 && last.propertySource(level) == UI_PROPERTY_SOURCE_BINDING);
    trace.seen.clear();
    count = 13;
    model.notify("Count");
    CHECK(trace.seen.size() == 1 && trace.seen.front() == trace.last && last.propertyValue(level).integer == 13);
    last.clearProperty(level);
    CHECK(last.propertyValue(level).integer == 3 && last.propertySource(level) == UI_PROPERTY_SOURCE_INHERITED);
}

static const void* referenceOf(const ui_binding_value& value) {
    return value.kind == UI_VALUE_COMMAND ? static_cast<const void*>(value.command) : value.model;
}

static void retiredReferences(ui_value_kind kind) {
    struct Changes {
        ui_node *parent, *child, *other;
        ui_property_id property, copy;
        ui_model* collection;
        const ui_binding_value* retiring = nullptr;
        int direct = 0, inherited = 0;
        bool valid = true;
    } changes{};
    App app(UI_SOFTWARE, true);
    auto parent = app.createNode(UI_GRID), child = app.createNode(UI_BUTTON), other = app.createNode(UI_LABEL);
    parent.append(child);
    ui_binding_value empty{};
    empty.kind = kind;
    if (kind == UI_VALUE_COMMAND) empty.command = nullptr;
    else empty.model = nullptr;
    auto value = empty;
    if (kind == UI_VALUE_COMMAND) {
        CHECK(ui_command_create(app.nativeHandle(), [](ui_node*, void*) {}, nullptr, &value.command) == UI_OK);
    } else {
        CHECK(ui_model_create(app.nativeHandle(), &value.model) == UI_OK);
    }
    PropertyModel collection(app);
    CHECK(ui_model_enable_text_collection(collection.nativeHandle()) == UI_OK);
    auto copy = app.registerAttachedProperty("Scope", "Copy", propertyMetadata(empty));
    auto metadata = propertyMetadata(empty, UI_PROPERTY_INHERITS);
    metadata.context = &changes;
    metadata.changed = [](ui_node* node, ui_property_id id, const ui_binding_value* before, const ui_binding_value* after, void* context) {
        auto& state = *static_cast<Changes*>(context);
        if (!state.retiring) return;
        if (node == state.parent) ++state.direct;
        else if (node == state.child) ++state.inherited;
        else state.valid = false;
        if (id != state.property || before->kind != state.retiring->kind || after->kind != before->kind ||
            referenceOf(*before) != referenceOf(*state.retiring) || referenceOf(*after)) state.valid = false;
        // Even the first callback must see the entire inherited chain cleared.
        for (auto* target : {state.parent, state.child}) {
            ui_binding_value current{};
            if (ui_node_get_registered_property(target, id, &current) != UI_OK || referenceOf(current)) state.valid = false;
        }
        if (ui_node_set_registered_property(state.other, state.copy, UI_PRECEDENCE_LOCAL, before) != UI_ERROR_INVALID_STATE)
            state.valid = false;
        if (before->kind == UI_VALUE_MODEL) {
            const ui_collection_entry row{UINT32_MAX, "old", before->model};
            if (ui_node_set_data_context(state.other, before->model) != UI_ERROR_INVALID_STATE ||
                ui_collection_splice_models(state.collection, 0, 0, &row.label, &row.model, 1) != UI_ERROR_INVALID_STATE ||
                ui_collection_reconcile(state.collection, &row, 1) != UI_ERROR_INVALID_STATE ||
                ui_model_enable_text_collection(before->model) != UI_ERROR_INVALID_STATE) state.valid = false;
        } else if (ui_node_bind_command(state.child, before->command) != UI_ERROR_INVALID_STATE ||
                   ui_node_set_command_binding(state.child, "Old", before->command) != UI_ERROR_INVALID_STATE ||
                   ui_model_add_command(state.collection, "Old", before->command) != UI_ERROR_INVALID_STATE) {
            state.valid = false;
        }
    };
    auto property = app.registerAttachedProperty("Scope", "Reference", metadata);
    const ui_value_precedence layers[] = {UI_PRECEDENCE_THEME, UI_PRECEDENCE_STYLE, UI_PRECEDENCE_TRIGGER,
                                          UI_PRECEDENCE_TEMPLATE, UI_PRECEDENCE_LOCAL};
    for (auto layer : layers) parent.setPropertyLayer(property, layer, value);
    CHECK(child.propertySource(property) == UI_PROPERTY_SOURCE_INHERITED && referenceOf(child.propertyValue(property)) == referenceOf(value));
    other.setPropertyLayer(property, UI_PRECEDENCE_STYLE, value);
    other.setPropertyValue(property, empty);
    CHECK(!referenceOf(other.propertyValue(property)) && !referenceOf(other.propertyValue(copy)));

    changes = {parent.nativeHandle(), child.nativeHandle(), other.nativeHandle(), property.id, copy.id, collection.nativeHandle(), &value};
    CHECK((kind == UI_VALUE_COMMAND ? ui_command_destroy(value.command) : ui_model_destroy(value.model)) == UI_OK);
    changes.retiring = nullptr;
    CHECK(changes.valid && changes.direct == 1 && changes.inherited == 1);
    CHECK(!referenceOf(child.propertyValue(property)) && !referenceOf(child.basePropertyValue(property)));
    CHECK(!referenceOf(other.propertyValue(copy)));
    other.clearProperty(property);
    CHECK(!referenceOf(other.propertyValue(property)));
    for (auto it = std::rbegin(layers); it != std::rend(layers); ++it) {
        CHECK(!referenceOf(parent.propertyValue(property)) && !referenceOf(parent.basePropertyValue(property)));
        parent.clearPropertyLayer(property, *it);
    }
    CHECK(!referenceOf(parent.propertyValue(property)) && !referenceOf(child.propertyValue(property)));
}

static void releaseDuringContextDetach() {
    struct Changes {
        ui_model* source = nullptr;
        ui_result deferred = UI_OK, rebound = UI_OK;
        int calls = 0;
    } changes{};
    App app(UI_SOFTWARE, true);
    auto button = app.createNode(UI_BUTTON);
    CHECK(ui_model_create(app.nativeHandle(), &changes.source) == UI_OK);
    const ui_model_property count{sizeof(count), 1, "Count", UI_VALUE_INT,
        [](void*, ui_binding_value* result) { *result = number(4); return UI_OK; }, nullptr, nullptr};
    CHECK(ui_model_add_property(changes.source, &count) == UI_OK);
    auto metadata = propertyMetadata(number(0), UI_PROPERTY_BINDABLE);
    metadata.context = &changes;
    metadata.changed = [](ui_node* node, ui_property_id, const ui_binding_value*, const ui_binding_value* after, void* context) {
        auto& state = *static_cast<Changes*>(context);
        if (after->integer != 0) return;
        ++state.calls;
        state.deferred = ui_model_release_when_idle(state.source, [](void*) {}, nullptr);
        state.rebound = ui_node_set_data_context(node, state.source);
    };
    auto level = app.registerProperty("Button", "Count", metadata);
    button.setDataContext(changes.source);
    button.bindContext(level, "Count", UI_BIND_ONE_WAY);
    CHECK(button.propertyValue(level).integer == 4);
    CHECK(ui_model_destroy(changes.source) == UI_OK);
    CHECK(changes.calls == 1 && changes.deferred == UI_ERROR_INVALID_STATE && changes.rebound == UI_ERROR_INVALID_STATE);
    CHECK(!button.dataContext() && button.propertyValue(level).integer == 0);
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
    rejectedAccess();
    inherited();
    inheritedBeforeFirstRead();
    coercedWriteback();
    changedDependencies();
    inheritedNotifications();
    inheritedBatch();
    retiredReferences(UI_VALUE_COMMAND);
    retiredReferences(UI_VALUE_MODEL);
    releaseDuringContextDetach();
    lazyDependencies();
    refresh();
    return 0;
} catch (const std::exception& ex) {
    std::fprintf(stderr, "Extended properties: %s\n", ex.what());
    return 1;
}
