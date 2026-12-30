#pragma once
#include <sunfleck/property_model.hpp>

namespace sunfleck {

// The App owns the generated nodes. Keep the source model alive while in use.
class EditableChoice {
    ui_node* root_{};
public:
    EditableChoice(App& app, PropertyModel& source, ui_choice_mode mode = UI_CHOICE_RESTRICTED)
    {
        detail::check(ui_editable_choice_create(app.nativeHandle(), source.nativeHandle(), mode, &root_));
    }
    Node root() const { return Node(root_); }
    ui_editable_choice_state state() const
    {
        ui_editable_choice_state value{};
        detail::check(ui_editable_choice_get_state(root_, &value));
        return value;
    }
    Node editor() const { return Node(state().editor); }
    Node popup() const { return Node(state().popup); }
    Node list() const { return Node(state().list); }
    std::string text() const { return state().text; }
    uint64_t selectedIdentity() const { return state().selected_identity; }
    ui_model* selectedModel() const { return state().selected_model; }
    void query(const char* draft) const { detail::check(ui_editable_choice_query(root_, draft)); }
    void select(uint64_t identity) const { detail::check(ui_editable_choice_select(root_, identity)); }
    bool tryCommit() const
    {
        const auto status = ui_editable_choice_finish(root_, 1);
        if (status == UI_ERROR_INVALID_ARGUMENT) return false;
        detail::check(status);
        return true;
    }
    void cancel() const { detail::check(ui_editable_choice_finish(root_, 0)); }
};
}
