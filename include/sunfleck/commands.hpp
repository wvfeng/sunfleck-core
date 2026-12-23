#pragma once
#include <sunfleck/notifications.hpp>
#include <variant>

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

// FleckPage starts this worker through the native single-flight dispatcher.
// Predicates are queried on the UI thread, never on the worker.
class AsyncRelayCommand final : public ICommand {
public:
    using Worker = std::function<void(const CommandParameter&, CancellationToken)>;
    explicit AsyncRelayCommand(Worker worker, Predicate can = {}) : worker_(std::move(worker)), can_(std::move(can)) {}
    bool canExecute(const CommandParameter& parameter = {}) const override {
        return worker_ && !std::holds_alternative<ui_model*>(parameter) && (!can_ || can_(parameter));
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
