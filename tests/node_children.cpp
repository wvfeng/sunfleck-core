#include <sunfleck/property_model.hpp>
#include <cstdio>
#include <stdexcept>
#include <thread>

using namespace sunfleck;

#define CHECK(expr) do { if (!(expr)) throw std::runtime_error(std::to_string(__LINE__) + ": " #expr); } while (false)

static void structure()
{
    App app(UI_SOFTWARE,true), other(UI_SOFTWARE,true);
    auto stack = app.createNode(UI_STACK_PANEL), a = app.createNode(UI_PANEL);
    auto b = app.createNode(UI_BUTTON), c = app.createNode(UI_TEXT_BLOCK);
    stack.append(a);
    stack.insert(0,b);
    stack.insert(1,c);
    CHECK(stack.childCount(UI_LOGICAL_TREE) == 3 && stack.child(UI_VISUAL_TREE,1).nativeHandle() == c.nativeHandle());
    CHECK(ui_node_append(a.nativeHandle(),stack.nativeHandle()) == UI_ERROR_INVALID_ARGUMENT);
    CHECK(ui_node_append(a.nativeHandle(),b.nativeHandle()) == UI_ERROR_INVALID_STATE);
    CHECK(ui_node_remove(a.nativeHandle(),c.nativeHandle()) == UI_ERROR_INVALID_STATE);
    CHECK(ui_node_remove_at(stack.nativeHandle(),3) == UI_ERROR_INVALID_ARGUMENT);
    CHECK(ui_node_move_to(a.nativeHandle(),stack.nativeHandle(),3) == UI_ERROR_INVALID_ARGUMENT);
    CHECK(ui_node_move_to(b.nativeHandle(),other.createNode(UI_GRID).nativeHandle(),0) == UI_ERROR_INVALID_ARGUMENT);
    app.createWindow().withContext([&] {
        CHECK(ui_node_move_to(b.nativeHandle(),app.createNode(UI_GRID).nativeHandle(),0) == UI_ERROR_INVALID_ARGUMENT);
    });
    ui_result result = UI_OK;
    std::thread worker([&] { result = ui_node_detach(b.nativeHandle()); });
    worker.join();
    CHECK(result == UI_ERROR_WRONG_THREAD);
    a.moveTo(stack,0);
    CHECK(stack.child(UI_LOGICAL_TREE,0).nativeHandle() == a.nativeHandle());
    a.moveTo(stack);
    CHECK(stack.child(UI_LOGICAL_TREE,2).nativeHandle() == a.nativeHandle());
    stack.removeAt(1);
    CHECK(!c.parent(UI_LOGICAL_TREE).nativeHandle());
    c.moveTo(b);
    CHECK(ui_node_move_to(a.nativeHandle(),b.nativeHandle(),0) == UI_ERROR_INVALID_ARGUMENT);
    CHECK(a.parent(UI_VISUAL_TREE).nativeHandle() == stack.nativeHandle());
    stack.clearChildren();
    CHECK(!a.parent(UI_VISUAL_TREE).nativeHandle() && !b.parent(UI_LOGICAL_TREE).nativeHandle());
    CHECK(c.parent(UI_LOGICAL_TREE).nativeHandle() == b.nativeHandle());
    b.remove(c);
    stack.append(c);
    app.setRoot(stack);
    CHECK(ui_node_append(a.nativeHandle(),stack.nativeHandle()) == UI_ERROR_INVALID_STATE);
    CHECK(ui_node_detach(stack.nativeHandle()) == UI_ERROR_INVALID_STATE);
}

static void inherited()
{
    App app(UI_SOFTWARE,true);
    PropertyModel first(app), second(app), invalid(app);
    std::string title = "alpha";
    first.property("Caption",[&]{ return title; });
    second.property("Caption",[]{ return std::string("beta"); });
    auto a = app.createNode(UI_GRID), b = app.createNode(UI_GRID), bad = app.createNode(UI_GRID);
    auto branch = app.createNode(UI_GRID), label = app.createNode(UI_TEXT_BLOCK), status = app.createNode(UI_TEXT_BLOCK);
    a.setDataContext(first.nativeHandle());
    b.setDataContext(second.nativeHandle());
    bad.setDataContext(invalid.nativeHandle());
    ui_binding_value value{};
    value.kind = UI_VALUE_STRING;
    value.string = "left"; a.setResource("Status",value);
    value.string = "right"; b.setResource("Status",value);
    value.string = "not applied"; bad.setResource("Status",value);
    label.bindContext(UI_PROPERTY_TEXT,"Caption",UI_BIND_ONE_WAY);
    status.setResourceReference(UI_PROPERTY_TEXT,"Status");
    branch.append(label); branch.append(status);
    a.append(branch);
    CHECK(label.text() == "alpha" && status.text() == "left");
    CHECK(ui_node_move_to(branch.nativeHandle(),bad.nativeHandle(),0) != UI_OK);
    CHECK(a.childCount(UI_LOGICAL_TREE) == 1 && bad.childCount(UI_LOGICAL_TREE) == 0);
    CHECK(branch.parent(UI_LOGICAL_TREE).nativeHandle() == a.nativeHandle());
    CHECK(label.text() == "alpha" && status.text() == "left");
    branch.moveTo(b);
    title = "changed"; first.notify("Caption");
    CHECK(label.text() == "beta" && status.text() == "right");
    branch.detach();
    CHECK(!label.dataContext() && label.text().empty() && status.text().empty());
    a.append(branch);
    CHECK(label.text() == title && status.text() == "left");
}

static void rejected_range_move()
{
    int changes = 0;
    App app(UI_SOFTWARE,true);
    ui_binding_value value{};
    value.kind = UI_VALUE_INT;
    auto metadata = propertyMetadata(value,UI_PROPERTY_INHERITS);
    auto level = app.registerAttachedProperty("Section","Level",metadata);
    metadata.context = &changes;
    metadata.changed = [](ui_node*,ui_property_id,const ui_binding_value*,const ui_binding_value*,void* context) {
        ++*static_cast<int*>(context);
    };
    app.overridePropertyMetadata(level,"Slider",metadata);
    PropertyModel first(app), second(app);
    double minimum = 80, current = 10, original = 0;
    first.property("Lo",[]{ return 0.; });
    first.property("Hi",[]{ return 100.; });
    first.property("Current",[&]{ return original; });
    second.property("Lo",[&]{ return minimum; });
    second.property("Hi",[]{ return 20.; });
    second.property("Current",[&]{ return current; });
    auto left = app.createNode(UI_GRID), right = app.createNode(UI_GRID);
    left.setDataContext(first.nativeHandle());
    right.setDataContext(second.nativeHandle());
    value.integer = 1; left.setPropertyValue(level,value);
    value.integer = 2; right.setPropertyValue(level,value);
    auto slider = app.createNode(UI_SLIDER);
    left.append(slider);
    slider.bindContext(UI_PROPERTY_MINIMUM,"Lo",UI_BIND_ONE_WAY);
    slider.bindContext(UI_PROPERTY_MAXIMUM,"Hi",UI_BIND_ONE_WAY);
    slider.bindContext(UI_PROPERTY_VALUE,"Current",UI_BIND_ONE_WAY);
    changes = 0;
    auto unchanged = [&] {
        CHECK(slider.parent(UI_LOGICAL_TREE).nativeHandle() == left.nativeHandle());
        CHECK(left.childCount(UI_LOGICAL_TREE) == 1 && right.childCount(UI_LOGICAL_TREE) == 0);
        CHECK(slider.dataContext() == first.nativeHandle());
        CHECK(slider.propertyValue(UI_PROPERTY_MINIMUM).number == 0);
        CHECK(slider.propertyValue(UI_PROPERTY_MAXIMUM).number == 100);
        CHECK(slider.propertyValue(UI_PROPERTY_VALUE).number == 0);
        CHECK(slider.propertySource(level) == UI_PROPERTY_SOURCE_INHERITED);
        CHECK(slider.propertyValue(level).integer == 1 && slider.basePropertyValue(level).integer == 1);
        CHECK(changes == 0);
    };
    unchanged();
    // Each proposed bound fits the old range, but the pair is invalid.
    CHECK(ui_node_move_to(slider.nativeHandle(),right.nativeHandle(),0) == UI_ERROR_INVALID_ARGUMENT);
    unchanged();
    minimum = 5;
    second.notify("Lo");
    unchanged();
    // The proposed value fits only the old range.
    current = 25;
    CHECK(ui_node_move_to(slider.nativeHandle(),right.nativeHandle(),0) == UI_ERROR_INVALID_ARGUMENT);
    unchanged();
    // Both the original model and inherited property must still propagate.
    original = 7;
    first.notify("Current");
    value.integer = 3; left.setPropertyValue(level,value);
    CHECK(slider.propertyValue(UI_PROPERTY_VALUE).number == 7);
    CHECK(slider.propertyValue(level).integer == 3 && changes == 1);
    current = 10;
    slider.moveTo(right);
    CHECK(slider.dataContext() == second.nativeHandle());
    CHECK(slider.propertyValue(UI_PROPERTY_MINIMUM).number == 5);
    CHECK(slider.propertyValue(UI_PROPERTY_MAXIMUM).number == 20);
    CHECK(slider.propertyValue(UI_PROPERTY_VALUE).number == 10);
    CHECK(slider.propertyValue(level).integer == 2 && changes == 2);
}

static void live_input()
{
    App app(UI_SOFTWARE,true);
    app.loadFleck(R"(<Window xmlns="urn:sunfleck:v1"><StackPanel Id="p" IsFocusScope="true">
        <Grid Id="part"><Button Id="b" Content="OK"/></Grid></StackPanel></Window>)");
    auto p = app.findFleckNode("p"), part = app.findFleckNode("part"), button = app.findFleckNode("b");
    app.openWindow();
    CHECK(ui_host_focus(app.nativeHandle(),1) == UI_OK);
    app.poll(0);
    struct CaptureNotices {
        int actions = 0;
        ui_node* parent;
        ui_result nested = UI_OK;
    } notices{0,p.nativeHandle()};
    auto handler = [](ui_node*,ui_node*,ui_pointer_action action,ui_event_phase,int32_t,int32_t,void* state) {
        auto& notices = *static_cast<CaptureNotices*>(state);
        notices.actions |= action == UI_POINTER_CANCEL ? 1 : 2;
        notices.nested = ui_node_clear_children(notices.parent);
        return 0;
    };
    button.setPointerHandler(UI_POINTER_CANCEL,UI_EVENT_DIRECT,handler,&notices);
    button.setPointerHandler(UI_POINTER_CAPTURE_LOST,UI_EVENT_DIRECT,handler,&notices);
    button.focus();
    button.capturePointer();
    CHECK(button.hasFocus() && button.hasPointerCapture());
    part.detach();
    CHECK(!button.hasFocus() && !button.hasPointerCapture() && notices.actions == 3);
    CHECK(notices.nested == UI_ERROR_INVALID_STATE);
    CHECK(!p.logicalFocus().nativeHandle());
    CHECK(ui_node_focus(button.nativeHandle()) == UI_ERROR_INVALID_STATE);
    app.poll(0);
    p.append(part);
    app.poll(0);
    button.focus();
    CHECK(button.hasFocus());
    ui_result result = UI_ERROR_INVALID_STATE;
    button.setAction([](ui_node* node,void* data) noexcept { *static_cast<ui_result*>(data) = ui_node_detach(node); }, &result);
    app.activateButton();
    CHECK(result == UI_OK && !button.parent(UI_VISUAL_TREE).nativeHandle());
}

static void selectors()
{
    App app(UI_SOFTWARE,true);
    auto list = app.createNode(UI_LIST_VIEW);
    auto a = app.createNode(UI_LIST_ITEM), b = app.createNode(UI_LIST_ITEM), c = app.createNode(UI_LIST_ITEM);
    list.append(a); list.append(b); list.setValue(1);
    list.insert(0,c);
    CHECK(list.value() == 2);
    b.moveTo(list,0);
    CHECK(list.value() == 0);
    list.remove(b);
    CHECK(list.value() == 0);
    list.clearChildren();
    CHECK(list.childCount(UI_VISUAL_TREE) == 0);
    PropertyModel rows(app);
    rows.enableTextCollection();
    const char* names[] = {"A","B"};
    rows.spliceItems(0,0,names);
    list.setItemsSource(rows.nativeHandle());
    CHECK(ui_node_clear_children(list.nativeHandle()) == UI_ERROR_INVALID_STATE);
    CHECK(ui_node_append(list.nativeHandle(),b.nativeHandle()) == UI_ERROR_INVALID_STATE);
}

static void page_lifecycle()
{
    constexpr std::string_view frame = R"(<ControlTemplate xmlns="urn:sunfleck:v1" xmlns:c="urn:test"
        Class="Test.Frame" Namespace="urn:test" TargetType="c:Card"><StackPanel Id="slot"/></ControlTemplate>)";
    constexpr std::string_view page = R"(<Window xmlns="urn:sunfleck:v1" xmlns:c="urn:test">
        <StackPanel Id="root"><c:Card Id="card"/></StackPanel></Window>)";
    struct Probe {
        ui_app* app = nullptr;
        ui_node* child = nullptr;
        ui_component_phase phase = UI_COMPONENT_INITIALIZE;
        ui_result result = UI_ERROR_INVALID_ARGUMENT;
        ui_node* slot = nullptr;
        ui_node* initial_parent = nullptr;
    } probe;
    App app(UI_SOFTWARE,true);
    auto child = app.createNode(UI_BUTTON);
    probe.app = app.nativeHandle();
    probe.child = child.nativeHandle();
    const ui_fleck_resource_entry resource{"frame.fleck",frame.data(),frame.size()};
    CHECK(ui_app_register_fleck_resources(probe.app,&resource,1,nullptr) == UI_OK);
    ui_component_type type{};
    type.struct_size = sizeof(type);
    type.version = UI_COMPONENT_TYPE_VERSION;
    type.namespace_uri = type.template_namespace = "urn:test";
    type.name = "Card";
    type.template_name = "Frame";
    type.context = &probe;
    type.lifecycle = [](ui_component* component,ui_component_phase phase,void* context) -> ui_result {
        auto& test = *static_cast<Probe*>(context);
        if (phase == UI_COMPONENT_INITIALIZE && test.initial_parent) {
            ui_node* host = nullptr;
            if (ui_component_get_node(component,&host) != UI_OK) return UI_ERROR_INVALID_ARGUMENT;
            test.result = ui_node_append(test.initial_parent,host);
            return UI_ERROR_INVALID_STATE;
        }
        if (phase == UI_COMPONENT_INITIALIZE || phase != test.phase) return UI_OK;
        // Rollback also reports TEMPLATE_APPLIED for the retained frame.
        test.phase = UI_COMPONENT_INITIALIZE;
        if (phase == UI_COMPONENT_UNMOUNT) {
            constexpr std::string_view nested = R"(<Window xmlns="urn:sunfleck:v1"><Grid/></Window>)";
            test.result = ui_app_load_fleck(test.app,nested.data(),nested.size(),nullptr);
            return UI_OK;
        }
        if (ui_component_find_template_part(component,"slot",&test.slot) != UI_OK) return UI_ERROR_INVALID_ARGUMENT;
        test.result = ui_node_append(test.slot,test.child);
        return phase == UI_COMPONENT_TEMPLATE_APPLIED ? UI_ERROR_INVALID_STATE : UI_OK;
    };
    CHECK(ui_app_register_component_type(probe.app,&type) == UI_OK);
    auto external = app.createNode(UI_GRID);
    probe.initial_parent = external.nativeHandle();
    ui_component* rejected = nullptr;
    CHECK(ui_component_create(probe.app,"urn:test","Card",nullptr,&rejected,nullptr) != UI_OK);
    CHECK(probe.result == UI_ERROR_INVALID_STATE && external.childCount(UI_LOGICAL_TREE) == 0);
    probe.initial_parent = nullptr;
    app.loadFleck(page);
    auto first = app.fleckRoot();
    ui_component* card = nullptr;
    CHECK(ui_node_get_component(app.findFleckNode("card").nativeHandle(),&card) == UI_OK);
    probe.phase = UI_COMPONENT_TEMPLATE_APPLIED;
    CHECK(ui_component_apply_template(card,"urn:test","Frame",nullptr) != UI_OK);
    CHECK(probe.result == UI_ERROR_INVALID_STATE && !child.parent(UI_VISUAL_TREE).nativeHandle());

    app.loadFleck(R"(<Window xmlns="urn:sunfleck:v1"><StackPanel Id="root"/></Window>)");
    auto active = app.fleckRoot();
    probe.phase = UI_COMPONENT_UNMOUNT;
    probe.result = UI_OK;
    app.discardFleckPage(first);
    CHECK(probe.result == UI_ERROR_INVALID_STATE && app.fleckRoot().nativeHandle() == active.nativeHandle());

    app.openWindow();
    probe.phase = UI_COMPONENT_MOUNT;
    probe.slot = nullptr;
    app.refreshFleck(page);
    CHECK(probe.result == UI_OK && probe.slot && child.parent(UI_VISUAL_TREE).nativeHandle() == probe.slot);
}

int main() try
{
    structure();
    inherited();
    rejected_range_move();
    live_input();
    selectors();
    page_lifecycle();
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr,"Node children: %s\n",e.what());
    return 1;
}
