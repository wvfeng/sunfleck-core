#include <sunfleck/components.hpp>
#include <cstdio>
#include <optional>
#include <stdexcept>
#include <thread>
#include <vector>

using namespace sunfleck;
#define CHECK(expr) do { if (!(expr)) throw std::runtime_error(std::to_string(__LINE__) + ": " #expr); } while (false)

static void route_and_mutation()
{
    App app(UI_SOFTWARE, true);
    auto root = app.createNode(UI_STACK_PANEL);
    auto old_parent = app.createNode(UI_STACK_PANEL);
    auto new_parent = app.createNode(UI_STACK_PANEL);
    auto source = app.createNode(UI_BUTTON);
    root.append(old_parent);
    root.append(new_parent);
    old_parent.append(source);
    app.setRoot(root);
    const auto saved = app.registerRoutedEvent("Order.Saved");
    CHECK(saved == app.registerRoutedEvent("Order.Saved"));
    auto other = app.registerRoutedEvent("Order.Cancelled");
    CHECK(other != saved);

    std::string trace, text = "abc";
    bool initial = true;
    std::optional<RoutedSubscription> late, direct;
    auto preview = root.addHandler(saved, UI_EVENT_PREVIEW, [&](Node sender, const RoutedEventArgs& e) {
        CHECK(sender.nativeHandle() == root.nativeHandle() && e.source.nativeHandle() == source.nativeHandle());
        CHECK(e.phase == UI_EVENT_PREVIEW && e.event == saved && !e.handled);
        trace += 'P';
        if (initial) {
            source.moveTo(new_parent);
            late.emplace(root.addHandler(saved, UI_EVENT_BUBBLE, [&](Node, const RoutedEventArgs&) {
                trace += 'L';
                return false;
            }));
            text[0] = 'z';
        }
        return false;
    });
    auto cls = app.registerClassHandler(UI_BUTTON, saved, UI_EVENT_DIRECT, [&](Node, const RoutedEventArgs&) {
        trace += 'C';
        return false;
    });
    direct.emplace(source.addHandler(saved, UI_EVENT_DIRECT, [&](Node, const RoutedEventArgs& e) {
        CHECK(e.value && e.value->kind == UI_VALUE_STRING && std::string(e.value->string) == "abc");
        trace += 'D';
        direct.reset();
        return false;
    }));
    auto old = old_parent.addHandler(saved, UI_EVENT_BUBBLE, [&](Node, const RoutedEventArgs&) {
        trace += 'O';
        return true;
    });
    auto current = new_parent.addHandler(saved, UI_EVENT_BUBBLE, [&](Node, const RoutedEventArgs&) {
        trace += 'N';
        return false;
    });
    auto skipped = root.addHandler(saved, UI_EVENT_BUBBLE, [&](Node, const RoutedEventArgs&) {
        trace += 'R';
        return false;
    });
    auto observer = root.addHandler(saved, UI_EVENT_BUBBLE, [&](Node, const RoutedEventArgs& e) {
        CHECK(e.handled == initial && e.phase == UI_EVENT_BUBBLE);
        trace += 'A';
        return false;
    }, true);
    ui_binding_value value{};
    value.kind = UI_VALUE_STRING;
    value.string = text.c_str();
    CHECK(source.raiseEvent(saved, &value));
    CHECK(trace == "PCDOA");
    trace.clear();
    initial = false;
    CHECK(!source.raiseEvent(saved));
    CHECK(trace == "PCNRAL");
    CHECK(!source.raiseEvent(other) && trace == "PCNRAL");
    source.detach();
    trace.clear();
    CHECK(!source.raiseEvent(saved) && trace == "C");
}

static void repeated_subscriptions()
{
    App app(UI_SOFTWARE, true);
    auto source = app.createNode(UI_BUTTON);
    const auto event = app.registerRoutedEvent("Order.Repeated");
    std::vector<int> seen;
    for (int cycle = 0; cycle < 4; ++cycle) {
        CHECK(app.registerRoutedEvent("Order.Repeated") == event);
        std::vector<RoutedSubscription> tokens;
        for (int i = 0; i < 512; ++i) {
            auto record = [&, i](Node, const RoutedEventArgs&) { seen.push_back(i); return false; };
            tokens.push_back(i % 2 ? source.addHandler(event, UI_EVENT_DIRECT, record)
                                   : app.registerClassHandler(UI_BUTTON, event, UI_EVENT_DIRECT, record));
        }
        for (size_t i = 0; i < tokens.size(); i += 3) tokens[i].reset();
        CHECK(!source.raiseEvent(event));
        size_t index = 0;
        for (int parity : {0, 1}) for (int i = parity; i < 512; i += 2)
            if (i % 3) CHECK(index < seen.size() && seen[index++] == i);
        CHECK(index == seen.size());
        tokens.clear();
        seen.clear();
        CHECK(!source.raiseEvent(event) && seen.empty());
    }
}

static void worker_destruction()
{
    std::optional<RoutedSubscription> retained;
    std::weak_ptr<int> reference;
    {
        App app(UI_SOFTWARE, true);
        auto source = app.createNode(UI_BUTTON);
        const auto event = app.registerRoutedEvent("Worker.Release");
        auto marker = std::make_shared<int>(0);
        reference = marker;
        retained.emplace(source.addHandler(event, UI_EVENT_DIRECT, [&, marker](Node, const RoutedEventArgs&) {
            CHECK(++*marker == 1);
            // Joining here must not deadlock. The handler still uses its captures.
            std::thread worker([&] { retained.reset(); });
            worker.join();
            CHECK(!reference.expired() && *marker == 1);
            CHECK(!source.raiseEvent(event));
            return true;
        }));
        marker.reset();
        ui_result status = UI_OK;
        std::thread worker([&] {
            try { retained->reset(); }
            catch (const Error& error) { status = error.result(); }
        });
        worker.join();
        CHECK(status == UI_ERROR_WRONG_THREAD);
        CHECK(source.raiseEvent(event) && reference.expired());
        CHECK(!source.raiseEvent(event));

        marker = std::make_shared<int>(1);
        reference = marker;
        retained.emplace(app.registerClassHandler(UI_BUTTON, event, UI_EVENT_DIRECT,
            [marker](Node, const RoutedEventArgs&) { return *marker == 1; }));
    }
    std::thread worker([&] { retained.reset(); });
    worker.join();
    CHECK(reference.expired());
}

static void lifetime_and_errors()
{
    ui_routed_subscription* retained = nullptr;
    {
        App app(UI_SOFTWARE, true), other(UI_SOFTWARE, true);
        auto node = app.createNode(UI_BUTTON);
        const auto event = app.registerRoutedEvent("Click");
        const auto other_event = other.registerRoutedEvent("Click");
        CHECK(event != other_event);
        CHECK(ui_node_raise_event(node.nativeHandle(), other_event.id, nullptr, nullptr) == UI_ERROR_INVALID_ARGUMENT);
        ui_routed_event_id id = 0;
        CHECK(ui_app_register_routed_event(app.nativeHandle(), "Bad..Name", &id) == UI_ERROR_INVALID_ARGUMENT);
        auto handler = [](ui_node*, const ui_routed_event_args*, void*) -> int { return 0; };
        CHECK(ui_node_add_handler(node.nativeHandle(), event.id, UI_EVENT_BUBBLE, 2, handler, nullptr, &retained)
            == UI_ERROR_INVALID_ARGUMENT && !retained);
        CHECK(ui_node_add_handler(node.nativeHandle(), event.id, UI_EVENT_BUBBLE, 0, handler, nullptr, &retained) == UI_OK);
        ui_result status = UI_OK, release = UI_OK;
        std::thread worker([&] {
            status = ui_node_raise_event(node.nativeHandle(), event.id, nullptr, nullptr);
            release = ui_routed_subscription_destroy(retained);
        });
        worker.join();
        CHECK(status == UI_ERROR_WRONG_THREAD && release == UI_ERROR_WRONG_THREAD);

        int calls = 0;
        std::optional<RoutedSubscription> removed;
        auto first = node.addHandler(event, UI_EVENT_DIRECT, [&](Node sender, const RoutedEventArgs&) {
            if (++calls == 1) {
                removed.reset();
                CHECK(!sender.raiseEvent(event));
            }
            return false;
        });
        removed.emplace(node.addHandler(event, UI_EVENT_DIRECT, [&](Node, const RoutedEventArgs&) {
            calls += 100;
            return false;
        }));
        CHECK(!node.raiseEvent(event) && calls == 2);
        auto invalid = node.addHandler(event, UI_EVENT_BUBBLE, [](Node, const RoutedEventArgs&) -> bool {
            throw std::runtime_error("callback");
        });
        CHECK(ui_node_raise_event(node.nativeHandle(), event.id, nullptr, nullptr) == UI_ERROR_INVALID_STATE);
        invalid.reset();
        CHECK(!node.raiseEvent(event));
    }
    CHECK(ui_routed_subscription_destroy(retained) == UI_OK);
}

static void component_bridge()
{
    App app(UI_SOFTWARE, true);
    constexpr char card[] = R"(<UserControl xmlns="urn:sunfleck:v1" Namespace="urn:cards" Class="Demo.Card">
        <StackPanel><TextBlock Text="Card"/><ContentPresenter/></StackPanel>
    </UserControl>)";
    ui_fleck_resource_entry resource{"card.fleck", card, sizeof(card) - 1};
    CHECK(ui_app_register_fleck_resources(app.nativeHandle(), &resource, 1, nullptr) == UI_OK);
    const char* names[] = {"Changed"};
    ui_component_type type{};
    type.struct_size = sizeof(type);
    type.version = UI_COMPONENT_TYPE_VERSION;
    type.namespace_uri = "urn:cards";
    type.name = "Card";
    type.events = names;
    type.event_count = 1;
    CHECK(ui_app_register_component_type(app.nativeHandle(), &type) == UI_OK);
    app.loadFleck(R"(<Window xmlns="urn:sunfleck:v1" xmlns:c="urn:cards"><StackPanel Id="panel">
        <c:Card Id="first"><Button Id="supplied"/></c:Card><c:Card Id="second"/>
    </StackPanel></Window>)");
    auto root = app.findFleckNode("panel");
    FrameworkElement first(app.findFleckNode("first")), second(app.findFleckNode("second"));
    const auto changed = first.getRoutedEvent("Changed");
    CHECK(changed == second.getRoutedEvent("Changed") && changed != app.registerRoutedEvent("Changed"));
    std::string trace;
    auto local = first.subscribe("Changed", [&](FrameworkElement, const ui_binding_value*) { trace += 'L'; });
    auto routed = root.addHandler(changed, UI_EVENT_BUBBLE, [&](Node, const RoutedEventArgs& e) {
        CHECK(e.value && e.value->kind == UI_VALUE_INT && e.value->integer == 42);
        trace += 'B';
        return false;
    });
    first.raise("Changed", 42);
    second.raise("Changed", 42);
    CHECK(trace == "LBB");

    auto host = first.node();
    auto frame = host.child(UI_VISUAL_TREE, 0);
    auto part = frame.child(UI_VISUAL_TREE, 0);
    auto presenter = frame.child(UI_VISUAL_TREE, 1);
    auto supplied = app.findFleckNode("supplied");
    CHECK(!frame.parent(UI_LOGICAL_TREE).nativeHandle());
    CHECK(supplied.parent(UI_VISUAL_TREE).nativeHandle() == presenter.nativeHandle());
    CHECK(supplied.parent(UI_LOGICAL_TREE).nativeHandle() == host.nativeHandle());

    const auto tapped = app.registerRoutedEvent("Card.Tapped");
    auto* source = part.nativeHandle();
    auto listen = [&](Node node, ui_event_phase phase, char mark) {
        return node.addHandler(tapped, phase, [&, node, mark](Node sender, const RoutedEventArgs& e) {
            CHECK(sender.nativeHandle() == node.nativeHandle() && e.source.nativeHandle() == source);
            trace += mark;
            return false;
        });
    };
    auto preview = listen(host, UI_EVENT_PREVIEW, 'P');
    auto slot = listen(presenter, UI_EVENT_BUBBLE, 'S');
    auto inside = listen(frame, UI_EVENT_BUBBLE, 'F');
    auto owner = listen(host, UI_EVENT_BUBBLE, 'H');
    auto outside = listen(root, UI_EVENT_BUBBLE, 'R');
    // Internal parts reach the component host through their visual ancestors.
    trace.clear();
    CHECK(!part.raiseEvent(tapped) && trace == "PFHR");
    // Projected content routes directly to its logical owner, skipping the frame.
    trace.clear();
    source = supplied.nativeHandle();
    CHECK(!supplied.raiseEvent(tapped) && trace == "PHR");
}

int main() try
{
    route_and_mutation();
    repeated_subscriptions();
    worker_destruction();
    lifetime_and_errors();
    component_bridge();
    return 0;
} catch (const std::exception& error) {
    std::fprintf(stderr, "Routed events: %s\n", error.what());
    return 1;
}
