#pragma once
#include <sunfleck/ui.hpp>
#include <concepts>
#include <functional>
#include <set>
#include <exception>
#include <map>
#include <memory>
#include <string_view>
#include <utility>
#include <vector>

namespace sunfleck {
using PropertyChangedHandler = std::function<void(std::string_view)>;

class PropertyChangedConnection {
public:
    PropertyChangedConnection() = default;
    explicit PropertyChangedConnection(std::function<void()> disconnect) : disconnect_(std::move(disconnect)) {}
    PropertyChangedConnection(PropertyChangedConnection&& other) noexcept : disconnect_(std::exchange(other.disconnect_, {})) {}
    PropertyChangedConnection& operator=(PropertyChangedConnection&& other) noexcept
    {
        if (this != &other) { reset(); disconnect_ = std::exchange(other.disconnect_, {}); }
        return *this;
    }
    PropertyChangedConnection(const PropertyChangedConnection&) = delete;
    PropertyChangedConnection& operator=(const PropertyChangedConnection&) = delete;
    ~PropertyChangedConnection() { reset(); }
    void reset() noexcept { if (auto disconnect = std::exchange(disconnect_, {})) { disconnect(); } }
private:
    std::function<void()> disconnect_;
};

// Use each event on its model's thread. Copies/snapshots never copy observers; assignment preserves
// the destination's subscriptions when an async model snapshot is committed.
namespace detail {
template<class Handler> class ChangeEvent {
protected:
    struct State {
        size_t next = 0;
        std::map<size_t, Handler> handlers;
        std::vector<PropertyChangedConnection> dependencies;
    };
public:
    ChangeEvent() = default;
    ChangeEvent(const ChangeEvent&) {}
    ChangeEvent(ChangeEvent&&) {}
    ChangeEvent& operator=(const ChangeEvent&) noexcept { return *this; }
    ChangeEvent& operator=(ChangeEvent&&) noexcept { return *this; }
    PropertyChangedConnection subscribe(Handler handler)
    {
        if (!handler) { throw Error(UI_ERROR_INVALID_ARGUMENT); }
        const auto key = state_->next++;
        PropertyChangedConnection result([weak = std::weak_ptr<State>(state_), key] {
            if (auto state = weak.lock()) { state->handlers.erase(key); }
        });
        state_->handlers.emplace(key, std::move(handler));
        return result;
    }
    bool empty() const noexcept { return state_->handlers.empty(); }
    template<class Args> void publish(const Args& args)
    {
        // Snapshot IDs, not callbacks: a preceding handler may unsubscribe another.
        dispatch(state_, args);
    }
protected:
    template<class Args> static void dispatch(std::shared_ptr<State> state, const Args& args)
    {
        std::vector<size_t> ids;
        for (const auto& [id, handler] : state->handlers) { (void)handler; ids.push_back(id); }
        for (auto id : ids) {
            auto found = state->handlers.find(id);
            if (found != state->handlers.end()) { auto handler = found->second; handler(args); }
        }
    }
    std::shared_ptr<State> state_ = std::make_shared<State>();
};

// A batch is local to the calling thread. Queue weak targets, never the
// address of a field: rows can be removed before the batch is drained.
struct NotificationBatch {
    std::vector<std::function<void()>> queue;
    std::map<std::weak_ptr<void>,std::set<std::string>,std::owner_less<>> pending;
    static inline thread_local NotificationBatch* current = nullptr;
};
}

template<class F> void batchUpdate(F&& change)
{
    using Batch = detail::NotificationBatch;
    if (Batch::current) { std::forward<F>(change)(); return; }
    Batch batch;
    struct Reset { ~Reset() { Batch::current = nullptr; } } reset;
    Batch::current = &batch;
    std::exception_ptr failure;
    try { std::forward<F>(change)(); }
    catch (...) { failure = std::current_exception(); }
    // Observers may queue computed properties and command invalidations.
    for (size_t i = 0; i < batch.queue.size(); ++i) {
        auto notify = std::move(batch.queue[i]);
        try { notify(); }
        catch (...) { if (!failure) failure = std::current_exception(); }
    }
    if (failure) std::rethrow_exception(failure);
}

class PropertyChangedEvent : public detail::ChangeEvent<PropertyChangedHandler> {
public:
    void notify(std::string_view path = {}) {
        auto* batch = detail::NotificationBatch::current;
        if (!batch) { publish(path); return; }
        std::weak_ptr<State> target = state_;
        auto& names = batch->pending[target];
        if (names.contains("")) return;
        if (path.empty()) names.clear();
        if (!names.emplace(path).second) return;
        batch->queue.emplace_back([batch,target,name = std::string(path)] {
            if (!batch->pending.at(target).erase(name)) return;
            if (auto state = target.lock()) dispatch(std::move(state),std::string_view(name));
        });
    }
    void retain(PropertyChangedConnection connection) {
        state_->dependencies.push_back(std::move(connection));
    }
};

template<class T>
concept NotifiesPropertyChanged = requires(T& model, PropertyChangedHandler handler) {
    { model.subscribePropertyChanged(std::move(handler)) } -> std::same_as<PropertyChangedConnection>;
};

template<class T>
concept INotifyPropertyChanged = NotifiesPropertyChanged<T>;

enum class CollectionChangedAction { Add, Remove, Replace, Move, Reset };

// Ranges refer to the sequence before and after the operation respectively.
// Move preserves identity. Reset invalidates all ranges. Unused fields are zero.
// Weak references avoid extending row lifetimes when a listener stores the event.
// Lock during delivery to keep an entity beyond the callback.
class ChangedItems {
    template<class T> inline static const char type = 0;
    const void* type_ = nullptr;
    std::vector<std::weak_ptr<const void>> items_;
public:
    size_t size() const noexcept { return items_.size(); }
    template<class T> std::shared_ptr<const T> get(size_t at) const {
        if (type_ != &type<T>) { throw Error(UI_ERROR_INVALID_ARGUMENT); }
        return std::static_pointer_cast<const T>(items_.at(at).lock());
    }
    template<class T> void append(const std::shared_ptr<T>& item) {
        if (type_ && type_ != &type<T>) { throw Error(UI_ERROR_INVALID_ARGUMENT); }
        type_ = &type<T>;
        items_.emplace_back(item);
    }
};
struct CollectionChangedEventArgs {
    CollectionChangedAction action = CollectionChangedAction::Reset;
    size_t oldIndex = 0, oldCount = 0;
    size_t newIndex = 0, newCount = 0;
    ChangedItems oldItems, newItems;
    static constexpr CollectionChangedEventArgs add(size_t index, size_t count = 1)
    { return {CollectionChangedAction::Add, 0, 0, index, count}; }
    static constexpr CollectionChangedEventArgs remove(size_t index, size_t count = 1)
    { return {CollectionChangedAction::Remove, index, count}; }
    static constexpr CollectionChangedEventArgs replace(size_t index, size_t removed = 1, size_t added = 1)
    { return {CollectionChangedAction::Replace, index, removed, index, added}; }
    static constexpr CollectionChangedEventArgs move(size_t from, size_t to, size_t count = 1)
    { return {CollectionChangedAction::Move, from, count, to, count}; }
    static constexpr CollectionChangedEventArgs reset() { return {}; }
};
using CollectionChangedHandler = std::function<void(const CollectionChangedEventArgs&)>;
using CollectionChangedConnection = PropertyChangedConnection;
class CollectionChangedEvent : public detail::ChangeEvent<CollectionChangedHandler> {
public:
    void notify(const CollectionChangedEventArgs& change) { publish(change); }
};
template<class T>
concept INotifyCollectionChanged = requires(T& collection, CollectionChangedHandler handler) {
    { collection.subscribeCollectionChanged(std::move(handler)) } -> std::same_as<CollectionChangedConnection>;
};

class ObservableObject {
public:
    [[nodiscard]] PropertyChangedConnection subscribePropertyChanged(PropertyChangedHandler handler)
    { return changes_.subscribe(std::move(handler)); }
protected:
    // Declare the inputs of a read-only getter once in the model constructor.
    template<INotifyPropertyChanged... Inputs> requires (sizeof...(Inputs) > 0)
    void dependsOn(std::string name, Inputs&... inputs) {
        auto connect = [this,&name](auto& input) {
            changes_.retain(input.subscribePropertyChanged([this,name](auto) { notifyPropertyChanged(name); }));
        };
        (connect(inputs), ...);
    }
    void dependsOn(std::string name, std::string source) {
        if (name.empty() || source.empty()) throw Error(UI_ERROR_INVALID_ARGUMENT);
        dependents_[std::move(source)].insert(std::move(name));
    }
    void notifyPropertyChanged(std::string_view name = {}) {
        if (name.empty() || dependents_.empty()) { changes_.notify(name); return; }
        std::vector<std::string> paths{std::string(name)};
        std::set<std::string> visited{paths.front()};
        for (size_t i = 0; i < paths.size(); ++i) {
            if (auto it = dependents_.find(paths[i]); it != dependents_.end()) {
                for (const auto& next : it->second) if (visited.insert(next).second) paths.push_back(next);
            }
        }
        for (const auto& path : paths) changes_.notify(path);
    }
    template<class T, class U>
    bool setProperty(T& field, U&& value, std::string_view name)
    {
        if (field == value) { return false; }
        field = std::forward<U>(value);
        notifyPropertyChanged(name);
        return true;
    }
private:
    PropertyChangedEvent changes_;
    std::map<std::string,std::set<std::string>> dependents_;
};

// Each field owns its listeners. Adapters supply the complete path at subscription
// time, so a standalone field needs neither a model base nor a back pointer.
template<class T>
class ObservableProperty : public ObservableObject {
public:
    using value_type = T;
    ObservableProperty() = default;
    ObservableProperty(T value) : value_(std::move(value)) {}
    ObservableProperty(const ObservableProperty&) = default;
    ObservableProperty(ObservableProperty&&) = default;
    ObservableProperty& operator=(const ObservableProperty& other) { return *this = other.value_; }
    ObservableProperty& operator=(ObservableProperty&& other)
    {
        if (this != &other) { *this = std::move(other.value_); }
        return *this;
    }
    ObservableProperty& operator=(T value)
    {
        setProperty(value_, std::move(value), {});
        return *this;
    }
    const T& value() const noexcept { return value_; }
    operator const T&() const noexcept { return value_; }
    bool operator==(const ObservableProperty& other) const { return value_ == other.value_; }
private:
    T value_{};
};

namespace detail {
template<class T> inline constexpr bool observableProperty = false;
template<class T> inline constexpr bool observableProperty<ObservableProperty<T>> = true;
}
}
