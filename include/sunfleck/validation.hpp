#pragma once
#include <sunfleck/notifications.hpp>

namespace sunfleck {
template<class T>
concept INotifyDataErrorInfo = requires(T& model, PropertyChangedHandler handler, std::string_view path) {
    { model.subscribeErrorsChanged(std::move(handler)) } -> std::same_as<PropertyChangedConnection>;
    { model.error(path) } -> std::convertible_to<std::string_view>;
    { model.hasErrors() } -> std::same_as<bool>;
};

class ObservableValidator : public ObservableObject {
public:
    bool hasErrors() const noexcept { return !errors_.empty(); }
    std::string_view error(std::string_view path) const {
        auto it = errors_.find(path);
        return it == errors_.end() ? std::string_view{} : it->second;
    }
    [[nodiscard]] PropertyChangedConnection subscribeErrorsChanged(PropertyChangedHandler handler) {
        return changed_.subscribe(std::move(handler));
    }
    bool validateAll() {
        batchUpdate([&] { for (const auto& [path, rules] : rules_.fields) validate(path); });
        return !hasErrors();
    }
protected:
    // Rules return an empty message on success. Keep the first failure.
    template<class T, class Rule>
    void addRule(std::string path, ObservableProperty<T>& field, Rule rule) {
        auto& rules = rules_.fields[path];
        if (rules_.observed[path].insert(&field).second) {
            rules_.connections.push_back(field.subscribePropertyChanged([this,path](auto) { validate(path); }));
        }
        rules.push_back([&field,rule = std::move(rule)] { return std::string(rule(field.value())); });
        validate(path);
    }
    void setError(std::string path, std::string message) {
        if (error(path) == message) return;
        const auto hadErrors = hasErrors();
        if (message.empty()) errors_.erase(path);
        else errors_.insert_or_assign(path,std::move(message));
        changed_.notify(path);
        if (hadErrors != hasErrors()) notifyPropertyChanged("hasErrors");
    }
private:
    // As with property subscriptions, rules belong to the original fields.
    struct Rules {
        Rules() = default;
        Rules(const Rules&) {}
        Rules& operator=(const Rules&) { return *this; }
        std::map<std::string,std::vector<std::function<std::string()>>> fields;
        std::map<std::string,std::set<const void*>> observed;
        std::vector<PropertyChangedConnection> connections;
    } rules_;
    void validate(const std::string& path) {
        for (const auto& check : rules_.fields.at(path)) {
            auto message = check();
            if (!message.empty()) { setError(path,std::move(message)); return; }
        }
        setError(path,{});
    }
    std::map<std::string,std::string,std::less<>> errors_;
    PropertyChangedEvent changed_;
};
}
