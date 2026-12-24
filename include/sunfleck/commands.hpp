#pragma once
#include <sunfleck/notifications.hpp>
#include <variant>
#include <limits>

namespace sunfleck {
// Scalar arguments own their storage. Model handles are borrowed on the UI thread.
using CommandParameter = std::variant<std::monostate, std::string, bool, int64_t, double, ui_model*>;
inline CommandParameter commandParameter(const ui_binding_value* value)
{
    if (!value) return {};
    switch (value->kind) {
    case UI_VALUE_STRING: return std::string(value->string);
    case UI_VALUE_BOOL: return value->integer != 0;
    case UI_VALUE_INT: return value->integer;
    case UI_VALUE_DOUBLE: return value->number;
    case UI_VALUE_MODEL: if (value->model) return value->model; return {};
    default: throw Error(UI_ERROR_INVALID_ARGUMENT);
    }
}

class ICommand {
public:
    using Predicate = std::function<bool(const CommandParameter&)>;
    virtual ~ICommand() = default;
    virtual bool canExecute(const CommandParameter& parameter = {}) const = 0;
    virtual void execute(const CommandParameter& parameter = {}, CancellationToken token = {}) = 0;
    [[nodiscard]] PropertyChangedConnection subscribeCanExecuteChanged(std::function<void()> handler) {
        return changes_.subscribe([handler = std::move(handler)](auto) { handler(); });
    }
    void notifyCanExecuteChanged() { changes_.notify(); }
    template<INotifyPropertyChanged T>
    void dependsOn(T& source, std::string name = {}) {
        dependencies_.push_back(source.subscribePropertyChanged([this,name = std::move(name)](auto path) {
            if (name.empty() || path.empty() || name == path) notifyCanExecuteChanged();
        }));
    }
    template<INotifyCollectionChanged T>
    void dependsOn(T& source) {
        dependencies_.push_back(source.subscribeCollectionChanged([this](const auto&) { notifyCanExecuteChanged(); }));
    }
protected:
    ICommand() = default;
    ICommand(const ICommand&) = delete;
    ICommand& operator=(const ICommand&) = delete;
private:
    PropertyChangedEvent changes_;
    std::vector<PropertyChangedConnection> dependencies_;
};

class RelayCommand final : public ICommand {
public:
    using Action = std::function<void(const CommandParameter&)>;
    explicit RelayCommand(Action execute, Predicate can = {}) : action_(std::move(execute)), can_(std::move(can)) {}
    explicit RelayCommand(std::function<void()> execute, std::function<bool()> can = {})
        : RelayCommand([execute = std::move(execute)](const auto&) { execute(); },
                       [can = std::move(can)](const auto&) { return !can || can(); }) {}
    bool canExecute(const CommandParameter& parameter = {}) const override {
        return action_ && (!can_ || can_(parameter));
    }
    void execute(const CommandParameter& parameter = {}, CancellationToken = {}) override {
        if (canExecute(parameter)) action_(parameter);
    }
private:
    Action action_;
    Predicate can_;
};

// Keep the legacy, non-template sunfleck::RelayCommand usable as a member.
namespace mvvm {
template<class T> class RelayCommand final : public ICommand {
    static_assert(std::same_as<T,std::remove_cvref_t<T>>, "Use an unqualified command parameter type");
public:
    using Action = std::function<void(T&)>;
    using Condition = std::function<bool(const T&)>;
    explicit RelayCommand(Action action, Condition can = {})
        requires (std::is_arithmetic_v<T> || std::same_as<T,std::string> || std::same_as<T,std::string_view>)
        : action_(std::move(action)), can_(std::move(can)) {}

    // Resolve only rows belonging to this source. Pin the entity for the
    // duration of the call, even when the action deletes its own row.
    template<class Source> requires requires(Source& source, ui_model* row) {
        { source.resolveRow(row) } -> std::same_as<std::shared_ptr<T>>;
    }
    RelayCommand(Source& source, Action action, Condition can = {})
        : action_(std::move(action)), can_(std::move(can)),
          resolve_([&source](ui_model* row) { return source.resolveRow(row); }) {}

    bool canExecute(const CommandParameter& parameter = {}) const override { return apply(parameter,false); }
    void execute(const CommandParameter& parameter = {}, CancellationToken = {}) override { apply(parameter,true); }
private:
    bool apply(const CommandParameter& value, bool run) const {
        auto invoke = [&](T& item) {
            if (!action_ || (can_ && !can_(item))) return false;
            if (run) action_(item);
            return true;
        };
        if (resolve_) {
            auto* handle = std::get_if<ui_model*>(&value);
            if (!handle || !*handle) return false;
            auto item = resolve_(*handle);
            return item && invoke(*item);
        }
        if constexpr (std::same_as<T,std::string> || std::same_as<T,std::string_view>) {
            if (auto* s = std::get_if<std::string>(&value)) { T item(*s); return invoke(item); }
        } else if constexpr (std::same_as<T,bool>) {
            if (auto* b = std::get_if<bool>(&value)) { T item = *b; return invoke(item); }
        } else if constexpr (std::integral<T>) {
            if (auto* n = std::get_if<int64_t>(&value); n && std::in_range<T>(*n)) {
                T item = static_cast<T>(*n);
                return invoke(item);
            }
        } else if constexpr (std::floating_point<T>) {
            if (auto* n = std::get_if<double>(&value); n && *n >= std::numeric_limits<T>::lowest() &&
                    *n <= std::numeric_limits<T>::max()) {
                T item = static_cast<T>(*n);
                return invoke(item);
            }
        }
        return false;
    }
    Action action_;
    Condition can_;
    std::function<std::shared_ptr<T>(ui_model*)> resolve_;
};
}

// FleckPage starts this worker through the native single-flight dispatcher.
// Predicates are queried on the UI thread, never on the worker.
class AsyncRelayCommand final : public ICommand, public ObservableObject {
    template<class> friend class FleckPage;
    bool running_ = false;
    std::string error_;
    void setRunning(bool running, std::exception_ptr failure = {}) {
        std::string message;
        if (failure) {
            try { std::rethrow_exception(failure); }
            catch (const std::exception& e) { message = e.what(); }
            catch (...) { message = "Unknown command error"; }
        }
        batchUpdate([&] {
            setProperty(error_,std::move(message),"Error");
            setProperty(running_,running,"IsRunning");
            CancelCommand.notifyCanExecuteChanged();
            notifyCanExecuteChanged();
        });
    }
public:
    using ICommand::dependsOn;
    bool IsRunning() const noexcept { return running_; }
    const std::string& Error() const noexcept { return error_; }
    RelayCommand CancelCommand{[this] { cancel(); }, [this] { return running_; }};
    using Worker = std::function<void(const CommandParameter&, CancellationToken)>;
    explicit AsyncRelayCommand(Worker worker, Predicate can = {}) : worker_(std::move(worker)), can_(std::move(can)) {}
    bool canExecute(const CommandParameter& parameter = {}) const override {
        return !running_ && worker_ && !std::holds_alternative<ui_model*>(parameter) && (!can_ || can_(parameter));
    }
    void execute(const CommandParameter& parameter = {}, CancellationToken token = {}) override {
        token.throwIfCancelled();
        worker_(parameter, token);
    }
    void cancel() { cancellation_.notify(); }
    [[nodiscard]] PropertyChangedConnection subscribeCancellation(std::function<void()> cancel) {
        return cancellation_.subscribe([cancel = std::move(cancel)](auto) { cancel(); });
    }
private:
    Worker worker_;
    Predicate can_;
    PropertyChangedEvent cancellation_;
};
}
