#pragma once
#include <sunfleck/property_model.hpp>

namespace sunfleck {
// A borrowed view of the group on a node. The node owns the edit session.
// Reacquiring this view does not reset the drafts or the undo snapshot.
class BindingGroup {
public:
    using Rule = std::function<std::string(const BindingGroup&)>;
    explicit BindingGroup(Node root) : root_(root) {
        const char* name=nullptr;
        detail::check(ui_node_get_binding_group(root_.nativeHandle(),&name));
        if (!name) detail::check(ui_node_set_binding_group(root_.nativeHandle(),""));
    }
    BindingGroup(Node root,const char* name) : root_(root) {
        if (!name) throw Error(UI_ERROR_INVALID_ARGUMENT);
        const char* old=nullptr;
        detail::check(ui_node_get_binding_group(root_.nativeHandle(),&old));
        if (!old || std::string_view(old)!=name) detail::check(ui_node_set_binding_group(root_.nativeHandle(),name));
    }
    std::string name() const {
        const char* name=nullptr;
        detail::check(ui_node_get_binding_group(root_.nativeHandle(),&name));
        return name ? name : "";
    }
    bool isDirty() const {
        int value=0;
        detail::check(ui_binding_group_is_dirty(root_.nativeHandle(),&value));
        return value!=0;
    }
    std::string validationError() const {
        const char* error=nullptr;
        detail::check(ui_binding_group_get_error(root_.nativeHandle(),&error));
        return error ? error : "";
    }
    bool hasValidationError() const { return !validationError().empty(); }
    BindingGroup& addValidationRule(Rule rule) { rules_.push_back(std::move(rule)); return *this; }
    // Only valid during a rule callback. Return strings by value for ownership.
    ui_binding_value getValue(const PropertyModel& model,const char* path) const {
        ui_binding_value value{};
        detail::check(ui_binding_group_get_value(root_.nativeHandle(),model.nativeHandle(),path,&value));
        return value;
    }
    template<class T> T getValue(const PropertyModel& model,const char* path) const {
        auto value=getValue(model,path);
        if constexpr (std::same_as<T,std::string>) {
            if (value.kind!=UI_VALUE_STRING) throw Error(UI_ERROR_INVALID_ARGUMENT);
            return std::string(value.string);
        } else return PropertyModel::decode<T>(value);
    }
    void beginEdit() const { detail::check(ui_binding_group_begin_edit(root_.nativeHandle())); }
    void cancelEdit() const { detail::check(ui_binding_group_cancel_edit(root_.nativeHandle())); }
    bool validateWithoutUpdate() { return run(UI_GROUP_VALIDATE_ONLY); }
    bool updateSources() { return run(UI_GROUP_UPDATE_SOURCES); }
    bool commitEdit() { return run(UI_GROUP_COMMIT_EDIT); }
private:
    Node root_;
    std::vector<Rule> rules_;
    bool run(ui_binding_group_action action) {
        auto validate=[](void* data,ui_node* root,ui_binding_group_phase phase,ui_model*,const char*) noexcept {
            if (phase!=UI_GROUP_VALIDATING) return UI_OK;
            auto& group=*static_cast<BindingGroup*>(data);
            try {
                for (const auto& rule:group.rules_) {
                    auto message=rule(group);
                    if (message.empty()) continue;
                    ui_binding_group_set_error(root,message.c_str());
                    return UI_ERROR_INVALID_ARGUMENT;
                }
                return UI_OK;
            } catch (const std::exception& error) {
                ui_binding_group_set_error(root,error.what());
                return UI_ERROR_INVALID_STATE;
            } catch (...) { return UI_ERROR_INVALID_STATE; }
        };
        return ui_binding_group_execute(root_.nativeHandle(),action,validate,this)==UI_OK;
    }
};
inline BindingGroup Node::bindingGroup() const { return BindingGroup(*this); }
inline BindingGroup Node::setBindingGroup(const char* name) const { return BindingGroup(*this,name); }
}
