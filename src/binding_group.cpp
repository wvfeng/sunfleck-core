#include "ui_tree.h"
#include "tree_edit_scope.h"
#include "utf8_text.h"
#include <algorithm>
#include <tuple>

namespace binding_groups {
struct Field {
    uint64_t id, revision;
    std::string path;
    auto operator<=>(const Field&) const = default;
};

struct Member {
    ui_node* node;
    ui_property target;
    uint64_t expression;
    ui_model* source;
    Field field;
    bool pending;
    size_t index;
    // A callback can detach a binding backed by a transient model adapter.
    // Keep its owner alive until previews, writes and rollback are complete.
    std::shared_ptr<ui_model> adapter;
    bool operator==(const Member&) const = default;
};

struct Snapshot {
    BindingValue value;
    uint64_t reference = 0;
    bool typed = false;
};
struct Proposal {
    const Member* member;
    Snapshot original;
    BindingValue value;
    bool attempted = false;
};

ui_result check_group(ui_node* root)
{
    if (!root) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status=binding_app_check(root->owner); status!=UI_OK) return status;
    return root->binding_group ? UI_OK : UI_ERROR_INVALID_STATE;
}

// A single editor can propose more than one field. Keep all its members
// contiguous so ConvertBack runs only once per validation pass.
void append_members(std::vector<Member>& result,ui_node& node,const PropertyBinding& binding)
{
    const auto count=binding_proposal_count(binding);
    for (size_t i=0;i<count;++i) {
        ui_model* model=nullptr;
        const std::string* path=nullptr;
        const bool resolved=binding_proposal_source(binding,model,path,i) && model && path && model->properties.contains(*path);
        result.push_back({&node,binding.property,binding.expression_id,resolved ? model : nullptr,
            {resolved ? model->debug_id : 0,resolved ? model->properties.at(*path).receiver_revision : 0,
             resolved ? *path : ""},binding.pending,i,binding.adapter_source});
    }
}

std::vector<Member> members(ui_node& root)
{
    std::vector<Member> result;
    for (const auto& node:binding_app_nodes(root.owner)) {
        for (const auto& binding:node->bindings) {
            ui_binding_mode mode;
            ui_update_source_trigger trigger;
            if (binding.model && binding_effective_options(*node,binding,mode,trigger)==&root)
                append_members(result,*node,binding);
        }
    }
    return result;
}

// A cell or row supplies a precise list of inputs. Do not change a user-defined
// BindingGroup on the row, or accidentally include unrelated template bindings.
std::vector<Member> input_members(std::span<ui_node* const> inputs,const ui_property* target)
{
    std::vector<Member> result;
    result.reserve(inputs.size());
    for (auto* node : inputs) {
        const PropertyBinding* binding = nullptr;
        if (target) {
            for (const auto& candidate:node->bindings) {
                if (candidate.property==*target) { binding=&candidate; break; }
            }
        } else binding = node->grid_edit_binding();
        if (!binding) continue;
        append_members(result,*node,*binding);
    }
    return result;
}

// A preview may call user code. Re-read the path to detect replacement even
// when a setter changed an intermediate object inside a notification batch.
bool same_receiver(const Member& member)
{
    for (const auto& binding:member.node->bindings) {
        if (binding.expression_id!=member.expression || !binding.pending || !binding.model) continue;
        BindingValue current;
        if (binding.model->properties.at(binding.path).convert_back) {
            // Do not re-run the display converter on a half-written tuple.
            const auto& input=binding.model->conversion_inputs.at(binding.path).at(member.index+1);
            if (binding_read_value(*binding.model,input,current)!=UI_OK ||
                binding.model->properties.at(input).unresolved) return false;
            ui_model* owner=nullptr;
            const std::string* path=nullptr;
            return binding_receiver_matches(binding) && binding_proposal_source(binding,owner,path,member.index) &&
                owner && owner==member.source && owner->debug_id==member.field.id && path && *path==member.field.path &&
                owner->properties.at(*path).receiver_revision==member.field.revision;
        }
        if (binding_read_value(*binding.model,binding.path,current)!=UI_OK) return false;
        return binding_receiver_matches(binding) && !binding.model->properties.at(binding.path).unresolved;
    }
    return false;
}

struct Batch {
    std::vector<ui_model*> models;
    ui_result add(ui_model* model)
    {
        if (std::find(models.begin(),models.end(),model)!=models.end()) return UI_OK;
        if (model->notifying || model->callbacks) return UI_ERROR_INVALID_STATE;
        models.push_back(model);
        auto status=ui_model_begin_update(model);
        if (status!=UI_OK) models.pop_back();
        return status;
    }
    ui_result close()
    {
        ui_result first=UI_OK;
        while (!models.empty()) {
            auto* model=models.back();
            models.pop_back();
            auto status=ui_model_end_update(model);
            if (first==UI_OK) first=status;
        }
        return first;
    }
    ~Batch() { close(); }
};
}

struct BindingGroupState {
    bool busy=false, editing=false;
    std::string error;
    // Undo data never owns a node or calls through a retired model pointer.
    std::map<binding_groups::Field,binding_groups::Snapshot> originals;
    std::map<binding_groups::Field,BindingValue> values;
};
using namespace binding_groups;

bool binding_group_busy(const ui_node& root)
{
    return root.binding_group_state && root.binding_group_state->busy;
}
const char* binding_group_error(const ui_node& root)
{
    const auto& state=root.binding_group_state;
    return state && !state->error.empty() ? state->error.c_str() : nullptr;
}
ui_result ui_binding_group_get_error(ui_node* root,const char** message)
{
    if (!message) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status=check_group(root);status!=UI_OK) return status;
    *message=binding_group_error(*root);
    return UI_OK;
}
ui_result ui_binding_group_set_error(ui_node* root,const char* message)
{
    if (auto status=check_group(root);status!=UI_OK) return status;
    try {
        if (message) (void)utf8_text::decode(message);
        if (!root->binding_group_state) root->binding_group_state=std::make_shared<BindingGroupState>();
        root->binding_group_state->error=message ? message : "";
        binding_app_dirty(root->owner);
        return UI_OK;
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
      catch (const std::range_error&) { return UI_ERROR_INVALID_ARGUMENT; }
}
ui_result ui_binding_group_is_dirty(ui_node* root,int* dirty)
{
    if (!dirty) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status=check_group(root);status!=UI_OK) return status;
    try {
        const auto list=members(*root);
        *dirty=std::any_of(list.begin(),list.end(),[](const auto& item){return item.pending;});
        return UI_OK;
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
}
ui_result ui_binding_group_get_value(ui_node* root,ui_model* source,const char* path,ui_binding_value* value)
{
    if (!source || !path || !value) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status=check_group(root);status!=UI_OK) return status;
    if (!binding_group_busy(*root)) return UI_ERROR_INVALID_STATE;
    try {
        auto& values=root->binding_group_state->values;
        for (const auto& member:members(*root)) {
            if (member.source!=source || member.field.path!=path) continue;
            auto it=values.find(member.field);
            if (it==values.end()) {
                BindingValue current;
                if (auto status=binding_read_value(*source,path,current);status!=UI_OK) return status;
                const auto& prop=source->properties.at(path);
                if (prop.unresolved) return UI_ERROR_INVALID_STATE;
                if (prop.is_null) { current={}; current.value.kind=UI_VALUE_MODEL; }
                it=values.emplace(member.field,std::move(current)).first;
            }
            *value=it->second.value;
            return UI_OK;
        }
        return UI_ERROR_INVALID_ARGUMENT;
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
}

namespace {
struct Operation {
    ui_node& root;
    BindingGroupState& state;
    ui_binding_group_handler handler;
    void* context;
    const std::vector<Member> list;
    std::vector<Proposal> changes;
    std::span<ui_node* const> inputs{};
    ui_node** failed_input = nullptr;
    const ui_property* target = nullptr;

    std::vector<Member> current_members() const
    {
        return inputs.empty() ? members(root) : input_members(inputs,target);
    }

    ui_result invoke(ui_binding_group_phase phase,const Member* member=nullptr)
    {
        if (!handler) return member ? UI_ERROR_INVALID_STATE : UI_OK;
        try {
            return handler(context,&root,phase,member ? member->source : nullptr,
                           member ? member->field.path.c_str() : nullptr);
        } catch (...) { return UI_ERROR_INVALID_STATE; }
    }

    ui_result fail(ui_result status,const std::string& message)
    {
        if (state.error.empty()) state.error=message;
        return status;
    }

    ui_result prepare()
    {
        std::vector<BindingValue> proposals;
        for (const auto& item:list) {
            if (!item.pending) continue;
            if (failed_input) *failed_input = item.node;
            if (!item.source) return fail(UI_ERROR_INVALID_STATE,"Binding source unavailable");
            if (item.index==0) {
                proposals.clear();
                const auto status=binding_preview_values(item.node,item.target,proposals);
                if (status!=UI_OK) return fail(status,"Invalid value for '"+item.field.path+"'.");
            }
            if (item.index>=proposals.size()) return UI_ERROR_INVALID_STATE;
            auto& value=proposals[item.index];
            auto& property=item.source->properties.at(item.field.path);
            auto [pos,added]=state.values.try_emplace(item.field,value);
            if (!added) {
                // Typed adapters compare the original CLR values, e.g. "02" and "2".
                if (!property.managed && !pos->second.equals(value))
                    return fail(UI_ERROR_INVALID_ARGUMENT,"Conflicting values for '"+item.field.path+"'.");
                continue;
            }
            Snapshot original;
            original.typed=property.managed;
            if (!original.typed) {
                if (auto rc=binding_read_value(*item.source,item.field.path,original.value);rc!=UI_OK) return rc;
                if (property.is_null) { original.value={}; original.value.value.kind=UI_VALUE_MODEL; }
                // Even an unchanged proposal can be modified by a preceding
                // setter. Keep its snapshot until the whole batch is done.
                if (original.value.value.kind==UI_VALUE_MODEL && original.value.value.model)
                    original.reference=original.value.value.model->debug_id;
            }
            changes.push_back({&item,std::move(original),std::move(value)});
        }
        auto result=invoke(UI_GROUP_VALIDATING);
        if (result!=UI_OK) return fail(result,"Group validation failed");
        if (list!=current_members()) return fail(UI_ERROR_INVALID_STATE,"Binding group changed during validation");
        for (const auto& item:list) {
            if (item.pending && !same_receiver(item)) {
                if (failed_input) *failed_input = item.node;
                return fail(UI_ERROR_INVALID_STATE,"Binding source changed during validation");
            }
        }
        return UI_OK;
    }

    ui_result write(const Member& item,const BindingValue& value,ui_binding_group_phase phase)
    {
        auto& model=*item.source;
        auto& prop=model.properties.at(item.field.path);
        if (!prop.set || prop.unresolved || prop.receiver_revision!=item.field.revision) return UI_ERROR_INVALID_STATE;
        ++model.callbacks;
        ui_result result;
        try {
            result=prop.managed ? invoke(phase,&item) : prop.set(prop.context,&value.value);
        } catch (...) { result=UI_ERROR_INVALID_STATE; }
        --model.callbacks;
        if (result!=UI_OK) return result;
        return ui_model_notify_property_changed(&model,item.field.path.c_str());
    }

    ui_result restore(const Member& item,const Snapshot& snapshot,ui_binding_group_phase phase)
    {
        if (snapshot.reference && !binding_model_alive(root.owner,snapshot.value.value.model,snapshot.reference))
            return UI_ERROR_INVALID_STATE;
        return write(item,snapshot.value,phase);
    }

    // A setter can also write a sibling before the sibling's own turn.
    // Compare at the leaf so a partially applied tuple is never formatted.
    ui_result native_matches(const Member& item,const BindingValue& expected,bool& matches)
    {
        BindingValue current;
        if (auto status=binding_read_value(*item.source,item.field.path,current);status!=UI_OK) return status;
        const auto& property=item.source->properties.at(item.field.path);
        if (property.unresolved || property.receiver_revision!=item.field.revision) return UI_ERROR_INVALID_STATE;
        if (property.is_null) { current={}; current.value.kind=UI_VALUE_MODEL; }
        matches=current.equals(expected);
        return UI_OK;
    }

    ui_result refresh(bool all)
    {
        for (const auto& item:current_members()) {
            if (item.index) continue;
            // Notifications during a write may have attached a new editor.
            // Its draft was never validated by this operation.
            if (all || (item.pending && std::find(list.begin(),list.end(),item)!=list.end())) {
                auto status=ui_node_update_target(item.node,item.target);
                if (status!=UI_OK) return status;
            }
        }
        return UI_OK;
    }

    ui_result cancel()
    {
        Batch batch;
        for (const auto& item:list) {
            if (item.source && state.originals.contains(item.field)) {
                if (auto status=batch.add(item.source);status!=UI_OK) return status;
            }
        }
        if (auto status=invoke(UI_GROUP_CANCELLING);status!=UI_OK) return status;
        for (auto it=state.originals.rbegin();it!=state.originals.rend();++it) {
            auto item=std::find_if(list.begin(),list.end(),[&](const auto& m){return m.field==it->first;});
            if (item==list.end()) continue;
            // Never restore a saved value onto a replacement receiver.
            BindingValue current;
            if (auto rc=binding_read_value(*item->source,item->field.path,current);rc!=UI_OK) return rc;
            if (item->source->properties.at(item->field.path).receiver_revision!=item->field.revision) continue;
            if (auto rc=restore(*item,it->second,UI_GROUP_RESTORE_TYPED);rc!=UI_OK) return rc;
        }
        if (auto status=batch.close();status!=UI_OK) return status;
        state.originals.clear();
        state.editing=false;
        return refresh(true);
    }

    ui_result apply(bool commit)
    {
        Batch batch;
        auto undo=state.originals;
        for (const auto& change:changes) {
            if (auto status=batch.add(change.member->source);status!=UI_OK) return status;
            if (state.editing && !commit && (change.original.typed || !change.original.value.equals(change.value)))
                undo.try_emplace(change.member->field,change.original);
        }
        bool attempted=false;
        ui_result result=UI_OK;
        try {
            for (auto& change:changes) {
                const auto& item=*change.member;
                if (failed_input) *failed_input = item.node;
                if (!same_receiver(item)) { result=UI_ERROR_INVALID_STATE; break; }
                if (!change.original.typed && change.original.value.equals(change.value)) {
                    if (!attempted) continue;
                    bool matches=false;
                    result=native_matches(item,change.value,matches);
                    if (result!=UI_OK) break;
                    if (matches) continue;
                }
                // A setter can mutate its field before reporting a failure.
                attempted=change.attempted=true;
                result=write(item,change.value,UI_GROUP_WRITE_TYPED);
                if (result!=UI_OK) break;
            }
            if (result==UI_OK) result=invoke(UI_GROUP_UPDATED);
            if (result==UI_OK) {
                for (const auto& change:changes) {
                    const auto& item=*change.member;
                    const auto& errors=item.source->errors;
                    if (auto error=errors.find(item.field.path);error!=errors.end()) {
                        if (failed_input) *failed_input = item.node;
                        result=fail(UI_ERROR_INVALID_ARGUMENT,error->second);
                        break;
                    }
                }
            }
            if (result==UI_OK && commit && inputs.empty()) result=invoke(UI_GROUP_COMMITTING);
        } catch (const std::bad_alloc&) { result=UI_ERROR_OUT_OF_MEMORY; }
          catch (...) { result=UI_ERROR_INVALID_STATE; }
        if (result!=UI_OK) {
            bool failed=false;
            if (attempted) {
                for (auto it=changes.rbegin();it!=changes.rend();++it) {
                    if (it->attempted && restore(*it->member,it->original,UI_GROUP_ROLLBACK_TYPED)!=UI_OK) failed=true;
                }
            }
            if (attempted && changes.size()>1) {
                // A setter can mutate a later proposal both on failure and
                // when restoring its own old value. Recheck every sibling
                // in proposal order, including those already rolled back.
                // Managed adapters compare CLR values in their rollback.
                for (const auto& change:changes) {
                    if (!change.original.typed) {
                        bool matches=false;
                        if (native_matches(*change.member,change.original.value,matches)!=UI_OK) { failed=true; continue; }
                        if (matches) continue;
                    }
                    if (restore(*change.member,change.original,UI_GROUP_ROLLBACK_TYPED)!=UI_OK) failed=true;
                }
            }
            if (failed) {
                state.error="Binding group rollback failed";
                return UI_ERROR_INVALID_STATE;
            }
            return fail(result,"Binding group write failed");
        }
        if (commit) { state.originals.clear(); state.editing=false; }
        else state.originals.swap(undo);
        if (auto status=batch.close();status!=UI_OK) return status;
        return target ? UI_OK : refresh(false);
    }
};
}

ui_result binding_group_commit_inputs(std::span<ui_node* const> inputs, ui_node** failed,
                                      ui_binding_group_handler handler, void* context,const ui_property* target)
{
    try {
        BindingGroupState state;
        Operation op{*inputs.front(), state, handler, context, input_members(inputs,target), {}, inputs, failed, target};
        if (static_cast<size_t>(std::count_if(op.list.begin(),op.list.end(),[](const auto& m) { return !m.index; }))!=inputs.size())
            return UI_ERROR_INVALID_STATE;
        if (std::none_of(op.list.begin(), op.list.end(), [](const auto& m) { return m.pending; })) return UI_OK;
        if (auto status = op.invoke(UI_GROUP_BEGINNING); status != UI_OK) return status;
        struct Capture {
            Operation& op;
            bool complete = false;
            ~Capture() { if (!complete) op.invoke(UI_GROUP_CANCELLING); }
        } capture{op};
        if (auto status = op.prepare(); status != UI_OK) return status;
        if (auto status = op.apply(true); status != UI_OK) return status;
        capture.complete = true;
        if (failed) *failed = nullptr;
        return op.invoke(UI_GROUP_COMMITTING);
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
      catch (...) { return UI_ERROR_INVALID_STATE; }
}

ui_result ui_binding_group_execute(ui_node* root,ui_binding_group_action action,ui_binding_group_handler handler,void* context)
{
    if (action<UI_GROUP_BEGIN_EDIT || action>UI_GROUP_CANCEL_EDIT) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status=check_group(root);status!=UI_OK) return status;
    if (binding_group_busy(*root)) return UI_ERROR_INVALID_STATE;
    try {
        // Explicit groups retain node/model pointers across user validation
        // and setter callbacks, just like grid and MultiBinding transactions.
        TreeEditScope scope(*root->owner);
        if (!root->binding_group_state) root->binding_group_state=std::make_shared<BindingGroupState>();
        auto& state=*root->binding_group_state;
        state.busy=true;
        state.error.clear();
        struct Guard {
            BindingGroupState& state;
            ~Guard() { state.busy=false; state.values.clear(); }
        } guard{state};
        binding_app_dirty(root->owner);
        Operation op{*root,state,handler,context,members(*root),{}};
        if (action==UI_GROUP_BEGIN_EDIT) {
            if (state.editing) return UI_OK;
            auto status=op.invoke(UI_GROUP_BEGINNING);
            if (status==UI_OK) state.editing=true;
            return status;
        }
        if (action==UI_GROUP_CANCEL_EDIT) return op.cancel();
        auto status=op.prepare();
        if (status!=UI_OK || action==UI_GROUP_VALIDATE_ONLY) return status;
        return op.apply(action==UI_GROUP_COMMIT_EDIT);
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
      catch (...) { return UI_ERROR_INVALID_STATE; }
}
ui_result ui_binding_group_begin_edit(ui_node* root) { return ui_binding_group_execute(root,UI_GROUP_BEGIN_EDIT,nullptr,nullptr); }
ui_result ui_binding_group_cancel_edit(ui_node* root) { return ui_binding_group_execute(root,UI_GROUP_CANCEL_EDIT,nullptr,nullptr); }
ui_result ui_binding_group_validate_without_update(ui_node* root,ui_binding_group_handler handler,void* context)
{ return ui_binding_group_execute(root,UI_GROUP_VALIDATE_ONLY,handler,context); }
ui_result ui_binding_group_update_sources(ui_node* root,ui_binding_group_handler handler,void* context)
{ return ui_binding_group_execute(root,UI_GROUP_UPDATE_SOURCES,handler,context); }
ui_result ui_binding_group_commit_edit(ui_node* root,ui_binding_group_handler handler,void* context)
{ return ui_binding_group_execute(root,UI_GROUP_COMMIT_EDIT,handler,context); }
