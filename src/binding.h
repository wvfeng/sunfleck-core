#pragma once
#include <sunfleck/ui.h>
#include "property_value.h"
#include <map>
#include <memory>
#include <set>
#include <span>
#include <string>
#include <vector>
#include <functional>

struct PropertyBinding {
    ui_model* model = nullptr;
    ui_property property = UI_PROPERTY_TEXT;
    std::string path, format;
    ui_binding_mode mode = UI_BIND_ONE_WAY;
    ui_update_source_trigger trigger = UI_UPDATE_PROPERTY_CHANGED;
    bool pending = false;
    uint64_t model_id = 0;
    bool uses_data_context = false;
    bool invalid = false;
    uint64_t expression_id = 0;
    std::shared_ptr<ui_model> element_source, adapter_source;
    bool normalize_on_blur = false;
    uint64_t edit_owner = 0;
    uint64_t edit_revision = 0;
    std::string edit_path;
    bool rejected_proposal = false;
};
struct ElementPropertySource {
    ui_node* node = nullptr;
    std::weak_ptr<ui_model> model;
};
void binding_element_changed(ui_node& node, ui_property property);
struct ModelObserver { std::function<ui_result(const std::string&, bool)> notify; };
struct CollectionItem { uint64_t identity; std::string text; ui_model* model = nullptr; };
struct TextCollection {
    std::vector<CollectionItem> items;
    int64_t current_position = -1;
    uint64_t current_identity = 0;
    uint32_t current_count = 0;
    ui_current_changing current_changing = nullptr;
    ui_current_changed current_changed = nullptr;
    void* current_context = nullptr;
    bool moving_current = false;
    const CollectionItem* current() const {
        return current_position>=0 && uint64_t(current_position)<items.size() ? &items[size_t(current_position)] : nullptr;
    }
    ui_model* source = nullptr;
    void (*selection_changed)(void*) = nullptr;
    void* selection_context = nullptr;
    std::shared_ptr<ModelObserver> subscription;
    std::string decimal_key;
    std::shared_ptr<ModelObserver> sort_subscription;
    ui_collection_sort sort = UI_COLLECTION_SOURCE_ORDER;
    std::string filter;
    bool read_only = false;
    bool group_by_label = false;
    std::vector<std::string> group_paths;
    struct Group {
        uint32_t first, count, level;
        std::string key;
        bool operator==(const Group&) const = default;
    };
    std::vector<Group> groups;
    int64_t label_revision = -1;
    uint64_t next_identity = 1;
    int64_t revision = 0;
};
struct ui_model {
    size_t registry_index = 0;
    ui_model* next_release = nullptr;
    void (*release_owner)(void*) = nullptr;
    void* release_context = nullptr;
    std::weak_ptr<ElementPropertySource> element_owner;
    std::unique_ptr<TextCollection> collection;
    std::vector<std::weak_ptr<ModelObserver>> observers;
    uint64_t debug_id = 0;
    std::string data_type;
    struct Property {
        ui_value_kind kind; ui_property_get get; ui_property_set set; void* context;
        std::string source_uri;
        uint32_t source_line = 0, source_column = 0;
        uint32_t command_modes = 0;
        bool unresolved = false; // A null intermediate object currently hides the leaf.
        bool managed = false;
        bool is_null = false, text_read_only = false;
        mutable bool observed = false;
        uint64_t receiver_revision = 0;
        std::string clr_type, item_model, item_kind;
        const PropertyBinding* active_candidate = nullptr;
        bool priority = false;
        ui_property_set validate = nullptr;
        // Native decimal display separator, also used by legacy textual adapters.
        // A nonzero separator applies only at the editor/display boundary.
        char decimal_separator = 0;
        ui_multi_convert_back convert_back = nullptr;
        void* convert_back_context = nullptr;
        bool writable_binding() const { return set || convert_back; }
    };
    ui_app* owner;
    std::map<std::string, Property> properties;
    std::map<std::string, std::string> errors;
    std::set<std::string> pending;
    unsigned batch = 0, callbacks = 0;
    bool notifying = false;
    bool has_context_targets = false; // Conservative hint; avoids a second node scan for scalar-only models.
    struct Adapter { ui_text_source* source = nullptr; ui_command* command = nullptr; std::string text; };
    std::vector<std::unique_ptr<Adapter>> adapters;
    struct Converter {
        ui_value_kind output; ui_binding_convert convert; void* context;
        ui_multi_convert_back convert_back = nullptr;
        void* convert_back_context = nullptr;
    };
    std::map<std::string,Converter,std::less<>> converters;
    std::map<std::string,std::vector<std::string>,std::less<>> conversion_inputs;
    std::weak_ptr<ui_model> adapter_owner;
    std::vector<std::shared_ptr<void>> derived_properties;
    std::map<std::string,std::vector<std::string>,std::less<>> dependents;
};
const std::string* binding_validation_error(const PropertyBinding& binding);
struct BindingGroupState;
ui_result binding_preview_values(ui_node* node, ui_property property, std::vector<BindingValue>& proposals);
const char* binding_group_error(const ui_node& root);
bool binding_group_busy(const ui_node& root);
bool binding_model_alive(ui_app* app, ui_model* model, uint64_t id);
size_t binding_proposal_count(const PropertyBinding& binding);
bool binding_proposal_source(const PropertyBinding& binding,ui_model*& model,const std::string*& path,size_t index);
ui_result binding_commit_multi(ui_node& node,ui_property target);
bool binding_grid_committing(const ui_app* app);
ui_result binding_finish_grid_row(ui_node* row, bool commit, bool on_blur);
ui_result binding_group_commit_inputs(std::span<ui_node* const> inputs, ui_node** failed,
                                      ui_binding_group_handler handler, void* context, const ui_property* target=nullptr);
bool binding_receiver_matches(const PropertyBinding& binding);
ui_result binding_app_check(ui_app* app);
std::set<ui_model*>& binding_collections(ui_app* app);
std::vector<std::unique_ptr<ui_node>>& binding_app_nodes(ui_app* app);
void binding_app_dirty(ui_app* app);
ui_result binding_apply_text(ui_node& node, const std::wstring& text);
void binding_app_error(ui_app* app, ui_result status);
bool binding_node_focused(const ui_node* node, bool within = false);
void binding_user_changed(ui_node& node, ui_property property);
ui_result binding_sync_currency(ui_node& node, bool from_selection);
ui_node* binding_effective_options(ui_node& node, const PropertyBinding& binding, ui_binding_mode& mode, ui_update_source_trigger& trigger);
struct PrioritySourceInfo { const char* path; uint64_t model_id; };
PrioritySourceInfo binding_priority_source(const PropertyBinding& binding, const std::string& path);
int binding_priority_index(const PropertyBinding& binding);
std::string binding_expand_currency(std::string_view path);
bool binding_allows_line_breaks(const ui_node& node);
void binding_flush_focus(ui_app* app);
void binding_detach(ui_node& node, ui_property property);
void binding_text_source_changed(ui_text_source& source);
ui_result binding_validate(ui_node& node, const ui_binding_options& options, const char** diagnostic = nullptr);
ui_result binding_read_value(ui_model& model, const std::string& path, BindingValue& result);
ui_result binding_ensure_path(ui_model& model, const std::string& path);
bool binding_path(std::string_view path);
ui_result binding_copy_value(const ui_binding_value& input, BindingValue& output, ui_value_kind expected);

ui_result binding_parse_value(std::string_view text, ui_value_kind kind, BindingValue& output);
ui_result binding_read_command(ui_node& node,const std::string& path,ui_command*& command);
ui_model* binding_data_context(const ui_node& node);
ui_result binding_initialize_data_triggers(ui_node& node);
ui_result binding_refresh_data_context(ui_node& root);
ui_result binding_refresh_data_contexts(const std::vector<ui_node*>& roots);
ui_result binding_release_data_context(ui_model& model);
bool binding_releasing_model();
ui_result binding_set_data_context(ui_node* node, ui_model* model, bool has_value);
