#include "components.h"
#include "ui_tree.h"

#include <algorithm>
#include <atomic>
#include <limits>
#include <list>
#include <mutex>
#include <set>
#include <thread>

namespace routed_events {
struct Handler {
    ui_routed_event_id event_id;
    ui_event_phase phase;
    bool listen_handled;
    ui_routed_event_handler callback;
    void* context;
    std::atomic<bool> active{true};
    void (*release)(void*) = nullptr;

    Handler(ui_routed_event_id id, ui_event_phase route, bool handled, ui_routed_event_handler fn, void* data)
        : event_id(id), phase(route), listen_handled(handled), callback(fn), context(data) {}
    ~Handler() { if (release) release(context); }
};

struct Handlers {
    using Entries = std::list<std::shared_ptr<Handler>>;
    const std::thread::id thread = std::this_thread::get_id();
    std::mutex mutex;
    Entries entries;
};

using Names = std::map<std::string, ui_routed_event_id, std::less<>>;
struct Registry {
    Names names;
    std::set<ui_routed_event_id> ids;
    std::map<ui_node_kind, std::shared_ptr<Handlers>> classes;
    unsigned depth = 0;
};
} // namespace routed_events

struct ui_routed_subscription {
    std::weak_ptr<routed_events::Handlers> list;
    std::shared_ptr<routed_events::Handler> handler;
    routed_events::Handlers::Entries::iterator entry;
};

namespace {
using namespace routed_events;

Registry& registry_for(ui_app* app)
{
    auto& state = components::registry(app).routed_events;
    if (!state) state = std::make_shared<Registry>();
    return *state;
}

ui_result register_event(Registry& registry, Names& names, const char* name, ui_routed_event_id* out)
{
    if (auto existing = names.find(name); existing != names.end()) {
        *out = existing->second;
        return UI_OK;
    }
    // Never reuse an event id across Apps, even if their names are identical.
    static std::atomic<ui_routed_event_id> next{1};
    auto id = next.load(std::memory_order_relaxed);
    for (;;) {
        if (id == std::numeric_limits<ui_routed_event_id>::max()) return UI_ERROR_OUT_OF_MEMORY;
        if (next.compare_exchange_weak(id, id + 1, std::memory_order_relaxed)) break;
    }
    registry.ids.insert(id);
    try {
        names.emplace(name, id);
    } catch (...) {
        registry.ids.erase(id);
        throw;
    }
    *out = id;
    return UI_OK;
}

ui_result subscribe(ui_app* app, ui_node* node, ui_node_kind kind, ui_routed_event_id id, ui_event_phase phase,
                    uint32_t listen_handled, ui_routed_event_handler callback, void* context, ui_routed_subscription** out)
{
    if (!out) return UI_ERROR_INVALID_ARGUMENT;
    *out = nullptr;
    if (!app || !callback || listen_handled > 1 || phase < UI_EVENT_PREVIEW || phase > UI_EVENT_BUBBLE ||
        (!node && !ui_node_kind_is_valid(kind))) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status = binding_app_check(app); status != UI_OK) return status;
    auto& registry = components::registry(app).routed_events;
    if (!registry || !registry->ids.contains(id)) return UI_ERROR_INVALID_ARGUMENT;
    try {
        auto& list = node ? node->routed_handlers : registry->classes[kind];
        if (!list) list = std::make_shared<Handlers>();
        auto token = std::make_unique<ui_routed_subscription>();
        token->list = list;
        token->handler = std::make_shared<Handler>(id, phase, listen_handled != 0, callback, context);
        // A stable position keeps registration order and removes a subscription
        // in constant time, even during a nested raise.
        std::lock_guard guard(list->mutex);
        token->entry = list->entries.insert(list->entries.end(), token->handler);
        *out = token.release();
        return UI_OK;
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
}

struct DispatchScope {
    ui_app* app;
    Registry& registry;
    bool previous;
    ui_model* model;
    DispatchScope(ui_app* owner, Registry& state, ui_model* payload)
        : app(owner), registry(state), previous(async_app_set_dispatching(owner, true)), model(payload)
    {
        ++registry.depth;
        if (model) ++model->callbacks;
    }
    ~DispatchScope()
    {
        if (model) --model->callbacks;
        --registry.depth;
        async_app_set_dispatching(app, previous);
    }
};

struct Delivery {
    ui_node* sender;
    std::weak_ptr<Handlers> lifetime;
    std::weak_ptr<Handler> handler;
};
} // namespace

ui_result ui_app_register_routed_event(ui_app* app, const char* name, ui_routed_event_id* out)
{
    if (!name || !out || !fleck::valid_model_name(name)) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status = binding_app_check(app); status != UI_OK) return status;
    try {
        auto& registry = registry_for(app);
        return register_event(registry, registry.names, name, out);
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
}

ui_result ui_component_get_routed_event(ui_component* component, const char* name, ui_routed_event_id* out)
{
    if (!component || !component->host || !name || !out) return UI_ERROR_INVALID_ARGUMENT;
    auto* app = component->host->owner;
    if (auto status = binding_app_check(app); status != UI_OK) return status;
    if (component->destroyed) return UI_ERROR_INVALID_STATE;
    auto& type = *component->type;
    if (std::find(type.events.begin(), type.events.end(), name) == type.events.end()) return UI_ERROR_INVALID_ARGUMENT;
    try {
        return register_event(registry_for(app), type.routed_events, name, out);
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
}

ui_result ui_node_add_handler(ui_node* node, ui_routed_event_id id, ui_event_phase phase, uint32_t listen_handled,
                              ui_routed_event_handler handler, void* context, ui_routed_subscription** out)
{
    return subscribe(node ? node->owner : nullptr, node, UI_STACK_PANEL, id, phase, listen_handled, handler, context, out);
}

ui_result ui_app_register_class_handler(ui_app* app, ui_node_kind kind, ui_routed_event_id id, ui_event_phase phase,
                                        uint32_t listen_handled, ui_routed_event_handler handler, void* context,
                                        ui_routed_subscription** out)
{
    return subscribe(app, nullptr, kind, id, phase, listen_handled, handler, context, out);
}

ui_result ui_routed_subscription_destroy(ui_routed_subscription* token)
{
    if (!token) return UI_OK;
    if (auto list = token->list.lock()) {
        // Scoped subscriptions may be dropped during painting or teardown.
        // Removing a handler touches no layout or application state.
        if (list->thread != std::this_thread::get_id()) return UI_ERROR_WRONG_THREAD;
    }
    ui_routed_subscription_release(token, nullptr);
    return UI_OK;
}

void ui_routed_subscription_release(ui_routed_subscription* token, void (*release)(void*))
{
    if (!token) return;
    token->handler->release = release;
    token->handler->active.store(false, std::memory_order_release);
    if (auto list = token->list.lock()) {
        std::lock_guard guard(list->mutex);
        list->entries.erase(token->entry);
    }
    // The token and any active dispatches hold the last strong references.
    // Never run the context destructor or a user callback under the list lock.
    delete token;
}

ui_result ui_node_raise_event(ui_node* source, ui_routed_event_id id, const ui_binding_value* value, uint32_t* handled)
{
    if (handled) *handled = 0;
    if (!source) return UI_ERROR_INVALID_ARGUMENT;
    auto* app = source->owner;
    if (auto status = binding_app_check(app); status != UI_OK) return status;
    const auto& registry = components::registry(app).routed_events;
    if (!registry || !registry->ids.contains(id)) return UI_ERROR_INVALID_ARGUMENT;
    if (registry->depth >= 64) return UI_ERROR_INVALID_STATE;
    try {
        BindingValue payload;
        if (value) {
            if (auto status = binding_copy_value(*value, payload, value->kind); status != UI_OK) return status;
            if ((value->kind == UI_VALUE_MODEL && value->model && value->model->owner != app) ||
                (value->kind == UI_VALUE_COMMAND && value->command && value->command->owner != app))
                return UI_ERROR_INVALID_ARGUMENT;
        }

        // Neither a reparent nor a newly subscribed handler changes this raise.
        // Keep subscriptions weak so removing them takes effect immediately.
        std::vector<ui_node*> route;
        for (auto* node = source; node; node = node->inheritance_parent()) route.push_back(node);
        std::vector<Delivery> deliveries;
        auto collect = [&](ui_node* sender, ui_event_phase phase) {
            auto append = [&](const std::shared_ptr<Handlers>& list) {
                if (!list) return;
                std::lock_guard guard(list->mutex);
                for (const auto& entry : list->entries) {
                    if (entry->event_id != id || entry->phase != phase) continue;
                    if (!sender->routed_handlers) sender->routed_handlers = std::make_shared<Handlers>();
                    deliveries.push_back({sender, sender->routed_handlers, entry});
                }
            };
            if (auto it = registry->classes.find(sender->public_kind()); it != registry->classes.end()) append(it->second);
            append(sender->routed_handlers);
        };
        for (auto it = route.rbegin(); it != route.rend(); ++it) collect(*it, UI_EVENT_PREVIEW);
        collect(source, UI_EVENT_DIRECT);
        for (auto* sender : route) collect(sender, UI_EVENT_BUBBLE);
        if (deliveries.empty()) return UI_OK;
        if (!source->routed_handlers) source->routed_handlers = std::make_shared<Handlers>();
        const std::weak_ptr<Handlers> lifetime = source->routed_handlers;
        DispatchScope scope(app, *registry, value && value->kind == UI_VALUE_MODEL ? value->model : nullptr);
        ui_routed_event_args args{source, id, UI_EVENT_PREVIEW, 0, value ? &payload.value : nullptr};
        for (const auto& delivery : deliveries) {
            if (lifetime.expired()) break;
            auto entry = delivery.handler.lock();
            if (!entry || !entry->active.load(std::memory_order_acquire) || delivery.lifetime.expired() ||
                (args.handled && !entry->listen_handled)) continue;
            args.phase = entry->phase;
            if (entry->callback(delivery.sender, &args, entry->context)) args.handled = 1;
        }
        if (handled) *handled = args.handled;
        return UI_OK;
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
      catch (...) { return UI_ERROR_INVALID_STATE; }
}
