#pragma once
#include <sunfleck/property_model.hpp>
#include <optional>

namespace sunfleck {
enum class RelativeSource {
    Self = UI_RELATIVE_SELF,
    TemplatedParent = UI_RELATIVE_TEMPLATED_PARENT,
    FindAncestor = UI_RELATIVE_FIND_ANCESTOR
};

// The target owns the subscription. Like Node, this view borrows its target.
class BindingExpression {
public:
    bool isAttached() const { return id_ && current().id == id_; }
    bool hasError() const { return state().invalid != 0; }
    bool isPending() const { return state().pending != 0; }
    uint64_t sourceId() const { return state().model_id; }
    ui_binding_mode mode() const { return state().mode; }
    const std::string& path() const noexcept { return path_; }
    void updateSource() const { state(); node_.updateSource(target_); }
    void updateTarget() const { state(); detail::check(ui_node_update_target(node_.nativeHandle(),target_)); }
    void clear() const { if (isAttached()) { node_.clearBinding(target_); } }
private:
    friend class Binding;
    friend struct BindingOperations;
    ui_binding_state current() const {
        ui_binding_state value{};
        detail::check(ui_node_binding_state(node_.nativeHandle(),target_,&value));
        return value;
    }
    ui_binding_state state() const {
        auto value = current();
        if (!id_ || value.id != id_) { throw Error(UI_ERROR_INVALID_STATE); }
        return value;
    }
    BindingExpression(Node node, ui_property target, std::string path = {})
        : node_(node), target_(target), path_(std::move(path)) {
        auto value = current();
        id_ = value.id;
        if (path_.empty() && value.path) { path_ = value.path; }
    }
    Node node_;
    ui_property target_;
    uint64_t id_ = 0;
    std::string path_;
};

// Reusable description. An explicit source must outlive its target bindings.
class Binding {
    using Configure = std::function<void(PropertyModel&, const char*)>;
    struct Adapter {
        Configure configure;
        std::string path;
        std::unique_ptr<PropertyModel> properties;
    };
public:
    explicit Binding(std::string path) : path_(std::move(path)) {}
    Binding& source(PropertyModel& model) { source_ = &model; configure_ = {}; return *this; }
    Binding& converter(std::string name) { converter_ = std::move(name); return *this; }
    Binding& elementName(std::string name) { element_ = std::move(name); return *this; }
    Binding& relativeSource(RelativeSource source, std::string ancestorType = {}) {
        relative_ = source;
        ancestor_ = std::move(ancestorType);
        return *this;
    }
    Binding& findAncestor(std::string type) { return relativeSource(RelativeSource::FindAncestor, std::move(type)); }
    Binding& mode(ui_binding_mode value) { mode_ = value; return *this; }
    Binding& updateSourceTrigger(ui_update_source_trigger value) { trigger_ = value; return *this; }
    Binding& stringFormat(std::string value) { format_ = std::move(value); return *this; }

    template<class Model, class Read, class Write = std::nullptr_t>
    static Binding from(Model& object, std::string path, Read read, Write write = nullptr)
    {
        Binding result(std::move(path));
        result.configure_ = [&object, read, write](PropertyModel& model, const char* name) {
            auto get = [&object, read]() -> decltype(auto) { return std::invoke(read, object); };
            using T = std::remove_cvref_t<decltype(get())>;
            if constexpr (detail::observableProperty<T>) {
                model.observable(name, get());
            } else {
                if constexpr (!std::same_as<Write, std::nullptr_t>) {
                    model.property(name, get, [&object, write](T value) { std::invoke(write, object, std::move(value)); });
                } else if constexpr (std::is_member_object_pointer_v<Read> && std::is_assignable_v<decltype(get()), T>) {
                    model.property(name, get, [get](T value) { get() = std::move(value); });
                } else {
                    model.property(name, get);
                }
                if constexpr (INotifyPropertyChanged<Model>) {
                    model.connections_.push_back(object.subscribePropertyChanged(
                        [&model, path = std::string(name)](std::string_view changed) {
                            if (changed.empty() || changed == path ||
                                (path.starts_with(changed) && path[changed.size()] == '.')) { model.notify(path); }
                        }));
                }
            }
        };
        return result;
    }

    BindingExpression attach(Node node, ui_property target, ui_binding_mode fallback = UI_BIND_DEFAULT) const
    {
        auto mode = mode_ == UI_BIND_DEFAULT ? fallback : mode_;
        const ui_binding_options options{sizeof(options), 1, target, path_.c_str(), converter_.empty() ? mode : mode_, trigger_, format_.c_str()};
        if (relative_ || !element_.empty()) {
            if (configure_ || source_ || !converter_.empty() || (relative_ && !element_.empty())) {
                throw Error(UI_ERROR_INVALID_ARGUMENT);
            }
            if (relative_) {
                detail::check(ui_node_bind_relative_source(node.nativeHandle(), &options,
                    static_cast<ui_relative_source>(*relative_), ancestor_.empty() ? nullptr : ancestor_.c_str()));
            } else {
                detail::check(ui_node_bind_reference(node.nativeHandle(), &options, element_.c_str(), nullptr));
            }
        } else if (!converter_.empty()) {
            if (configure_) { throw Error(UI_ERROR_INVALID_ARGUMENT); }
            detail::check(ui_node_bind_converter(node.nativeHandle(),source_ ? source_->nativeHandle() : nullptr,
                                                 &options,converter_.c_str()));
        } else if (configure_) {
            detail::check(ui_node_bind_adapter(node.nativeHandle(), &options, [](void* data, ui_model* model) {
                auto& adapter = *static_cast<Adapter*>(data);
                try {
                    adapter.properties.reset(new PropertyModel(model));
                    adapter.configure(*adapter.properties, adapter.path.c_str());
                    return UI_OK;
                } catch (const Error& error) { return error.result(); }
                  catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
                  catch (...) { return UI_ERROR_INVALID_ARGUMENT; }
            }, new Adapter{configure_, path_, {}}, [](void* data) { delete static_cast<Adapter*>(data); }));
        } else if (source_) {
            source_->bind(node, target, path_.c_str(), mode, trigger_, format_.c_str());
        } else {
            node.bindContext(target, path_.c_str(), mode, trigger_, format_.c_str());
        }
        return BindingExpression(node, target, path_);
    }
private:
    std::string path_, format_, converter_, element_, ancestor_;
    std::optional<RelativeSource> relative_;
    ui_binding_mode mode_ = UI_BIND_DEFAULT;
    ui_update_source_trigger trigger_ = UI_UPDATE_PROPERTY_CHANGED;
    PropertyModel* source_ = nullptr;
    Configure configure_;
};

struct BindingOperations {
    static std::optional<BindingExpression> getBindingExpression(Node node, ui_property property) {
        BindingExpression expression(node,property);
        if (!expression.isAttached()) { return std::nullopt; }
        return expression;
    }
    static BindingExpression setBinding(Node node, ui_property property, const Binding& binding) {
        return binding.attach(node,property);
    }
    static void clearBinding(Node node, ui_property property) { node.clearBinding(property); }
};

inline BindingExpression Node::setBinding(ui_property target, const Binding& binding) const
{
    return binding.attach(*this, target);
}
}
