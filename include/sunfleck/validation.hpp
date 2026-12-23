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
protected:
    void setError(std::string path, std::string message) {
        if (error(path) == message) return;
        const auto hadErrors = hasErrors();
        if (message.empty()) errors_.erase(path);
        else errors_.insert_or_assign(path,std::move(message));
        changed_.notify(path);
        if (hadErrors != hasErrors()) notifyPropertyChanged("hasErrors");
    }
private:
    std::map<std::string,std::string,std::less<>> errors_;
    PropertyChangedEvent changed_;
};
}
