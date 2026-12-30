#include "scoped.hpp"
#include <sunfleck/elements.hpp>
#include "../src/ui_tree.h"
#include <cstdio>
#include <stdexcept>

#define CHECK(test) do { if (!(test)) throw std::runtime_error(#test); } while (false)
using namespace sunfleck;

namespace Tests::Models {
class View : public ObservableObject {
public:
    ObservableProperty<std::string> resourceSearch{"before"};
    ObservableProperty<int> level{3};
    ObservableProperty<ui_text_alignment> alignment{UI_TEXT_ALIGN_RIGHT};
    ObservableCollection<int> scores;
};
struct Address {
    ObservableProperty<std::string> city{"A"};
    std::string nickname = "home";
    int saves = 0;
    void save() { ++saves; }
};
struct Contact {
    ObservableProperty<std::string> name;
};
struct User : ObservableObject {
    std::shared_ptr<Address> current = std::make_shared<Address>();
    auto address() const { return current; }
    void replace(std::shared_ptr<Address> value) { setProperty(current,std::move(value),"address"); }
};
class Desktop : public ObservableObject {
public:
    ObservableProperty<std::shared_ptr<User>> user{std::make_shared<User>()};
    std::shared_ptr<View> view = std::make_shared<View>();
    void setView(std::shared_ptr<View> value) { setProperty(view, std::move(value), "view"); }
    std::string title = "Desktop";
    std::string backup = "default";
    ObservableCollection<Contact> source;
    CollectionView<Contact> contacts{source};
    ObservableCollection<int> numbers;
    std::optional<Address> optionalAddress;
    ui_model *rows = nullptr, *selected = nullptr;
    double width = 42;
    ObservableProperty<std::string> search{"first"};
};
class Detail {
public:
    std::string title = "Child", detail = "Component", other = "Override", fromResource = "Dictionary";
};
class Row : public ObservableObject {
public:
    ui_color background{};
    ui_model* children = nullptr;
    int depth = 1, writes = 0, starts = 0;
    std::string implicitLabel = "Implicit", kind = "Start", name = "Row", label = "Combo", tree = "Tree";
    const std::string& status() const { return state; }
    void setStatus(std::string value) { ++writes; setProperty(state, std::move(value), "status"); }
    void start() { ++starts; }
private:
    std::string state = "first";
};
}
using namespace Tests::Models;

struct Collection {
    CollectionChangedEvent changes;
    auto subscribeCollectionChanged(CollectionChangedHandler handler) { return changes.subscribe(std::move(handler)); }
};
struct Bad { void subscribePropertyChanged(PropertyChangedHandler) {} };
static_assert(INotifyPropertyChanged<Row> && NotifiesPropertyChanged<Row> && !INotifyPropertyChanged<Bad>);
static_assert(INotifyCollectionChanged<Collection> && !INotifyCollectionChanged<Row>);

void events()
{
    Collection list;
    std::vector<CollectionChangedEventArgs> changes;
    auto connection = list.subscribeCollectionChanged([&](const auto& e) { changes.push_back(e); });
    using Args = CollectionChangedEventArgs;
    list.changes.notify(Args::add(3, 2));
    list.changes.notify(Args::remove(2));
    list.changes.notify(Args::replace(1, 2, 3));
    list.changes.notify(Args::move(1, 5, 2));
    list.changes.notify(Args::reset());
    CHECK(changes.size() == 5 && changes[0].newCount == 2 && changes[1].oldIndex == 2);
    CHECK(changes[2].oldCount == 2 && changes[2].newCount == 3 && changes[3].newIndex == 5);
    CHECK(changes[4].action == CollectionChangedAction::Reset);
    int calls = 0;
    PropertyChangedConnection second;
    {
        ObservableProperty<int> value{1};
        auto first = value.subscribePropertyChanged([&](auto) { ++calls; second.reset(); });
        second = value.subscribePropertyChanged([&](auto) { ++calls; });
        value = 2;
        value = 2;
        auto copy = value;
        auto moved = std::move(copy);
        moved = 3;
        CHECK(calls == 1);
        value = moved;
        value = std::move(moved);
        CHECK(calls == 2);
        second = std::move(first);
    }
    second.reset();
}

void exercise(App& app, const Binding& binding, auto change, auto current, int& notifications)
{
    elements::TextBox edit(app);
    elements::TextBox label(app);
    auto expression = edit.setBinding(edit.TextProperty, binding);
    label.setBinding(label.TextProperty, binding);
    CHECK(edit.node().text() == "first" && label.node().text() == "first");
    change("second");
    change("second");
    CHECK(edit.node().text() == "second" && label.node().text() == "second" && notifications == 1);
    edit.node().nativeHandle()->text = L"third";
    binding_user_changed(*edit.node().nativeHandle(), UI_PROPERTY_TEXT);
    CHECK(current() == "second");
    expression.updateSource();
    CHECK(current() == "third" && label.node().text() == "third" && notifications == 2);
    label.clearBinding(label.TextProperty);
    change("fourth");
    CHECK(label.node().text() != "fourth" && edit.node().text() == "fourth");
    expression.clear();
}

void bindings()
{
    Row row;
    Desktop desktop;
    Detail child;
    App app(UI_SOFTWARE, true);
    int changes = 0;
    auto a = row.subscribePropertyChanged([&](auto path) { CHECK(path == "status"); ++changes; });
    auto b = desktop.search.subscribePropertyChanged([&](auto) { ++changes; });
    exercise(app, Binding::from(row, "status", &Row::status, &Row::setStatus).updateSourceTrigger(UI_UPDATE_LOST_FOCUS),
        [&](auto value) { row.setStatus(value); }, [&] { return row.status(); }, changes);
    CHECK(row.writes == 4);
    changes = 0;
    exercise(app, Binding::from(desktop, "search", &Desktop::search).updateSourceTrigger(UI_UPDATE_LOST_FOCUS),
        [&](auto value) { desktop.search = value; }, [&] { return desktop.search.value(); }, changes);
    auto main = generated::scoped::bind(app, desktop);
    auto line = generated::scoped::bind(app, row);
    auto detail = generated::scoped::bind(app, child);
    desktop.search = "first";
    row.setStatus("first");
    changes = 0;
    exercise(app, Binding("status").source(line->properties()).updateSourceTrigger(UI_UPDATE_LOST_FOCUS),
        [&](auto value) { row.setStatus(value); }, [&] { return row.status(); }, changes);
    changes = 0;
    exercise(app, Binding("search").source(main->properties()).updateSourceTrigger(UI_UPDATE_LOST_FOCUS),
        [&](auto value) { desktop.search = value; }, [&] { return desktop.search.value(); }, changes);
    auto city = app.createNode(UI_TEXT_BOX);
    city.setBinding(UI_PROPERTY_TEXT, Binding("user.address.city").source(main->properties()));
    auto user = desktop.user.value();
    auto previousAddress = user->current;
    auto detailText = app.createNode(UI_TEXT_BLOCK);
    detailText.setBinding(UI_PROPERTY_TEXT, PriorityBinding{Binding("user.address.nickname"), Binding("backup")}.source(main->properties()));
    CHECK(detailText.text() == "home");
    previousAddress->city = "B";
    CHECK(city.text() == "B");
    user->replace(nullptr);
    CHECK(city.text().empty() && detailText.text() == "default");
    user->replace(std::make_shared<Address>());
    previousAddress->city = "C";
    CHECK(city.text() == "A" && detailText.text() == "home");
    desktop.user = std::make_shared<User>();
    user->current->city = "old";
    CHECK(city.text() == "A");
    city.nativeHandle()->text = L"New";
    binding_user_changed(*city.nativeHandle(),UI_PROPERTY_TEXT);
    CHECK(desktop.user.value()->current->city.value() == "New");
    auto draft = app.createNode(UI_TEXT_BOX);
    auto editCity = draft.setBinding(UI_PROPERTY_TEXT, Binding("user.address.city").source(main->properties())
        .updateSourceTrigger(UI_UPDATE_EXPLICIT));
    draft.nativeHandle()->text = L"pending";
    binding_user_changed(*draft.nativeHandle(), UI_PROPERTY_TEXT);
    desktop.user.value()->replace(std::make_shared<Address>());
    editCity.updateSource();
    CHECK(draft.text() == "A" && desktop.user.value()->current->city.value() == "A");

    desktop.source.add(Contact{ObservableProperty<std::string>{"Ann"}});
    desktop.source.add(Contact{ObservableProperty<std::string>{"Lee"}});
    desktop.numbers.add(7);
    desktop.numbers.add(8);
    auto person = app.createNode(UI_TEXT_BOX);
    auto position = app.createNode(UI_TEXT_BLOCK);
    auto number = app.createNode(UI_TEXT_BLOCK);
    person.setBinding(UI_PROPERTY_TEXT, Binding("contacts/name").source(main->properties()));
    position.setBinding(UI_PROPERTY_TEXT, Binding("contacts.CurrentPosition").source(main->properties()));
    number.setBinding(UI_PROPERTY_TEXT, Binding("numbers/").source(main->properties()));
    CHECK(person.text() == "Ann" && position.text() == "0" && number.text() == "7");
    CHECK(desktop.contacts.moveCurrentToNext() && desktop.numbers.moveCurrentToNext());
    CHECK(person.text() == "Lee" && position.text() == "1" && number.text() == "8");
    person.nativeHandle()->text = L"Lin";
    binding_user_changed(*person.nativeHandle(), UI_PROPERTY_TEXT);
    CHECK(desktop.contacts.currentItem()->name.value() == "Lin");
    auto optionalText = app.createNode(UI_TEXT_BLOCK);
    optionalText.setBinding(UI_PROPERTY_TEXT, Binding("optionalAddress.nickname").source(main->properties()).fallbackValue("absent"));
    CHECK(optionalText.text() == "absent");
    desktop.optionalAddress.emplace();
    main->notifyPropertyChanged("optionalAddress");
    CHECK(optionalText.text() == "home");
    auto score = app.createNode(UI_TEXT_BLOCK);
    desktop.view->scores.add(13);
    score.setBinding(UI_PROPERTY_TEXT, Binding("view.scores/").source(main->properties()));
    CHECK(score.text() == "13");
    auto nested = app.createNode(UI_TEXT_BOX);
    auto slider = app.createNode(UI_SLIDER);
    auto caption = app.createNode(UI_TEXT_BLOCK);
    nested.setBinding(UI_PROPERTY_TEXT, Binding("view.resourceSearch").source(main->properties()));
    slider.setBinding(UI_PROPERTY_VALUE, Binding("view.level").source(main->properties()));
    caption.setBinding(UI_PROPERTY_TEXT_ALIGNMENT, Binding("view.alignment").source(main->properties()));
    CHECK(nested.text() == "before" && slider.value() == 3);
    ui_binding_value value{};
    CHECK(ui_node_get_property(caption.nativeHandle(), UI_PROPERTY_TEXT_ALIGNMENT, &value) == UI_OK);
    CHECK(value.kind == UI_VALUE_ENUM && value.integer == UI_TEXT_ALIGN_RIGHT);
    auto previous = desktop.view;
    auto next = std::make_shared<View>();
    next->scores.add(21);
    next->resourceSearch = "new";
    desktop.setView(next);
    CHECK(score.text() == "21");
    previous->resourceSearch = "old";
    CHECK(nested.text() == "new");
    next->resourceSearch = "updated";
    next->level = 10;
    next->alignment = UI_TEXT_ALIGN_LEFT;
    CHECK(nested.text() == "updated" && slider.value() == 10);
    CHECK(ui_node_get_property(caption.nativeHandle(), UI_PROPERTY_TEXT_ALIGNMENT, &value) == UI_OK);
    CHECK(value.integer == UI_TEXT_ALIGN_LEFT);
    auto codeSlider = app.createNode(UI_SLIDER);
    codeSlider.setBinding(UI_PROPERTY_VALUE, Binding::from(*next, "level", &View::level));
    auto codeLabel = app.createNode(UI_TEXT_BLOCK);
    codeLabel.setBinding(UI_PROPERTY_TEXT_ALIGNMENT, Binding::from(*next, "alignment", &View::alignment));
    next->level = 8;
    next->alignment = UI_TEXT_ALIGN_CENTER;
    CHECK(codeSlider.value() == 8 && slider.value() == 8);
    CHECK(ui_node_get_property(codeLabel.nativeHandle(), UI_PROPERTY_TEXT_ALIGNMENT, &value) == UI_OK);
    CHECK(value.integer == UI_TEXT_ALIGN_CENTER);
    codeSlider.nativeHandle()->slider_value = 5;
    binding_user_changed(*codeSlider.nativeHandle(), UI_PROPERTY_VALUE);
    CHECK(next->level.value() == 5 && slider.value() == 5);
    slider.nativeHandle()->slider_value = 6;
    binding_user_changed(*slider.nativeHandle(), UI_PROPERTY_VALUE);
    CHECK(next->level.value() == 6 && codeSlider.value() == 6);
    nested.nativeHandle()->text = L"input";
    binding_user_changed(*nested.nativeHandle(), UI_PROPERTY_TEXT);
    CHECK(next->resourceSearch.value() == "input" && previous->resourceSearch.value() == "old");
    auto obsolete = nested.setBinding(UI_PROPERTY_TEXT,Binding("search").source(main->properties()));
    auto live = nested.setBinding(UI_PROPERTY_TEXT,Binding("search").source(main->properties()));
    obsolete.clear();
    CHECK(!obsolete.isAttached() && live.isAttached() && !live.hasError());
    CHECK(live.sourceId() && live.mode() == UI_BIND_TWO_WAY);
    nested.nativeHandle()->text = L"pending";
    live.updateTarget();
    CHECK(nested.text() == desktop.search.value());
    CHECK(BindingOperations::getBindingExpression(nested,UI_PROPERTY_TEXT)->isAttached());
    live.clear();
    CHECK(!BindingOperations::getBindingExpression(nested,UI_PROPERTY_TEXT));
    auto host = app.createNode(UI_STACK_PANEL);
    auto text = app.createNode(UI_TEXT_BLOCK);
    host.append(text);
    app.setRoot(host);
    host.setDataContext(main->properties().nativeHandle());
    text.setBinding(UI_PROPERTY_TEXT, Binding("title"));
    CHECK(text.text() == "Desktop");
    host.setDataContext(detail->properties().nativeHandle());
    CHECK(text.text() == "Child");
    auto button = app.createNode(UI_BUTTON);
    button.setBinding(UI_PROPERTY_COMMAND, Binding("start").source(line->properties()));
    host.append(button);
    app.openWindow();
    app.poll(0);
    app.activateButton();
    CHECK(row.starts == 1);
    button.setBinding(UI_PROPERTY_COMMAND,Binding("user.address.save").source(main->properties()));
    app.activateButton();
    CHECK(desktop.user.value()->current->saves == 1);
}

void deferred_paths()
{
    App app(UI_SOFTWARE, true);
    ui_model *current = nullptr, *child = nullptr;
    std::string name = "first";
    int count = 7;
    bool active = true;
    // Detaching a context can evaluate surviving bindings. Keep each getter's
    // backing data and any model it returns alive until its owner is gone.
    PropertyModel detail(app), replacement(app), branch(app), root(app);
    root.property("Current", [&] { return current; });
    branch.property("Child", [&] { return child; });
    for (auto* model : {&detail, &replacement}) {
        model->property("Name", [&] { return name; }, [&](std::string value) { name = std::move(value); });
        model->property("Count", [&] { return count; }, [&](int value) { count = value; });
        model->property("Active", [&] { return active; }, [&](bool value) { active = value; });
    }
    const auto metadata = [&] {
        size_t size = 0;
        CHECK(ui_model_describe(root.nativeHandle(), "Root", nullptr, &size) == UI_OK);
        std::string json(size, '\0');
        CHECK(ui_model_describe(root.nativeHandle(), "Root", json.data(), &size) == UI_OK);
        return json;
    };
    auto host = app.createNode(UI_STACK_PANEL);
    auto view = app.createNode(UI_TEXT_BLOCK);
    auto caption = app.createNode(UI_TEXT_BLOCK);
    auto editor = app.createNode(UI_TEXT_BOX);
    auto slider = app.createNode(UI_SLIDER);
    auto toggle = app.createNode(UI_CHECK_BOX);
    auto converted = app.createNode(UI_TEXT_BLOCK);
    root.addConverter("Twice", UI_VALUE_INT, [](void*, const ui_binding_value* input, uint32_t size, ui_binding_value* output) {
        if (size != 1 || input->kind != UI_VALUE_INT) return UI_ERROR_INVALID_ARGUMENT;
        output->kind = UI_VALUE_INT;
        output->integer = 2 * input->integer;
        return UI_OK;
    });
    host.append(view);
    host.append(slider);
    ui_node::TriggerSetter inactive{};
    inactive.data_path = "Current.Child.Active";
    inactive.data_value = "false";
    inactive.property = UI_PROPERTY_OPACITY;
    inactive.value.value.kind = UI_VALUE_DOUBLE;
    inactive.value.value.number = .5;
    slider.nativeHandle()->triggers.push_back(std::move(inactive));
    view.setBinding(UI_PROPERTY_DATA_CONTEXT, Binding("Current.Child"));
    view.setBinding(UI_PROPERTY_TEXT, Binding("Name"));
    slider.setBinding(UI_PROPERTY_VALUE, Binding("Current.Child.Count"));
    host.setDataContext(root.nativeHandle());
    converted.setBinding(UI_PROPERTY_TEXT, Binding("Current.Child.Count").source(root).converter("Twice"));
    caption.setBinding(UI_PROPERTY_TEXT, Binding("Current.Child.Count").source(root).stringFormat("Count {0}"));
    auto edit = editor.setBinding(UI_PROPERTY_TEXT,
        Binding("Current.Child.Name").source(root).updateSourceTrigger(UI_UPDATE_LOST_FOCUS));
    toggle.setBinding(UI_PROPERTY_VALUE, Binding("Current.Child.Active").source(root));
    CHECK(edit.isAttached() && !edit.hasError() && editor.text().empty() && caption.text().empty());
    CHECK(!view.dataContext() && slider.value() == 0 && toggle.value() == 0 && converted.text().empty());
    CHECK(slider.propertyValue(UI_PROPERTY_OPACITY).number == 1);
    const auto deferred=metadata();
    CHECK(deferred.find(R"("path":"Current.Child)") == std::string::npos);
    const auto unresolved=deferred.find(R"("unresolvedPaths":[)");
    CHECK(unresolved!=std::string::npos && deferred.find("Current.Child.Name",unresolved)!=std::string::npos);
    editor.nativeHandle()->text = L"no owner";
    binding_user_changed(*editor.nativeHandle(), UI_PROPERTY_TEXT);
    CHECK(name == "first" && !edit.hasError());

    current = branch.nativeHandle();
    root.notify("Current");
    CHECK(editor.text().empty() && !view.dataContext());
    child = detail.nativeHandle();
    branch.notify("Child");
    CHECK(view.dataContext() == child && view.text() == "first" && editor.text() == "first");
    CHECK(caption.text() == "Count 7" && slider.value() == 7 && toggle.value() == 1);
    CHECK(converted.text() == "14");
    CHECK(metadata().find(R"("path":"Current.Child.Count","type":"integer","writable":true)") != std::string::npos);
    slider.nativeHandle()->slider_value = 9;
    binding_user_changed(*slider.nativeHandle(), UI_PROPERTY_VALUE);
    toggle.nativeHandle()->value = 0;
    binding_user_changed(*toggle.nativeHandle(), UI_PROPERTY_VALUE);
    CHECK(count == 9 && caption.text() == "Count 9" && converted.text() == "18" && !active);
    CHECK(slider.propertyValue(UI_PROPERTY_OPACITY).number == .5);
    active = true;
    detail.notify("Active");
    CHECK(toggle.value() == 1);
    editor.nativeHandle()->text = L"updated";
    binding_user_changed(*editor.nativeHandle(), UI_PROPERTY_TEXT);
    edit.updateSource();
    CHECK(name == "updated" && view.text() == name);
    const ui_binding_options missing{sizeof(missing), 1, UI_PROPERTY_TEXT, "Current.Child.Unknown", UI_BIND_ONE_WAY, UI_UPDATE_PROPERTY_CHANGED, ""};
    CHECK(ui_node_bind_property(caption.nativeHandle(), root.nativeHandle(), &missing) == UI_ERROR_INVALID_ARGUMENT);

    editor.nativeHandle()->text = L"pending";
    binding_user_changed(*editor.nativeHandle(), UI_PROPERTY_TEXT);
    child = nullptr;
    branch.notify("Child");
    CHECK(!view.dataContext() && editor.text().empty() && view.text().empty());
    CHECK(caption.text().empty() && converted.text().empty() && slider.value() == 0 && toggle.value() == 0 && !edit.hasError());
    CHECK(slider.propertyValue(UI_PROPERTY_OPACITY).number == 1);
    name = "replacement";
    child = replacement.nativeHandle();
    branch.notify("Child");
    CHECK(editor.text() == name && view.text() == name && slider.value() == 9);
    name = "next";
    detail.notify("Name");
    CHECK(editor.text() == "replacement");
    replacement.notify("Name");
    CHECK(editor.text() == name);
    current = nullptr;
    root.notify("Current");
    CHECK(editor.text().empty() && caption.text().empty() && !view.dataContext());
    edit.clear();
    current = branch.nativeHandle();
    root.notify("Current");
    CHECK(!edit.isAttached() && editor.text().empty() && view.text() == name);

    // A missing property is still an error once its owner becomes reachable.
    // Keep watching the valid prefix so a compatible replacement can recover.
    current = nullptr;
    root.notify("Current");
    replacement.property("Extra", [] { return std::string("ready"); });
    auto late = caption.setBinding(UI_PROPERTY_TEXT, Binding("Current.Child.Extra").source(root));
    child = detail.nativeHandle();
    current = branch.nativeHandle();
    CHECK(ui_model_notify_property_changed(root.nativeHandle(), "Current") == UI_ERROR_INVALID_ARGUMENT);
    CHECK(late.hasError());
    child = replacement.nativeHandle();
    branch.notify("Child");
    CHECK(!late.hasError() && caption.text() == "ready");
}

void relative_sources()
{
    App app(UI_SOFTWARE, true);
    const std::string face = R"(<ControlTemplate xmlns="urn:sunfleck:v1" Class="Test.Face"
        Namespace="urn:scope" TargetType="Button"><Border><TextBlock Text="Test"/></Border></ControlTemplate>)";
    ui_fleck_resource_entry resource{"face.fleck", face.data(), face.size()};
    ui_fleck_diagnostic diagnostic{};
    CHECK(ui_app_register_fleck_resources(app.nativeHandle(), &resource, 1, &diagnostic) == UI_OK);
    app.loadFleck(R"(<Window xmlns="urn:sunfleck:v1" xmlns:f="urn:scope">
        <Button Id="host" Width="42" Template="f:Face"/></Window>)");
    app.openWindow();
    app.poll(0);
    auto host = app.findFleckNode("host");
    auto frame = host.child(UI_VISUAL_TREE, 0);
    auto text = frame.child(UI_VISUAL_TREE, 0);
    const auto square = Binding("Width").relativeSource(RelativeSource::Self);
    auto local = host.setBinding(UI_PROPERTY_HEIGHT, square);
    CHECK(local.isAttached() && host.height() == 42);
    const auto rejects = [](Node node, ui_property target, const Binding& binding) {
        try { node.setBinding(target, binding); }
        catch (const Error& e) { return e.result() == UI_ERROR_INVALID_ARGUMENT; }
        return false;
    };
    CHECK(rejects(host, UI_PROPERTY_WIDTH, square));
    CHECK(rejects(host, UI_PROPERTY_WIDTH, Binding("Height").relativeSource(RelativeSource::Self)));
    CHECK(rejects(host, UI_PROPERTY_HEIGHT, Binding("Width").relativeSource(RelativeSource::TemplatedParent)));
    CHECK(rejects(host, UI_PROPERTY_HEIGHT, Binding("Width").elementName("host").relativeSource(RelativeSource::Self)));
    CHECK(rejects(host, UI_PROPERTY_HEIGHT, Binding("Width").relativeSource(RelativeSource::FindAncestor)));
    CHECK(rejects(host, UI_PROPERTY_HEIGHT, Binding("Width").relativeSource(RelativeSource::Self, "Button")));
    CHECK(local.isAttached());
    frame.setWidth(13);
    auto parent = text.setBinding(UI_PROPERTY_WIDTH, Binding("Width").relativeSource(RelativeSource::TemplatedParent));
    host.setWidth(55);
    CHECK(host.height() == 55 && text.width() == 55 && frame.width() == 13);
    parent.updateTarget();
    local.clear();
    host.setWidth(60);
    CHECK(host.height() == 55 && text.width() == 60);
    auto state = frame.setBinding(UI_PROPERTY_OPACITY, Binding("IsEnabled").relativeSource(RelativeSource::TemplatedParent));
    CHECK(state.isAttached() && !state.hasError() && state.mode() == UI_BIND_ONE_WAY);
    ui_property_source origin{};
    CHECK(ui_node_get_property_source(frame.nativeHandle(), UI_PROPERTY_OPACITY, &origin) == UI_OK);
    CHECK(origin == UI_PROPERTY_SOURCE_BINDING);
    CHECK(BindingOperations::getBindingExpression(frame, UI_PROPERTY_OPACITY)->path() == "IsEnabled");
    host.setEnabled(false);
    app.poll(0);
    CHECK(frame.nativeHandle()->opacity == 0);
    host.setEnabled(true);
    state.updateTarget();
    CHECK(frame.nativeHandle()->opacity == 1);
    auto replaced = frame.setBinding(UI_PROPERTY_OPACITY, Binding("IsPressed").relativeSource(RelativeSource::TemplatedParent));
    state.clear();
    CHECK(!state.isAttached() && replaced.isAttached() && frame.nativeHandle()->opacity == 0);
    replaced.clear();
    CHECK(!BindingOperations::getBindingExpression(frame, UI_PROPERTY_OPACITY));
}

int main()
{
    try {
        events();
        bindings();
        deferred_paths();
        relative_sources();
        App references(UI_SOFTWARE,true);
        references.loadFleck(R"(<Window xmlns="urn:sunfleck:v1"><StackPanel FontSize="26"><TextBox Id="input" Text="One"/><TextBlock Id="label"/></StackPanel></Window>)");
        auto label = references.findFleckNode("label");
        auto byName = label.setBinding(UI_PROPERTY_TEXT,Binding("Text").elementName("input"));
        CHECK(label.text() == "One");
        references.findFleckNode("input").setText("Two");
        CHECK(label.text() == "Two");
        auto ancestor = label.setBinding(UI_PROPERTY_FONT_SIZE,Binding("FontSize").findAncestor("StackPanel"));
        CHECK(ancestor.isAttached() && byName.isAttached());
    } catch (const std::exception& error) {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
}
