#include "binding.h"
#include "numeric_box.h"
#include "fleck.h"
#include "resource_limits.h"
#include "components.h"
#include "ui_tree.h"
#include "tree_edit_scope.h"
#include "template_states.h"
#include "utf8_text.h"
#include <algorithm>
#include <cmath>
#include <optional>
#include <utility>
#include <cstring>
#include <charconv>
#include <unordered_set>
#include <unordered_map>

namespace {
ui_property canonical(ui_property property)
{
    return property == UI_PROPERTY_CONTENT ? UI_PROPERTY_TEXT : property;
}
using Value = BindingValue;
thread_local bool reading_candidate=false;
thread_local bool previewing_source=false;
bool writes_source(ui_binding_mode mode)
{
    return mode == UI_BIND_TWO_WAY || mode == UI_BIND_ONE_WAY_TO_SOURCE;
}
const PropertyBinding& active_binding(const PropertyBinding& binding)
{
    if (binding.model) {
        const auto found=binding.model->properties.find(binding.path);
        if (found!=binding.model->properties.end() && found->second.active_candidate)
            return *found->second.active_candidate;
    }
    return binding;
}
std::pair<ui_model*, const std::string&> binding_leaf(const PropertyBinding& binding);
bool current_receiver(const PropertyBinding& binding)
{
    const auto [owner, path] = binding_leaf(binding);
    return owner && owner->debug_id == binding.edit_owner && path==binding.edit_path &&
        owner->properties.at(path).receiver_revision == binding.edit_revision;
}
ui_result ensure_model_path(ui_model& model, const std::string& path);
ui_binding_options describe(const PropertyBinding& binding)
{
    return {sizeof(ui_binding_options), 1, binding.property, binding.path.c_str(), binding.mode, binding.trigger, binding.format.c_str()};
}
void outcome(ui_node& node, const PropertyBinding& binding, ui_result status, const char* code, const char* phase, const char* message, const char* actual = nullptr)
{
    for (auto& active : node.bindings) {
        if (active.property == binding.property && active.model == binding.model && active.path == binding.path) {
            const bool invalid = status != UI_OK;
            if (active.invalid != invalid) {
                active.invalid = invalid;
                binding_app_dirty(node.owner);
            }
            break;
        }
    }
    if (status == UI_OK) { devtools::recover(node, binding.property, binding.path); }
    else { devtools::report(node, binding.model, describe(binding), status, code, phase, message, actual); }
}
ui_result read(ui_model& model, const ui_model::Property& property, Value& value, const char*& code)
{
    property.observed = true;
    ++model.callbacks;
    ui_result result;
    try { result = property.get(property.context, &value.value); }
    catch (...) { result = UI_ERROR_INVALID_STATE; }
    --model.callbacks;
    code = "getter_failed";
    if (result != UI_OK) { return result; }
    code = value.value.kind != property.kind ? "type_mismatch" : "invalid_source_value";
    if (components::registry(model.owner).is_retiring(value.value)) return UI_ERROR_INVALID_STATE;
    return binding_copy_value(value.value, value, property.kind);
}
bool text_target(const ui_node& node)
{
    return devtools::text_target(node.kind);
}
bool numeric_target(const ui_node& node)
{
    return devtools::numeric_target(node.kind);
}
bool boolean_target(const ui_node& node)
{
    return devtools::boolean_target(node.kind);
}
bool writable(const ui_node& node, ui_property property)
{
    return property == UI_PROPERTY_TEXT ? is_editor(node.kind)
        : property == UI_PROPERTY_SELECTED_ITEM || property == UI_PROPERTY_SELECTED_ITEMS || property == UI_PROPERTY_IS_EXPANDED || (property == UI_PROPERTY_VALUE && (boolean_target(node) || node.kind == UI_TREE_ITEM || devtools::indexed(node.kind) || (numeric_target(node) && node.kind != UI_PROGRESS_BAR)));
}
// The version-one binding descriptor and FLKB store one UTF-8 presentation
// string. U+001F cannot occur in XML literals and separates optional values.
struct Presentation {
    std::string_view format;
    std::optional<std::string_view> fallback, target_null, key, group, immediate;
    bool valid=true;
    explicit Presentation(std::string_view encoded) {
        auto end=encoded.find('\x1f');
        format=encoded.substr(0,end);
        while (end!=encoded.npos) {
            encoded.remove_prefix(end+1);
            if (encoded.empty() || std::string_view("FNPGT").find(encoded.front())==encoded.npos) { valid=false; return; }
            auto& option=encoded.front()=='F' ? fallback : encoded.front()=='N' ? target_null :
                encoded.front()=='G' ? group : encoded.front()=='T' ? immediate : key;
            if (option) { valid=false; return; }
            end=encoded.find('\x1f');
            option=encoded.substr(1,end==encoded.npos ? end : end-1);
        }
    }
};
bool valid_format(std::string_view format)
{
    if (format.empty()) { return true; }
    const auto at = format.find("{0");
    if (format.size()>16384 || at==format.npos || format.find_first_of("{}")!=at) return false;
    auto close=format.find_first_of("{}",at+2);
    return close!=format.npos && format[close]=='}' && (close==at+2 || format[at+2]==':') &&
        format.find_first_of("{}",close+1)==format.npos;
}
const char* apply_error(const ui_node& node, ui_property property, ui_value_kind type)
{
    if (text_format::property(property)) return type == text_format::kind(property) ? "invalid_target_value" : "type_mismatch";
    if (visual_state::property(property)) return type == visual_state::kind(property) ? "invalid_target_value" : "type_mismatch";
    if (border::property(property)) return type == border::kind(property) ? "invalid_target_value" : "type_mismatch";
    if (visual_layout::scalar_metric(property)) return type==UI_VALUE_INT || type==UI_VALUE_DOUBLE ? "invalid_target_value" : "type_mismatch";
    if (property==UI_PROPERTY_WEIGHT) return type==UI_VALUE_INT ? "invalid_target_value" : "type_mismatch";
    if (visual_layout::dimension(property)) return type==UI_VALUE_LENGTH || type==UI_VALUE_INT || type==UI_VALUE_DOUBLE ? "invalid_target_value" : "type_mismatch";
    if (visual_layout::property(property)) return type != (property==UI_PROPERTY_MARGIN ? UI_VALUE_THICKNESS : visual_layout::numeric(property) ? UI_VALUE_INT : UI_VALUE_STRING) ? "type_mismatch" : "invalid_target_value";
    switch (canonical(property)) {
    case UI_PROPERTY_TEXT: return type == UI_VALUE_COMMAND ? "type_mismatch" : "invalid_target_value";
    case UI_PROPERTY_ICON: case UI_PROPERTY_APPEARANCE: case UI_PROPERTY_OVERFLOW:
    case UI_PROPERTY_ACCESSIBLE_NAME: case UI_PROPERTY_TOOL_TIP:
    case UI_PROPERTY_SOURCE: return type != UI_VALUE_STRING ? "type_mismatch" : "invalid_target_value";
    case UI_PROPERTY_PLACEHOLDER_TEXT:
    case UI_PROPERTY_HEADER: return type != UI_VALUE_STRING ? "type_mismatch" : "invalid_target_value";
    case UI_PROPERTY_EXPAND_DIRECTION: return type != UI_VALUE_ENUM ? "type_mismatch" : "invalid_target_value";
    case UI_PROPERTY_MAX_LENGTH: return type == UI_VALUE_INT ? "invalid_target_value" : "type_mismatch";
    case UI_PROPERTY_IS_READ_ONLY:
    case UI_PROPERTY_IS_CLEAR_BUTTON_ENABLED:
    case UI_PROPERTY_ACCEPTS_RETURN:
    case UI_PROPERTY_IS_EXPANDED:
    case UI_PROPERTY_IS_THREE_STATE:
    case UI_PROPERTY_IS_EQUAL_WIDTH:
    case UI_PROPERTY_IS_ENABLED: return type != UI_VALUE_BOOL ? "type_mismatch" : "invalid_target_value";
    case UI_PROPERTY_VALUE:
        return type != UI_VALUE_INT && type != UI_VALUE_DOUBLE && !(type == UI_VALUE_BOOL && boolean_target(node)) ? "type_mismatch" : "invalid_target_value";
    case UI_PROPERTY_HEIGHT: return type != UI_VALUE_INT ? "type_mismatch" : "invalid_target_value";
    case UI_PROPERTY_COMMAND: return type != UI_VALUE_COMMAND ? "type_mismatch" : "command_mismatch";
    case UI_PROPERTY_SELECTED_ITEM: case UI_PROPERTY_SELECTED_ITEMS: case UI_PROPERTY_ITEMS_SOURCE: case UI_PROPERTY_DATA_CONTEXT: return type != UI_VALUE_MODEL ? "type_mismatch" : "invalid_target_value";
    default: return "invalid_binding";
    }
}
bool editable_text(const ui_model::Property& source)
{
    return !source.text_read_only && (source.kind<=UI_VALUE_DOUBLE || source.kind==UI_VALUE_DECIMAL || (source.managed && source.kind==UI_VALUE_ENUM));
}
ui_result project(const PropertyBinding& binding, const char* name, ui_value_kind kind, ui_binding_value& result, const char* format="")
{
    auto [owner,path]=binding_leaf(binding);
    if (!owner) return UI_ERROR_INVALID_ARGUMENT;
    auto adapter=owner->converters.find(name);
    if (adapter==owner->converters.end() || adapter->second.output!=kind) return UI_ERROR_INVALID_ARGUMENT;
    ui_binding_value args[2]{};
    args[0].kind=args[1].kind=UI_VALUE_STRING;
    args[0].string=path.c_str();
    args[1].string=format;
    ++owner->callbacks;
    ui_result status;
    try { status=adapter->second.convert(adapter->second.context,args,2,&result); }
    catch (...) { status=UI_ERROR_INVALID_STATE; }
    --owner->callbacks;
    if (status!=UI_OK) return status;
    if (result.kind!=kind || (kind==UI_VALUE_STRING && !result.string) ||
        (kind==UI_VALUE_MODEL && result.model && result.model->owner!=owner->owner)) return UI_ERROR_INVALID_ARGUMENT;
    return UI_OK;
}
// Selection keeps the row identity. Compare the original typed keys (never
// their labels) and prefer the selected occurrence when values are equal.
std::string selection_key(const ui_node& node, const PropertyBinding& binding)
{
    const auto path=Presentation(binding.format).key.value_or(node.selected_value_path);
    return path.empty() || path=="." ? "Value" : binding_expand_currency(path);
}
ui_result read_selection_key(ui_model& row,const std::string& path,Value& result)
{
    if (auto status=binding_read_value(row,path,result);status!=UI_OK) return status;
    const auto& key=row.properties.at(path);
    if (key.unresolved || key.is_null) {
        result={};
        result.value.kind=UI_VALUE_MODEL;
    }
    return UI_OK;
}
ui_result native_selection(ui_node& node,const PropertyBinding& binding,ui_model* items,
                           const Value& source,ui_binding_value& result)
{
    result={};
    result.kind=UI_VALUE_MODEL;
    if (!items) return UI_OK;
    if (!items->collection || items->owner!=node.owner) return UI_ERROR_INVALID_ARGUMENT;
    // Row getters may run user code. Keep the view stable while matching.
    struct ReadingRows {
        ui_model& model;
        explicit ReadingRows(ui_model& source) : model(source) { ++model.callbacks; }
        ~ReadingRows() { --model.callbacks; }
    } reading(*items);
    const auto key=selection_key(node,binding);
    const auto& rows=items->collection->items;
    const auto preferred=items==node.items_source ? node.selected_identity : 0;
    const auto match=[&](const CollectionItem& row) {
        if (!row.model) {
            // A plain text collection has no model handle. Carry the one-based
            // row index only across the internal SelectedItem projection. The
            // selector immediately resolves it to a stable item identity.
            if (is_selector(node.kind) && key=="Value" && source.value.kind==UI_VALUE_STRING && row.text==source.text)
                result.integer=1+(&row-rows.data());
            return UI_OK;
        }
        Value candidate;
        if (auto status=read_selection_key(*row.model,key,candidate);status!=UI_OK) return status;
        if (candidate.equals(source)) result.model=row.model;
        return UI_OK;
    };
    if (preferred) {
        auto it=std::find_if(rows.begin(),rows.end(),[&](const auto& row){return row.identity==preferred;});
        if (it!=rows.end()) {
            if (auto status=match(*it);status!=UI_OK || result.model || result.integer) return status;
        }
    }
    for (const auto& row:rows) {
        if (row.identity==preferred) continue;
        if (auto status=match(row);status!=UI_OK || result.model || result.integer) return status;
    }
    return UI_OK;
}
// CLR equality, boxing and object identity belong to the managed adapter.
ui_result managed_selection(ui_node& node, const PropertyBinding& binding, ui_model* items, ui_binding_value& result)
{
    auto [owner, path] = binding_leaf(binding);
    if (!owner) return UI_ERROR_INVALID_ARGUMENT;
    auto resolver = owner->converters.find("__SunfleckSelectedItem");
    if (resolver == owner->converters.end() || resolver->second.output != UI_VALUE_MODEL) return UI_ERROR_INVALID_ARGUMENT;
    ui_binding_value args[4]{};
    args[3].kind=UI_VALUE_STRING;
    const auto key=Presentation(binding.format).key.value_or(node.selected_value_path);
    const auto key_path=binding_expand_currency(key);
    args[3].string=key_path.c_str();
    args[0].kind = UI_VALUE_STRING;
    args[0].string = path.c_str();
    args[1].kind = args[2].kind = UI_VALUE_MODEL;
    args[1].model = items;
    if (items && items == node.items_source && node.selected_identity) {
        if (auto status = ui_node_get_property(&node, UI_PROPERTY_SELECTED_ITEM, &args[2]); status != UI_OK) return status;
    }
    result = {};
    ++owner->callbacks;
    ui_result status;
    try { status = resolver->second.convert(resolver->second.context, args, 4, &result); }
    catch (...) { status = UI_ERROR_INVALID_STATE; }
    --owner->callbacks;
    if (status != UI_OK) return status;
    return result.kind == UI_VALUE_MODEL && (!result.model || result.model->owner == node.owner)
        ? UI_OK : UI_ERROR_INVALID_ARGUMENT;
}
struct FrozenTarget { Value value; bool clear=false; };
std::optional<FrozenTarget>& frozen_target(const ui_model::Property& source);
ui_result convert(ui_node& node, const PropertyBinding& binding, const Value& value, Value& target, bool& clear,
                  bool validate = true, std::optional<ui_model*> prepared_items = std::nullopt)
{
    // An unreachable leaf has no value to convert, format or write back. Most
    // targets fall through to their style/default. A null context must block
    // inheritance and a null SelectedItem must keep single selection active.
    const auto& source = binding.model->properties.at(binding.path);
    if (source.active_candidate) {
        auto candidate=*source.active_candidate;
        if (candidate.mode==UI_BIND_ONE_TIME) {
            if (auto& cached=frozen_target(source);cached) {
                target=cached->value;
                clear=cached->clear;
                return validate && !clear ? properties::validate(node,binding.property,target.value) : UI_OK;
            }
        }
        if (candidate.format.empty()) candidate.format=binding.format;
        else if (!binding.format.empty()) {
            const Presentation child(candidate.format),parent(binding.format);
            if (!parent.format.empty() && child.format.empty()) candidate.format.insert(0,parent.format);
            if (parent.target_null && !child.target_null) candidate.format+=std::string(1,31)+"N"+std::string(*parent.target_null);
        }
        const auto status=convert(node,candidate,value,target,clear,validate,prepared_items);
        // Cache the projection too. A later CLR formatting call would otherwise
        // read the live object instead of the value seen by this expression.
        if (candidate.mode==UI_BIND_ONE_TIME && status==UI_OK &&
            target.value.kind!=UI_VALUE_MODEL && target.value.kind!=UI_VALUE_COMMAND)
            frozen_target(source)=FrozenTarget{target,clear};
        return status;
    }
    const Presentation presentation(binding.format);
    const auto replacement=source.unresolved ? presentation.fallback :
        (source.is_null || (value.value.kind==UI_VALUE_MODEL && !value.value.model)) ? presentation.target_null : std::nullopt;
    if (replacement) {
        ui_property_descriptor descriptor{};
        descriptor.struct_size=sizeof(descriptor);
        descriptor.version=1;
        if (auto status=ui_property_describe(node.kind,binding.property,&descriptor);status!=UI_OK) return status;
        if (auto status=binding_parse_value(*replacement,descriptor.kind,target);status!=UI_OK) return status;
        return validate ? properties::validate(node,binding.property,target.value) : UI_OK;
    }
    if (node.numeric && canonical(binding.property) == UI_PROPERTY_TEXT) {
        // Localized display is an editor concern. Feed the full invariant
        // coefficient to the editor even when the CLR value has a format.
        char text[UI_DECIMAL_TEXT_CAPACITY]{};
        if (source.unresolved || source.is_null) {
            if (!node.numeric->options.nullable && !source.unresolved) return UI_ERROR_INVALID_ARGUMENT;
        } else if (value.value.kind == UI_VALUE_DECIMAL) {
            const auto number = ui_value_as_decimal(value.value);
            if (auto status = ui_decimal_format(&number, text, sizeof(text), nullptr); status != UI_OK) return status;
        } else if (value.value.kind == UI_VALUE_STRING && source.decimal_separator) {
            target = value;
            return UI_OK;
        } else return UI_ERROR_INVALID_ARGUMENT;
        if (binding.mode == UI_BIND_TWO_WAY && !source.writable_binding()) return UI_ERROR_INVALID_ARGUMENT;
        target.value.kind = UI_VALUE_STRING;
        target.text = text;
        target.repoint();
        return UI_OK;
    }
    const bool slider_number = node.kind == UI_SLIDER && (binding.property == UI_PROPERTY_VALUE ||
        (binding.property >= UI_PROPERTY_MINIMUM && binding.property <= UI_PROPERTY_SMALL_CHANGE));
    if (source.unresolved || (source.is_null && (slider_number || !source.managed))) {
        if (binding.property == UI_PROPERTY_DATA_CONTEXT || binding.property == UI_PROPERTY_SELECTED_ITEM) {
            target.value.kind = UI_VALUE_MODEL;
        } else if (slider_number && binding.property == UI_PROPERTY_VALUE) {
            target.value.kind = UI_VALUE_DOUBLE;
            target.value.number = std::clamp(0., node.minimum, node.maximum);
        } else if (binding.property == UI_PROPERTY_VALUE && devtools::range_control(node.kind) && node.minimum > 0) {
            target.value.kind = UI_VALUE_INT;
            target.value.integer = node.minimum;
        } else {
            clear = true;
        }
        return UI_OK;
    }
    // The leaf's type and setter may only have become known on this read.
    if (binding.mode == UI_BIND_TWO_WAY && binding.property != UI_PROPERTY_SELECTED_ITEMS &&
        (!source.writable_binding() || (binding.property == UI_PROPERTY_TEXT && !editable_text(source))))
        return UI_ERROR_INVALID_ARGUMENT;
    const auto& v = value.value;
    if (slider_number) {
        auto scalar = v;
        if (source.managed && (v.kind == UI_VALUE_STRING || v.kind == UI_VALUE_DECIMAL)) {
            if (auto status = project(binding, "__SunfleckNumber", UI_VALUE_DOUBLE, scalar, "Slider"); status != UI_OK)
                return status;
        }
        if (scalar.kind != UI_VALUE_INT && scalar.kind != UI_VALUE_DOUBLE) return UI_ERROR_INVALID_ARGUMENT;
        target.value.kind = UI_VALUE_DOUBLE;
        target.value.number = scalar.kind == UI_VALUE_DOUBLE ? scalar.number : double(scalar.integer);
        if (!std::isfinite(target.value.number)) return UI_ERROR_INVALID_ARGUMENT;
        return validate ? properties::validate(node, binding.property, target.value) : UI_OK;
    }
    if (visual_layout::dimension(binding.property) || visual_layout::scalar_metric(binding.property)) {
        const auto normalized=visual_layout::normalize(binding.property,v);
        if (auto status=binding_copy_value(normalized,target,visual_layout::scalar_metric(binding.property)?UI_VALUE_DOUBLE:UI_VALUE_LENGTH); status!=UI_OK) return status;
        return validate?properties::validate(node,binding.property,target.value):UI_OK;
    }
    if (canonical(binding.property) != UI_PROPERTY_TEXT && binding.property != UI_PROPERTY_VALUE) target = value;
    if (binding.property == UI_PROPERTY_LAYOUT_TRANSFORM || binding.property == UI_PROPERTY_RENDER_TRANSFORM || binding.property == UI_PROPERTY_RENDER_TRANSFORM_ORIGIN || binding.property == UI_PROPERTY_OPACITY || visual_layout::property(binding.property) || properties::metric(binding.property) || border::property(binding.property) || visual_state::property(binding.property) || text_format::property(binding.property)) return validate ? properties::validate(node, binding.property, v) : UI_OK;
    switch (canonical(binding.property)) {
    case UI_PROPERTY_TEXT: {
        std::string text;
        const std::string format(presentation.format);
        bool formatted=false;
        if (source.managed && (v.kind!=UI_VALUE_STRING || format.find("{0:")!=std::string::npos)) {
            ui_binding_value result{};
            if (v.kind==UI_VALUE_COMMAND) return UI_ERROR_INVALID_ARGUMENT;
            if (auto status=project(binding,"__SunfleckDisplayText",UI_VALUE_STRING,result,format.c_str()); status!=UI_OK) return status;
            text=result.string;
            formatted=true;
        } else if (v.kind == UI_VALUE_DECIMAL) {
            const auto number = ui_value_as_decimal(v);
            char buffer[UI_DECIMAL_TEXT_CAPACITY];
            if (auto status = ui_decimal_format(&number, buffer, sizeof(buffer), nullptr); status != UI_OK) return status;
            text = buffer;
            if (source.decimal_separator == ',') std::replace(text.begin(), text.end(), '.', ',');
        } else if (v.kind >= UI_VALUE_COMMAND) {
            return UI_ERROR_INVALID_ARGUMENT;
        } else if (v.kind == UI_VALUE_DOUBLE && (binding.mode == UI_BIND_TWO_WAY ||
                   (node.component_scope && node.component_scope->host->kind == UI_SLIDER &&
                    binding.model == node.component_scope->properties.get()))) {
            // An unchanged edit must round-trip even for small fractions.
            char buffer[64];
            auto result = std::to_chars(buffer, buffer + sizeof(buffer), v.number);
            if (result.ec != std::errc{}) return UI_ERROR_INVALID_ARGUMENT;
            text.assign(buffer, result.ptr);
        } else {
            text = v.kind == UI_VALUE_STRING ? value.text : v.kind == UI_VALUE_DOUBLE ? std::to_string(v.number)
                : v.kind == UI_VALUE_BOOL ? (v.integer ? "true" : "false") : std::to_string(v.integer);
            if (source.decimal_separator == ',') std::replace(text.begin(), text.end(), '.', ',');
        }
        if (!formatted && !format.empty()) {
            const auto at = format.find("{0}");
            if (at==std::string::npos) return UI_ERROR_INVALID_ARGUMENT;
            text = format.substr(0, at) + text + format.substr(at + 3);
        }
        ui_binding_value converted{}; converted.kind = UI_VALUE_STRING; converted.string = text.c_str();
        if (auto status = binding_copy_value(converted, target, converted.kind); status != UI_OK) return status;
        break;
    }
    case UI_PROPERTY_PLACEHOLDER_TEXT:
    case UI_PROPERTY_HEADER:
    case UI_PROPERTY_IS_READ_ONLY:
    case UI_PROPERTY_IS_CLEAR_BUTTON_ENABLED:
    case UI_PROPERTY_ACCEPTS_RETURN:
    case UI_PROPERTY_IS_EXPANDED:
    case UI_PROPERTY_IS_THREE_STATE:
    case UI_PROPERTY_IS_EQUAL_WIDTH:
    case UI_PROPERTY_IS_ENABLED:
        if (source.managed && v.kind==UI_VALUE_INT && source.clr_type=="System.Boolean?") {
            if (source.is_null) { clear=true; return UI_OK; }
            target.value.kind=UI_VALUE_BOOL;
        }
        break;
    case UI_PROPERTY_EXPAND_DIRECTION: break;
    case UI_PROPERTY_MAX_LENGTH:
    case UI_PROPERTY_MINIMUM: case UI_PROPERTY_MAXIMUM: case UI_PROPERTY_SMALL_CHANGE:
        if (v.kind != UI_VALUE_INT) return UI_ERROR_INVALID_ARGUMENT;
        break;
    case UI_PROPERTY_VALUE: {
        auto scalar=v;
        if (source.managed && (v.kind==UI_VALUE_STRING || v.kind==UI_VALUE_DECIMAL) && !boolean_target(node)) {
            if (source.is_null) { clear=true; return UI_OK; }
            if (auto status=project(binding,"__SunfleckNumber",UI_VALUE_DOUBLE,scalar); status!=UI_OK) return status;
        }
        if (scalar.kind != UI_VALUE_INT && scalar.kind != UI_VALUE_DOUBLE && !((boolean_target(node) || node.kind == UI_TREE_ITEM) && scalar.kind == UI_VALUE_BOOL)) { return UI_ERROR_INVALID_ARGUMENT; }
        const double number = scalar.kind == UI_VALUE_DOUBLE ? scalar.number : static_cast<double>(scalar.integer);
        // Other Value targets are integral. Never silently truncate fractional data.
        const auto limit = devtools::indexed(node.kind) || devtools::range_control(node.kind) ? unsigned(INT32_MAX) : devtools::value_maximum(node.kind);
        if (!std::isfinite(number) || number < 0 || number > limit || std::floor(number) != number) { return UI_ERROR_INVALID_ARGUMENT; }
        ui_binding_value converted{}; converted.kind = UI_VALUE_INT; converted.integer = static_cast<int64_t>(number);
        if (auto status = binding_copy_value(converted, target, converted.kind); status != UI_OK) return status;
        break;
    }
    case UI_PROPERTY_COMMAND_PARAMETER:
        if (source.managed) {
            target={};
            if (auto status=project(binding,"__SunfleckRawValue",UI_VALUE_MODEL,target.value); status!=UI_OK) return status;
        }
        break;
    case UI_PROPERTY_COMMAND:
        if (v.kind != UI_VALUE_COMMAND) { return UI_ERROR_INVALID_ARGUMENT; }
        break;
    case UI_PROPERTY_ICON: case UI_PROPERTY_APPEARANCE: case UI_PROPERTY_OVERFLOW:
    case UI_PROPERTY_ACCESSIBLE_NAME: case UI_PROPERTY_TOOL_TIP:
    case UI_PROPERTY_SOURCE:
        if (v.kind != UI_VALUE_STRING) return UI_ERROR_INVALID_ARGUMENT;
        break;
    case UI_PROPERTY_SELECTED_ITEM:
        if (source.managed) {
            if (auto status = managed_selection(node, binding, prepared_items.value_or(node.items_source), target.value); status != UI_OK)
                return status;
        } else if (v.kind != UI_VALUE_MODEL) {
            if (auto status=native_selection(node,binding,prepared_items.value_or(node.items_source),value,target.value);status!=UI_OK)
                return status;
        }
        break;
    case UI_PROPERTY_SELECTED_ITEMS: case UI_PROPERTY_ITEMS_SOURCE: case UI_PROPERTY_DATA_CONTEXT:
        if (v.kind != UI_VALUE_MODEL) return UI_ERROR_INVALID_ARGUMENT;
        break;
    default: return UI_ERROR_INVALID_ARGUMENT;
    }
    return validate ? properties::validate(node, binding.property, target.value) : UI_OK;
}
ui_result apply(ui_node& node, const PropertyBinding& binding, const Value& value)
{
    // Includes error recovery after a rejected write. The source must never
    // replace a OneWayToSource target, even with an unresolved-path default.
    if (binding.mode == UI_BIND_ONE_WAY_TO_SOURCE) return UI_OK;
    Value target;
    bool clear = false;
    if (auto status = convert(node, binding, value, target, clear, false); status != UI_OK) return status;
    struct Guard { ui_node& node; bool previous; ~Guard() { node.applying_binding = previous; } } guard{node, std::exchange(node.applying_binding, true)};
    if (clear) return ui_node_clear_property(&node, binding.property);
    return ui_node_set_property(&node, binding.property, &target.value);
}
struct DataMatch {
    ui_node* node;
    ui_node::TriggerSetter::DataCondition* condition;
    bool matches;
};
ui_result prepare_data_match(ui_node& node, ui_node::TriggerSetter::DataCondition& condition,
                             const Value* actual, std::vector<DataMatch>& updates)
{
    bool matches = false;
    if (actual) {
        Value expected;
        if (auto status = binding_parse_value(condition.literal,actual->value.kind,expected); status != UI_OK) return status;
        matches = actual->equals(expected);
    }
    if (matches != condition.matches) updates.push_back({&node,&condition,matches});
    return UI_OK;
}
ui_result prepare_data_context(ui_node& node, ui_model* model, std::vector<DataMatch>& updates)
{
    for (auto& trigger : node.triggers) for (auto& condition : trigger.data) {
        Value value;
        const Value* actual = nullptr;
        if (model) {
            if (auto status = ensure_model_path(*model, condition.path); status != UI_OK) return status;
            const auto found = model->properties.find(condition.path);
            if (found == model->properties.end()) return UI_ERROR_INVALID_ARGUMENT;
            const char* code = nullptr;
            if (auto status = read(*model,found->second,value,code); status != UI_OK) return status;
            if (!found->second.unresolved) actual = &value;
        }
        if (auto status = prepare_data_match(node,condition,actual,updates); status != UI_OK) return status;
    }
    return UI_OK;
}
ui_result commit_data_matches(std::vector<DataMatch>& updates)
{
    for (auto& update : updates) update.condition->matches = update.matches;
    ui_node* previous = nullptr;
    for (const auto& update : updates) {
        if (update.node == previous) continue;
        previous = update.node;
        if (auto status = properties::update_triggers(*previous); status != UI_OK) return status;
    }
    return UI_OK;
}
void refresh_selectors(ui_model& model, const std::string& path, ui_node* node)
{
    if (node->content_template &&
        ((node->content_template->path == path && binding_data_context(*node)==&model) ||
         (node->content_template->model_id==model.debug_id && (node->item_selector ? node->selector_depends_on(path) : node->item_selector_path==path))))
        queue_items_refresh(*node);
    if (node->parent && node->collection_item_id && node->local_data_context == &model &&
        node->inheritance_parent()->items_source && node->parent->tree_header != node) {
        const auto& owner = *node->inheritance_parent()->template_owner();
        const auto& styles = owner.container_styles;
        const auto& selection = owner.selection_templates;
        const auto affected = [&](ui_item_template_selector callback, const std::string& declared) {
            return callback ? owner.selector_depends_on(path) : declared == path;
        };
        if (affected(owner.item_selector, owner.item_selector_path) ||
            (selection && node->is_selected_item() && affected(selection->selector, selection->path)) ||
            (styles && affected(styles->selector, styles->path))) {
            node->item_selector_dirty = true;
            queue_items_refresh(*node->inheritance_parent());
        }
    }
    if (node->parent && node->item_owner()->table && node->local_data_context == &model && node->collection_item_id) {
        const auto& table = *node->item_owner()->table;
        for (uint32_t slot = 0; slot < table.visible; ++slot) {
            const auto& col = table.columns[table.logical_column(slot)];
            if (!col.width || !(col.selector ? node->parent->selector_depends_on(path) : col.selector_path == path)) continue;
            node->item_selector_dirty = true;
            queue_items_refresh(*node->inheritance_parent());
            break;
        }
    }
}

ui_result refresh(ui_model& model, const std::set<std::string>& paths)
{
    const bool all = paths.contains("");
    ui_result first = UI_OK;
    if (model.collection && (all || paths.contains("CurrentPosition"))) {
        for (auto& node : binding_app_nodes(model.owner)) {
            if (node->sync_currency && node->items_source==&model) {
                if (auto result=binding_sync_currency(*node,false);first==UI_OK) first=result;
            }
        }
    }
    for (const auto& [path, property] : model.properties) {
        if (!all && !paths.contains(path)) { continue; }
        // A callback selector can depend on a path without ever reading
        // its getter. Forward explicit notifications by name only.
        if (property.managed && !property.observed) {
            if (!all) for (auto& node : binding_app_nodes(model.owner)) {
                refresh_selectors(model, path, node.get());
            }
            continue;
        }
        // A converter/nested path used only by a priority expression must
        // run inside that expression so a failed candidate can fall through.
        if (!property.observed && model.dependents.contains(path)) {
            const auto& users=model.dependents.at(path);
            if (!users.empty() && std::all_of(users.begin(),users.end(),[&](const auto& name){
                auto found=model.properties.find(name);
                return found!=model.properties.end() && found->second.priority;
            })) continue;
        }
        Value value;
        const char* code = nullptr;
        const auto status = read(model, property, value, code);
        if (status != UI_OK && first == UI_OK) { first = status; }
        // Context changes can reconnect the same node's other bindings. Keep
        // only these rare targets in an owned snapshot before changing them.
        std::vector<std::pair<ui_node*, PropertyBinding>> contexts;
        if (model.has_context_targets) for (auto& node : binding_app_nodes(model.owner))
            for (const auto& binding : node->bindings)
                if (binding.property == UI_PROPERTY_DATA_CONTEXT && binding.model == &model && binding.path == path)
                    contexts.emplace_back(node.get(), binding);
        for (auto& [node, binding] : contexts) {
            if (std::none_of(node->bindings.begin(), node->bindings.end(), [&](const auto& current) {
                return current.property == UI_PROPERTY_DATA_CONTEXT && current.model == &model && current.path == path;
            })) continue;
            const auto applied = status == UI_OK ? apply(*node, binding, value) : status;
            outcome(*node, binding, applied, status == UI_OK ? apply_error(*node, binding.property, value.value.kind) : code,
                "refresh", "Context source cannot be applied to the target subtree");
            if (first == UI_OK && applied != UI_OK) first = applied;
        }
        for (auto& node : binding_app_nodes(model.owner)) {
            if (property.kind == UI_VALUE_COMMAND && !node->routed_command.empty()) {
                auto* scope = node->command_scope(node->routed_command);
                if (scope && !scope->command_bindings.contains(node->routed_command) &&
                    scope->command_paths.at(node->routed_command) == path && binding_data_context(*scope) == &model) {
                    auto* command = status == UI_OK ? value.value.command : nullptr;
                    node->set_command_enabled(command && command->owner == model.owner &&
                        (!command->query || node->allows(command)));
                }
            }
            if (node->table && status == UI_OK && binding_data_context(*node) == &model) {
                const auto result = refresh_grid_bindings(*node, &model, path, &value);
                if (first == UI_OK) first = result;
            }
            refresh_selectors(model, path, node.get());
            if (node->table && (node->table->sort_path == path || node->table->depth_path == path) && node->table->sorted_models.contains(model.debug_id)) {
                node->table->sorted_revision = -1;
                queue_items_refresh(*node);
            }
            if (status == UI_OK && !node->triggers.empty() && binding_data_context(*node) == &model) {
                std::vector<DataMatch> matches;
                for (auto& trigger : node->triggers) for (auto& condition : trigger.data) {
                    if (condition.path != path) continue;
                    const auto prepared = prepare_data_match(*node,condition,property.unresolved ? nullptr : &value,matches);
                    if (prepared != UI_OK && first == UI_OK) first = prepared;
                }
                if (auto updated = commit_data_matches(matches); updated != UI_OK && first == UI_OK) first = updated;
            }
            for (auto& binding : node->bindings) {
                if (binding.property == UI_PROPERTY_DATA_CONTEXT || binding.model != &model || binding.path != path) { continue; }
                if (property.unresolved || (binding.pending && !binding.normalize_on_blur && !current_receiver(binding))) {
                    binding.pending = false;
                    binding.normalize_on_blur = false;
                }
                if (binding.pending || binding.mode == UI_BIND_ONE_WAY_TO_SOURCE) continue;
                if (status != UI_OK) {
                    outcome(*node, binding, status, code, "read", "Model getter failed or returned an invalid value", code == std::string_view("getter_failed") ? nullptr : devtools::value_type(value.value.kind));
                    continue;
                }
                const auto applied = apply(*node, binding, value);
                outcome(*node, binding, applied, apply_error(*node, binding.property, value.value.kind), "refresh", "Source value cannot be applied to the target property");
                if (first == UI_OK && applied != UI_OK) { first = applied; }
            }
        }
    }
    if (model.collection && (all || paths.contains("Revision"))) {
        for (const auto& host : binding_app_nodes(model.owner)) {
            if (host->items_source == &model || (host->table && host->table->selection_model == model.debug_id)) queue_items_refresh(*host);
        }
        binding_app_dirty(model.owner);
    }
    const auto observers = model.observers;
    for (const auto& weak : observers) {
        if (auto observer = weak.lock()) {
            if (all) {
                const auto status = observer->notify("", false);
                if (first == UI_OK && status != UI_OK) first = status;
            } else for (const auto& path : paths) {
                const auto status = observer->notify(path, false);
                if (first == UI_OK && status != UI_OK) first = status;
            }
        }
    }
    std::erase_if(model.observers, [](const auto& weak) { return weak.expired(); });
    return first;
}
ui_result drain(ui_model& model)
{
    if (model.batch || model.notifying || model.callbacks) { return UI_OK; }
    model.notifying = true;
    struct Guard { ui_model& model; ~Guard() { model.notifying = false; } } guard{model};
    ui_result first = UI_OK;
    // Bound self-notification; callbacks cannot keep an event loop alive indefinitely.
    for (unsigned pass = 0; !model.pending.empty() && pass < 32; ++pass) {
        auto pending = std::exchange(model.pending, {});
        if (!pending.contains("")) {
            std::vector<std::string> changed(pending.begin(),pending.end());
            for (size_t i=0; i<changed.size(); ++i) {
                if (auto related=model.dependents.find(changed[i]); related!=model.dependents.end())
                    for (auto& path : related->second)
                        if (pending.insert(path).second) changed.push_back(path);
            }
        }
        const auto status = refresh(model, pending);
        if (first == UI_OK) { first = status; }
    }
    if (!model.pending.empty()) { model.pending.clear(); return UI_ERROR_INVALID_STATE; }
    return first;
}
}

ui_result binding_copy_value(const ui_binding_value& input, BindingValue& output, ui_value_kind expected)
{
    if (input.kind != expected || expected < UI_VALUE_STRING || expected > UI_VALUE_DECIMAL) return UI_ERROR_INVALID_ARGUMENT;
    if (expected == UI_VALUE_DECIMAL) {
        const auto number = ui_value_as_decimal(input);
        int order{};
        if (ui_decimal_compare(&number, &number, &order) != UI_OK) return UI_ERROR_INVALID_ARGUMENT;
    }
    if (expected == UI_VALUE_BOOL && input.integer != 0 && input.integer != 1) return UI_ERROR_INVALID_ARGUMENT;
    if (expected == UI_VALUE_DOUBLE && !std::isfinite(input.number)) return UI_ERROR_INVALID_ARGUMENT;
    if (expected == UI_VALUE_COLOR && (input.integer < 0 || uint64_t(input.integer) > UINT32_MAX)) return UI_ERROR_INVALID_ARGUMENT;
    if (expected == UI_VALUE_LENGTH && (input.integer < UI_LENGTH_PIXELS || input.integer > UI_LENGTH_INFINITY ||
        (input.integer == UI_LENGTH_PIXELS && (!std::isfinite(input.number) || input.number < 0)))) return UI_ERROR_INVALID_ARGUMENT;
    BindingValue next; next.value = input;
    if (expected == UI_VALUE_DECIMAL) next.value = ui_value_from_decimal(ui_value_as_decimal(input));
    if (const auto count = property_values::dimensions(expected)) {
        if (!input.geometry) return UI_ERROR_INVALID_ARGUMENT;
        std::memcpy(next.geometry.data(), input.geometry, count * sizeof(double));
        for (unsigned i = 0; i < count; ++i) {
            if (!std::isfinite(next.geometry[i]) || ((expected == UI_VALUE_SIZE || expected == UI_VALUE_CORNER_RADIUS) && next.geometry[i] < 0)) return UI_ERROR_INVALID_ARGUMENT;
        }
    }
    if (expected == UI_VALUE_STRING) {
        if (!input.string) return UI_ERROR_INVALID_ARGUMENT;
        next.text.assign(input.string);
    }
    output = std::move(next);
    return UI_OK;
}
ui_result binding_read_value(ui_model& model, const std::string& path, BindingValue& result)
{
    if (auto status=ensure_model_path(model,path); status!=UI_OK) return status;
    auto property = model.properties.find(path);
    if (property == model.properties.end()) return UI_ERROR_INVALID_ARGUMENT;
    const char* diagnostic = nullptr;
    return read(model,property->second,result,diagnostic);
}

std::string binding_expand_currency(std::string_view path)
{
    std::string result;
    bool index=false;
    for (size_t i=0;i<path.size();++i) {
        const auto ch=path[i];
        if (ch=='[') index=true;
        if (ch==']') index=false;
        if (ch=='/' && !index) {
            if (i) result+='.';
            result+="CurrentItem";
            if (i+1<path.size()) result+='.';
        } else result+=ch;
    }
    return result;
}
bool binding_path(std::string_view path)
{
    if (path.empty() || path.size() > resource_limits::path_bytes) { return false; }
    if (path==".") return true;
    try { (void)utf8_text::decode(path); } catch (const std::range_error&) { return false; }
    bool start = true, index=false, has_key=false, closed=false, slash=false;
    bool first=true;
    for (char c : path) {
        const bool initial=std::exchange(first,false);
        if (index) {
            if (c==']') { if (!has_key) return false; index=false; closed=true; start=false; }
            else if (c=='[' || static_cast<unsigned char>(c)<=32) return false;
            else has_key=true;
            continue;
        }
        if (c=='/') {
            if (start && !initial) return false;
            start=true; slash=true; closed=false; continue;
        }
        slash=false;
        if (c=='[') { index=true; has_key=false; continue; }
        if (c == '.') { if (start) { return false; } start = true; closed=false; continue; }
        if (closed || !(static_cast<unsigned char>(c)>=128 || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || (!start && c >= '0' && c <= '9'))) { return false; }
        start = false;
    }
    return (!start || slash) && !index;
}
ui_result binding_validate(ui_node& node, const ui_binding_options& options, const char** diagnostic)
{
    const Presentation presentation(options.string_format ? options.string_format : "");
    if (diagnostic) { *diagnostic = "Invalid target property, binding mode or format"; }
    if (options.struct_size != sizeof(options) || options.version != 1 || !options.path || !binding_path(options.path) ||
        !properties::valid(options.property) || options.mode < UI_BIND_ONE_WAY ||
        options.mode > UI_BIND_ONE_WAY_TO_SOURCE || options.trigger < UI_UPDATE_PROPERTY_CHANGED || options.trigger > UI_UPDATE_EXPLICIT ||
        !presentation.valid || !valid_format(presentation.format) ||
        (presentation.key && (options.property!=UI_PROPERTY_SELECTED_ITEM || !binding_path(*presentation.key)))) { return UI_ERROR_INVALID_ARGUMENT; }
    const auto p = canonical(options.property);
    ui_property_descriptor descriptor{}; descriptor.struct_size = sizeof(descriptor); descriptor.version = 1;
    if (ui_property_describe(node.kind, options.property, &descriptor) != UI_OK || !(descriptor.flags & UI_PROPERTY_BINDABLE)) return UI_ERROR_INVALID_ARGUMENT;
    if (options.mode == UI_BIND_ONE_WAY_TO_SOURCE && (p == UI_PROPERTY_SELECTED_ITEMS ||
        presentation.fallback || presentation.target_null || !writable(node, p))) {
        if (diagnostic) *diagnostic = "OneWayToSource requires an editable scalar target without display fallbacks";
        return UI_ERROR_INVALID_ARGUMENT;
    }
    if (options.mode == UI_BIND_TWO_WAY && !writable(node, p)) {
        if (diagnostic) {
            *diagnostic = options.property == UI_PROPERTY_CONTENT ? "Button.Content does not support TwoWay; use OneWay for model changes"
                : "TwoWay requires an editable Text or Value property; use OneWay for display";
        }
        return UI_ERROR_INVALID_ARGUMENT;
    }
    if (options.trigger != UI_UPDATE_PROPERTY_CHANGED && !writable(node, p)) {
        if (diagnostic) { *diagnostic = "LostFocus requires an editable Text or Value property"; }
        return UI_ERROR_INVALID_ARGUMENT;
    }
    if (!presentation.format.empty() && (p != UI_PROPERTY_TEXT || writes_source(options.mode) || (options.mode == UI_BIND_DEFAULT && is_editor(node.kind)))) {
        if (diagnostic) { *diagnostic = "StringFormat requires a OneWay or OneTime Text/Content binding"; }
        return UI_ERROR_INVALID_ARGUMENT;
    }
    return UI_OK;
}
void binding_detach(ui_node& node, ui_property property)
{
    if (!node.applying_binding) {
        if (node.item_states) {
            std::erase_if(*node.item_states, [&](const auto& b) {
                return b.expression_id && b.target == canonical(property);
            });
        }
        for (const auto& binding : node.declared_bindings) {
            if (canonical(binding.property) == canonical(property)) { devtools::recover(node, property, binding.path); }
        }
        std::erase_if(node.bindings, [&](const auto& b) {
            if (canonical(b.property) != canonical(property)) return false;
            if (b.invalid) binding_app_dirty(node.owner);
            return true;
        });
        std::erase_if(node.declared_bindings, [&](const auto& b) { return canonical(b.property) == canonical(property); });
    }
}
ui_result ui_node_clear_binding(ui_node* node, ui_property property)
{
    if (!node || !properties::valid(property)) { return UI_ERROR_INVALID_ARGUMENT; }
    if (const auto status = binding_app_check(node->owner); status != UI_OK) { return status; }
    binding_detach(*node, property);
    if (property == UI_PROPERTY_DATA_CONTEXT) node->data_context_edited = true;
    return UI_OK;
}
namespace {
ui_result collection_access(ui_model* model, bool edit) {
    if (!model) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status = binding_app_check(model->owner); status != UI_OK) return status;
    if (components::registry(model->owner).retiring == model) return UI_ERROR_INVALID_STATE;
    if (!model->collection || (edit && (model->collection->read_only || model->notifying || model->callbacks ||
        model->collection->moving_current))) return UI_ERROR_INVALID_STATE;
    return UI_OK;
}

ui_result read_current(void* data, ui_binding_value* value)
{
    const auto* row=static_cast<TextCollection*>(data)->current();
    if (row && !row->model) {
        value->kind=UI_VALUE_STRING;
        value->string=row->text.c_str();
    } else {
        value->kind=UI_VALUE_MODEL;
        value->model=row ? row->model : nullptr;
    }
    return UI_OK;
}

// Keep one position per projection. Identities survive moves and sorting, so
// equal labels and different occurrences of the same entity stay distinct.
ui_result change_current(ui_model& model, int64_t position, bool cancelable, int* on_item, bool reset=false)
{
    auto& view=*model.collection;
    if (on_item) *on_item=0;
    const auto size=static_cast<uint32_t>(view.items.size());
    if (position < -1 || position>size) return UI_ERROR_INVALID_ARGUMENT;
    const auto* row=position>=0 && position<size ? &view.items[size_t(position)] : nullptr;
    const uint64_t identity=row ? row->identity : 0;
    const bool item_changed=identity!=view.current_identity || reset;
    if (!item_changed && view.current_position==position && (size==0)==(view.current_count==0)) {
        view.current_count=size;
        if (on_item) *on_item=row!=nullptr;
        return UI_OK;
    }
    if (view.moving_current) return UI_ERROR_INVALID_STATE;
    struct Guard {
        ui_model& model;
        Guard(ui_model& m) : model(m) { model.collection->moving_current=true; ++model.callbacks; }
        ~Guard() { --model.callbacks; model.collection->moving_current=false; }
    } guard(model);
    std::set<std::string> changes{"CurrentPosition","IsCurrentBeforeFirst","IsCurrentAfterLast"};
    if (item_changed) changes.emplace("CurrentItem");
    if (view.current_changing && view.current_changing(view.current_context,position,cancelable) && cancelable) return UI_OK;
    view.current_position=position;
    view.current_identity=identity;
    view.current_count=size;
    auto& current=model.properties.at("CurrentItem");
    if (current.get==read_current) {
        current.kind=row && !row->model ? UI_VALUE_STRING : UI_VALUE_MODEL;
        current.unresolved=!row;
    }
    model.pending.merge(changes);
    if (on_item) *on_item=row!=nullptr;
    if (view.current_changed) view.current_changed(view.current_context);
    return UI_OK;
}

ui_result refresh_current(ui_model& model, bool reset=false)
{
    auto& view=*model.collection;
    auto pos=view.current_position;
    const auto size=static_cast<uint32_t>(view.items.size());
    int64_t match=-1;
    if (!reset && view.current_identity) {
        if (auto* row=view.current();row && row->identity==view.current_identity) match=pos;
        else {
            auto found=std::find_if(view.items.begin(),view.items.end(),[&](const auto& row){return row.identity==view.current_identity;});
            if (found!=view.items.end()) match=found-view.items.begin();
        }
    }
    if (auto status=ui_collection_adjust_position(reset ? -1 : pos,reset ? 0 : view.current_count,size,match,&pos);status!=UI_OK) return status;
    if (auto status=change_current(model,pos,false,nullptr,reset);status!=UI_OK) return status;
    return drain(model);
}
}

ui_result ui_collection_adjust_position(int64_t previous,uint32_t count,uint32_t next_count,int64_t match,int64_t* position)
{
    if (!position || previous < -1 || previous>count || match < -1 || match>=next_count) return UI_ERROR_INVALID_ARGUMENT;
    if (!next_count) *position=-1;
    else if (!count) *position=0;
    else if (previous<0) *position=-1;
    else if (previous==count) *position=next_count;
    else *position=match>=0 ? match : std::min<int64_t>(previous,next_count-1);
    return UI_OK;
}

ui_result ui_collection_get_current(ui_model* model,ui_collection_current* current)
{
    if (!current) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status=collection_access(model,false);status!=UI_OK) return status;
    const auto& view=*model->collection;
    auto* row=view.current();
    *current={view.current_position,view.current_identity,row ? row->model : nullptr,row ? row->text.c_str() : nullptr,
        view.current_count==0 || view.current_position<0,view.current_count==0 || view.current_position>=view.current_count};
    return UI_OK;
}

ui_result ui_collection_set_current_handlers(ui_model* model,ui_current_changing changing,ui_current_changed changed,void* context)
{
    if (auto status=collection_access(model,false);status!=UI_OK) return status;
    if (model->callbacks || model->notifying || model->collection->moving_current) return UI_ERROR_INVALID_STATE;
    auto& view=*model->collection;
    view.current_changing=changing;
    view.current_changed=changed;
    view.current_context=context;
    return UI_OK;
}

ui_result ui_collection_move_current_to_position(ui_model* model,int64_t position,int* on_item)
{
    if (auto status=collection_access(model,false);status!=UI_OK) return status;
    if (model->collection->moving_current || model->callbacks) return UI_ERROR_INVALID_STATE;
    try {
        if (auto status=change_current(*model,position,true,on_item);status!=UI_OK) return status;
        return drain(*model);
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
      catch (...) { return UI_ERROR_INVALID_STATE; }
}
ui_result ui_collection_move_current_to_identity(ui_model* model,uint64_t identity,int* on_item)
{
    if (auto status=collection_access(model,false);status!=UI_OK) return status;
    const auto& rows=model->collection->items;
    auto found=std::find_if(rows.begin(),rows.end(),[identity](const auto& row){return row.identity==identity;});
    return ui_collection_move_current_to_position(model,found==rows.end() ? -1 : found-rows.begin(),on_item);
}
ui_result ui_collection_move_current_to_first(ui_model* model,int* on_item)
{
    if (auto status=collection_access(model,false);status!=UI_OK) return status;
    return ui_collection_move_current_to_position(model,model->collection->items.empty() ? -1 : 0,on_item);
}
ui_result ui_collection_move_current_to_last(ui_model* model,int* on_item)
{
    if (auto status=collection_access(model,false);status!=UI_OK) return status;
    return ui_collection_move_current_to_position(model,int64_t(model->collection->items.size())-1,on_item);
}
ui_result ui_collection_move_current_to_next(ui_model* model,int* on_item)
{
    ui_collection_current current{};
    if (auto status=ui_collection_get_current(model,&current);status!=UI_OK) return status;
    return ui_collection_move_current_to_position(model,current.position+(current.after_last ? 0 : 1),on_item);
}
ui_result ui_collection_move_current_to_previous(ui_model* model,int* on_item)
{
    ui_collection_current current{};
    if (auto status=ui_collection_get_current(model,&current);status!=UI_OK) return status;
    return ui_collection_move_current_to_position(model,current.position-(current.before_first ? 0 : 1),on_item);
}

ui_result ui_model_enable_text_collection(ui_model* model) {
    if (!model) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status = binding_app_check(model->owner); status != UI_OK) return status;
    if (components::registry(model->owner).retiring == model) return UI_ERROR_INVALID_STATE;
    if (model->collection) return UI_OK;
    if (model->notifying || model->callbacks || model->properties.contains("Count") || model->properties.contains("Revision")) return UI_ERROR_INVALID_STATE;
    try {
        auto collection = std::make_unique<TextCollection>();
        decltype(model->properties) paths;
        auto count = +[](void* data, ui_binding_value* result) -> ui_result {
            result->kind = UI_VALUE_INT;
            result->integer = static_cast<TextCollection*>(data)->items.size();
            return UI_OK;
        };
        auto revision = +[](void* data, ui_binding_value* result) -> ui_result {
            result->kind = UI_VALUE_INT;
            result->integer = static_cast<TextCollection*>(data)->revision;
            return UI_OK;
        };
        paths.emplace("Count", ui_model::Property{UI_VALUE_INT,count,nullptr,collection.get()});
        paths.emplace("Revision", ui_model::Property{UI_VALUE_INT,revision,nullptr,collection.get()});
        // A typed adapter may have supplied a CLR/scalar projection before
        // enabling the collection. Keep it while sharing the native cursor.
        auto& current=paths.emplace("CurrentItem",ui_model::Property{UI_VALUE_MODEL,read_current,nullptr,collection.get()}).first->second;
        current.unresolved=true;
        paths.emplace("CurrentPosition",ui_model::Property{UI_VALUE_INT,[](void* data,ui_binding_value* value){
            value->kind=UI_VALUE_INT;
            value->integer=static_cast<TextCollection*>(data)->current_position;
            return UI_OK;
        },nullptr,collection.get()});
        paths.emplace("IsCurrentBeforeFirst",ui_model::Property{UI_VALUE_BOOL,[](void* data,ui_binding_value* value){
            auto& view=*static_cast<TextCollection*>(data);
            value->kind=UI_VALUE_BOOL;
            value->integer=!view.current_count || view.current_position<0;
            return UI_OK;
        },nullptr,collection.get()});
        paths.emplace("IsCurrentAfterLast",ui_model::Property{UI_VALUE_BOOL,[](void* data,ui_binding_value* value){
            auto& view=*static_cast<TextCollection*>(data);
            value->kind=UI_VALUE_BOOL;
            value->integer=!view.current_count || view.current_position>=view.current_count;
            return UI_OK;
        },nullptr,collection.get()});
        binding_collections(model->owner).insert(model);
        model->properties.merge(paths);
        model->collection = std::move(collection);
        return UI_OK;
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
}

namespace {
std::vector<CollectionItem> project_items(const ui_model* source, ui_collection_sort sort, const std::string& filter)
{
    std::vector<CollectionItem> result;
    if (!source) return result;
    for (const auto& item : source->collection->items)
        if (item.text.find(filter) != std::string::npos) result.push_back(item);
    if (sort != UI_COLLECTION_SOURCE_ORDER) {
        std::stable_sort(result.begin(),result.end(),[sort](const auto& left,const auto& right){
            return sort == UI_COLLECTION_ASCENDING ? left.text < right.text : right.text < left.text;
        });
    }
    return result;
}
// Materialize each key exactly once, before sorting or replacing the view.
// Never run model callbacks from the comparison function.
ui_result order_decimals(std::vector<CollectionItem>& items, const std::string& path, ui_collection_sort sort)
{
    if (path.empty()) return UI_OK;
    struct Key { ui_binding_value value; bool missing; };
    std::unordered_map<ui_model*, Key> keys;
    for (const auto& item : items) {
        auto* row = item.model;
        if (!row) return UI_ERROR_INVALID_ARGUMENT;
        if (keys.contains(row)) continue;
        BindingValue value;
        if (auto result = binding_read_value(*row, path, value); result != UI_OK) return result;
        const auto& property = row->properties.at(path);
        if (value.value.kind != UI_VALUE_DECIMAL) return UI_ERROR_INVALID_ARGUMENT;
        keys.emplace(row, Key{value.value, property.is_null || property.unresolved});
    }
    std::stable_sort(items.begin(), items.end(), [&](const auto& a, const auto& b) {
        const auto& left = keys.at(a.model);
        const auto& right = keys.at(b.model);
        const int order = left.missing || right.missing ? int(right.missing) - int(left.missing)
            : property_values::compare_decimal(left.value, right.value);
        return sort == UI_COLLECTION_ASCENDING ? order < 0 : order > 0;
    });
    return UI_OK;
}

// Materialize once per distinct row, keeping user code out of the comparator.
// Equal keys preserve the projected sort order and every source occurrence.
ui_result group_items(std::vector<CollectionItem>& items, const std::vector<std::string>& paths,
                      std::vector<TextCollection::Group>& groups)
{
    if (paths.empty()) return UI_OK;
    std::unordered_map<ui_model*,std::vector<std::string>> keys;
    for (const auto& item : items) {
        if (!item.model) return UI_ERROR_INVALID_ARGUMENT;
        auto [entry,inserted] = keys.try_emplace(item.model);
        if (!inserted) continue;
        for (const auto& path : paths) {
            BindingValue field;
            if (auto status = binding_read_value(*item.model,path,field); status != UI_OK) return status;
            const auto& property = item.model->properties.at(path);
            const auto& value = field.value;
            auto& key = entry->second.emplace_back();
            if (property.is_null || property.unresolved) continue;
            if (value.kind == UI_VALUE_STRING) key = field.text;
            else if (value.kind == UI_VALUE_BOOL) key = value.integer ? "true" : "false";
            else if (value.kind == UI_VALUE_INT || value.kind == UI_VALUE_ENUM) key = std::to_string(value.integer);
            else if (value.kind == UI_VALUE_DOUBLE) {
                char buffer[64];
                auto converted = std::to_chars(buffer,buffer+sizeof(buffer),value.number);
                if (converted.ec != std::errc{}) return UI_ERROR_INVALID_ARGUMENT;
                key.assign(buffer,converted.ptr);
            } else if (value.kind == UI_VALUE_DECIMAL) {
                const auto decimal = ui_value_as_decimal(value);
                char buffer[UI_DECIMAL_TEXT_CAPACITY];
                if (auto status = ui_decimal_format(&decimal,buffer,sizeof(buffer),nullptr); status != UI_OK) return status;
                key = buffer;
            } else return UI_ERROR_INVALID_ARGUMENT;
        }
    }
    std::stable_sort(items.begin(),items.end(),[&](const auto& a,const auto& b) {
        return keys.at(a.model) < keys.at(b.model);
    });
    std::vector<size_t> active(paths.size());
    for (uint32_t i=0; i<items.size(); ++i) {
        const auto& key = keys.at(items[i].model);
        bool changed = i == 0;
        for (uint32_t level=0; level<key.size(); ++level) {
            changed = changed || groups[active[level]].key != key[level];
            if (changed) {
                active[level] = groups.size();
                groups.push_back({i,0,level,key[level]});
            }
            ++groups[active[level]].count;
        }
    }
    return UI_OK;
}

ui_result publish_view(ui_model& model, std::vector<CollectionItem> items, bool grouped, bool reset=false,
                       std::optional<std::vector<std::string>> paths={},
                       std::optional<std::vector<TextCollection::Group>> staged={})
{
    auto& view = *model.collection;
    const auto& levels = paths ? *paths : view.group_paths;
    std::vector<TextCollection::Group> groups;
    if (staged) groups = std::move(*staged);
    else if (auto status = group_items(items,levels,groups); status != UI_OK) return status;
    if (!view.decimal_key.empty() || !levels.empty()) {
        auto subscription = std::make_shared<ModelObserver>();
        subscription->notify = [&model](const std::string& changed, bool destroyed) {
            auto& self = *model.collection;
            if (destroyed || !self.source || (!changed.empty() && changed != self.decimal_key &&
                std::find(self.group_paths.begin(),self.group_paths.end(),changed) == self.group_paths.end())) return UI_OK;
            auto next = project_items(self.source, self.decimal_key.empty() ? self.sort : UI_COLLECTION_SOURCE_ORDER, self.filter);
            if (auto status = order_decimals(next, self.decimal_key, self.sort); status != UI_OK) return status;
            return publish_view(model, std::move(next), self.group_by_label);
        };
        std::unordered_set<ui_model*> seen;
        for (auto& item : items) {
            if (!seen.insert(item.model).second) continue;
            auto& listeners = item.model->observers;
            std::erase_if(listeners, [](const auto& weak) { return weak.expired(); });
            listeners.push_back(subscription);
        }
        view.sort_subscription = std::move(subscription);
    } else view.sort_subscription.reset();
    if (grouped) {
        std::map<std::string, size_t> indices;
        std::vector<std::vector<CollectionItem>> buckets;
        for (auto& item : items) {
            auto [group, inserted] = indices.try_emplace(item.text, buckets.size());
            if (inserted) buckets.emplace_back();
            buckets[group->second].push_back(std::move(item));
        }
        items.clear();
        for (auto& bucket : buckets) {
            groups.push_back({static_cast<uint32_t>(items.size()), static_cast<uint32_t>(bucket.size()),0,bucket.front().text});
            for (auto& item : bucket) items.push_back(std::move(item));
        }
    }
    std::set<std::string> changed{"Revision"};
    if (view.items.size() != items.size()) changed.emplace("Count");
    view.items.swap(items);
    view.groups.swap(groups);
    if (view.source && view.source->collection->label_revision >= 0) view.label_revision = view.revision+1;
    if (paths) view.group_paths = std::move(*paths);
    view.group_by_label = grouped;
    ++view.revision;
    model.pending.merge(changed);
    return refresh_current(model,reset);
}
}
static ui_result set_view(ui_model* model, ui_model* source, ui_collection_sort sort, const char* filter, const char* key)
{
    if (!model || !source || source->owner != model->owner || !filter ||
        sort < UI_COLLECTION_SOURCE_ORDER || sort > UI_COLLECTION_DESCENDING) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status = collection_access(source,false); status != UI_OK) return status;
    if (model->callbacks || model->notifying || source->notifying || source->callbacks) return UI_ERROR_INVALID_STATE;
    if (model->collection && !model->collection->read_only && model->collection->revision) return UI_ERROR_INVALID_STATE;
    for (auto* ancestor = source; ancestor; ancestor = ancestor->collection->source)
        if (ancestor == model) return UI_ERROR_INVALID_ARGUMENT;
    try {
        std::string match(filter);
        (void)utf8_text::decode(match);
        std::string decimal_key(key);
        auto result = project_items(source, decimal_key.empty() ? sort : UI_COLLECTION_SOURCE_ORDER, match);
        if (auto status = order_decimals(result, decimal_key, sort); status != UI_OK) return status;
        // Validate the existing grouping against a replacement source before
        // switching subscriptions or invalidating any surviving selection.
        std::vector<TextCollection::Group> groups;
        if (model->collection) {
            if (auto status = group_items(result,model->collection->group_paths,groups); status != UI_OK) return status;
        }
        auto subscription = std::make_shared<ModelObserver>();
        subscription->notify = [model,source](const std::string& path,bool destroyed) {
            auto& view = *model->collection;
            if (view.source != source || (!path.empty() && path != "Revision")) return UI_OK;
            if (destroyed) { view.source = nullptr; view.subscription.reset(); }
            auto next = project_items(view.source, view.decimal_key.empty() ? view.sort : UI_COLLECTION_SOURCE_ORDER, view.filter);
            if (auto status = order_decimals(next, view.decimal_key, view.sort); status != UI_OK) return status;
            return publish_view(*model, std::move(next), view.group_by_label);
        };
        source->observers.reserve(source->observers.size()+1);
        if (auto status = ui_model_enable_text_collection(model); status != UI_OK) return status;
        auto& view = *model->collection;
        // IDs belong to their source. Changing the source starts a new selection domain.
        const bool reset=view.source!=source;
        if (reset)
            for (auto& host : binding_app_nodes(model->owner))
                if (host->items_source == model) host->realized_source_id = 0;
        source->observers.push_back(subscription);
        view.subscription = std::move(subscription);
        view.source = source;
        view.decimal_key = std::move(decimal_key);
        view.sort = sort;
        view.filter = std::move(match);
        view.read_only = true;
        return publish_view(*model,std::move(result),view.group_by_label,reset,{},std::move(groups));
    } catch (const std::range_error&) { return UI_ERROR_INVALID_ARGUMENT; }
      catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
}

ui_result ui_collection_set_view(ui_model* model, ui_model* source, ui_collection_sort sort, const char* filter)
{
    return set_view(model, source, sort, filter, "");
}
ui_result ui_collection_set_decimal_view(ui_model* model, ui_model* source, const char* path, ui_collection_sort sort, const char* filter)
{
    if (!path || !binding_path(path) || sort == UI_COLLECTION_SOURCE_ORDER) return UI_ERROR_INVALID_ARGUMENT;
    return set_view(model, source, sort, filter, path);
}
ui_result ui_collection_set_group_by_label(ui_model* model, uint32_t enabled) {
    if (enabled > 1) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status = collection_access(model,false); status != UI_OK) return status;
    auto& view = *model->collection;
    if (!view.read_only || model->callbacks || model->notifying) return UI_ERROR_INVALID_STATE;
    if (view.group_by_label == (enabled != 0) && view.group_paths.empty()) return UI_OK;
    try {
        auto items = project_items(view.source, view.decimal_key.empty() ? view.sort : UI_COLLECTION_SOURCE_ORDER, view.filter);
        if (auto status = order_decimals(items, view.decimal_key, view.sort); status != UI_OK) return status;
        return publish_view(*model, std::move(items), enabled != 0, false, std::vector<std::string>{});
    }
    catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
}
ui_result ui_collection_set_group_paths(ui_model* model, const char* const* paths, uint32_t count)
{
    if (count && !paths) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status = collection_access(model,false); status != UI_OK) return status;
    auto& view = *model->collection;
    if (!view.read_only || model->callbacks || model->notifying) return UI_ERROR_INVALID_STATE;
    try {
        std::vector<std::string> levels;
        for (uint32_t i=0; i<count; ++i) {
            if (!paths[i] || !binding_path(paths[i])) return UI_ERROR_INVALID_ARGUMENT;
            levels.emplace_back(paths[i]);
        }
        if (!view.group_by_label && view.group_paths == levels) return UI_OK;
        auto items = project_items(view.source,view.decimal_key.empty() ? view.sort : UI_COLLECTION_SOURCE_ORDER,view.filter);
        if (auto status = order_decimals(items,view.decimal_key,view.sort); status != UI_OK) return status;
        return publish_view(*model,std::move(items),false,false,std::move(levels));
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
      catch (const std::exception&) { return UI_ERROR_INVALID_ARGUMENT; }
}

ui_result ui_collection_set_group_ranges(ui_model* model, const ui_collection_group_range* ranges, uint32_t count)
{
    if (count && !ranges) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status = collection_access(model,true); status != UI_OK) return status;
    auto& view = *model->collection;
    try {
        std::vector<TextCollection::Group> groups;
        // Each sibling list must cover the entire parent exactly once.
        struct Partition { uint32_t next, end; };
        std::vector<Partition> stack;
        if (count) stack.push_back({0,static_cast<uint32_t>(view.items.size())});
        for (uint32_t i=0; i<count; ++i) {
            const auto& range = ranges[i];
            if (!range.key || !range.count || range.level > stack.size()) return UI_ERROR_INVALID_ARGUMENT;
            while (stack.size() > size_t(range.level)+1) {
                if (stack.back().next != stack.back().end) return UI_ERROR_INVALID_ARGUMENT;
                stack.pop_back();
            }
            if (range.level == stack.size()) {
                if (groups.empty()) return UI_ERROR_INVALID_ARGUMENT;
                const auto& parent = groups.back();
                stack.push_back({parent.first,parent.first+parent.count});
            }
            auto& partition = stack.back();
            if (partition.next != range.first || range.count > partition.end-partition.next) return UI_ERROR_INVALID_ARGUMENT;
            partition.next += range.count;
            (void)utf8_text::decode(range.key);
            groups.push_back({range.first,range.count,range.level,range.key});
        }
        for (const auto& part : stack) if (part.next != part.end) return UI_ERROR_INVALID_ARGUMENT;
        if (view.groups == groups) return UI_OK;
        if (view.revision == INT64_MAX) return UI_ERROR_INVALID_STATE;
        model->pending.emplace("Revision");
        view.groups.swap(groups);
        ++view.revision;
        return drain(*model);
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
      catch (const std::exception&) { return UI_ERROR_INVALID_ARGUMENT; }
}

ui_result ui_collection_group_at(ui_model* model, uint32_t index, ui_collection_group_range* range)
{
    if (!range) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status = collection_access(model,false); status != UI_OK) return status;
    const auto& groups = model->collection->groups;
    if (index >= groups.size()) return UI_ERROR_INVALID_ARGUMENT;
    const auto& group = groups[index];
    *range = {group.key.c_str(),group.first,group.count,group.level};
    return UI_OK;
}

ui_result ui_collection_group_count(ui_model* model, uint32_t* count) {
    if (!count) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status = collection_access(model,false); status != UI_OK) return status;
    *count = static_cast<uint32_t>(model->collection->groups.size());
    return UI_OK;
}
ui_result ui_collection_group(ui_model* model, uint32_t index, const char** key, uint32_t* first, uint32_t* count) {
    if (!key || !first || !count) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status = collection_access(model,false); status != UI_OK) return status;
    auto& view = *model->collection;
    if (index >= view.groups.size()) return UI_ERROR_INVALID_ARGUMENT;
    const auto& group = view.groups[index];
    *first = group.first;
    *count = group.count;
    *key = group.key.c_str();
    return UI_OK;
}

ui_result ui_collection_size(ui_model* model, uint32_t* count) {
    if (!count) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status = collection_access(model,false); status != UI_OK) return status;
    *count = static_cast<uint32_t>(model->collection->items.size());
    return UI_OK;
}

ui_result ui_collection_item(ui_model* model, uint32_t index, uint64_t* identity, const char** text) {
    if (!identity || !text) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status = collection_access(model,false); status != UI_OK) return status;
    const auto& items = model->collection->items;
    if (index >= items.size()) return UI_ERROR_INVALID_ARGUMENT;
    *identity = items[index].identity;
    *text = items[index].text.c_str();
    return UI_OK;
}

ui_result ui_collection_item_model(ui_model* model, uint32_t index, ui_model** context) {
    if (!context) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status = collection_access(model,false); status != UI_OK) return status;
    if (index >= model->collection->items.size()) return UI_ERROR_INVALID_ARGUMENT;
    *context = model->collection->items[index].model;
    return UI_OK;
}

ui_result ui_collection_splice(ui_model* model, uint32_t index, uint32_t removed,
                               const char* const* inserted, uint32_t count) {
    return ui_collection_splice_models(model,index,removed,inserted,nullptr,count);
}

ui_result ui_collection_splice_models(ui_model* model, uint32_t index, uint32_t removed,
                               const char* const* inserted, ui_model* const* contexts, uint32_t count) {
    if (auto status = collection_access(model,true); status != UI_OK) return status;
    auto& collection = *model->collection;
    auto& items = collection.items;
    if (index > items.size() || removed > items.size()-index || (count && !inserted) ||
        items.size()-removed > UINT32_MAX-count) return UI_ERROR_INVALID_ARGUMENT;
    if (!removed && !count) return UI_OK;
    if (collection.revision == INT64_MAX || UINT64_MAX-collection.next_identity < count) return UI_ERROR_INVALID_STATE;
    try {
        std::vector<CollectionItem> added;
        added.reserve(count);
        for (uint32_t i=0; i<count; ++i) {
            if (!inserted[i]) return UI_ERROR_INVALID_ARGUMENT;
            (void)utf8_text::decode(inserted[i]);
            auto* context = contexts ? contexts[i] : nullptr;
            if (context && context->owner != model->owner) return UI_ERROR_INVALID_ARGUMENT;
            if (context && components::registry(model->owner).retiring == context) return UI_ERROR_INVALID_STATE;
            added.push_back({collection.next_identity+i,inserted[i],context});
        }
        std::set<std::string> changes{"Revision"};
        if (removed != count) changes.emplace("Count");
        const size_t required = items.size()-removed+count;
        if (required > items.capacity())
            items.reserve(std::max(required, items.capacity() + items.capacity()/2));
        auto at = items.erase(items.begin()+index,items.begin()+index+removed);
        items.insert(at,std::make_move_iterator(added.begin()),std::make_move_iterator(added.end()));
        collection.next_identity += count;
        collection.groups.clear();
        ++collection.revision;
        model->pending.merge(changes);
        return refresh_current(*model);
    } catch (const std::range_error&) { return UI_ERROR_INVALID_ARGUMENT; }
      catch (const std::length_error&) { return UI_ERROR_OUT_OF_MEMORY; }
      catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
}

ui_result ui_collection_set_selection_handler(ui_model* model, void (*changed)(void*), void* context)
{
    if (auto status = collection_access(model,true); status != UI_OK) return status;
    model->collection->selection_changed = changed;
    model->collection->selection_context = context;
    return UI_OK;
}

static ui_result reconcile_rows(ui_model* model, const ui_collection_entry* entries, uint32_t count, bool relabel)
{
    if (auto status = collection_access(model,true); status != UI_OK) return status;
    if (count && !entries) return UI_ERROR_INVALID_ARGUMENT;
    auto& collection = *model->collection;
    try {
        // Stage the whole permutation before publishing a single revision. No
        // observer can see temporarily missing rows or receive intermediate moves.
        const auto& previous = collection.items;
        bool changed = previous.size() != count;
        bool labels_changed = false;
        std::vector<bool> used(previous.size());
        std::vector<CollectionItem> items;
        items.reserve(count);
        auto identity = collection.next_identity;
        for (uint32_t i = 0; i < count; ++i) {
            const auto& entry = entries[i];
            const auto index = entry.previous_index;
            if (index == UINT32_MAX) {
                if (!entry.label || (entry.model && entry.model->owner != model->owner)) return UI_ERROR_INVALID_ARGUMENT;
                if (entry.model && components::registry(model->owner).retiring == entry.model) return UI_ERROR_INVALID_STATE;
                if (identity == UINT64_MAX) return UI_ERROR_INVALID_STATE;
                (void)utf8_text::decode(entry.label);
                items.push_back({identity++,entry.label,entry.model});
            } else {
                if (index >= previous.size() || used[index]) return UI_ERROR_INVALID_ARGUMENT;
                used[index] = true;
                items.push_back(previous[index]);
                if (relabel) {
                    if (!entry.label) return UI_ERROR_INVALID_ARGUMENT;
                    if (items.back().text != entry.label) {
                        (void)utf8_text::decode(entry.label);
                        items.back().text = entry.label;
                        labels_changed = changed = true;
                    }
                }
            }
            changed |= index != i;
        }
        if (!changed) return UI_OK;
        if (collection.revision == INT64_MAX) return UI_ERROR_INVALID_STATE;
        std::set<std::string> changes{"Revision"};
        if (previous.size() != count) changes.emplace("Count");
        collection.items.swap(items);
        collection.next_identity = identity;
        collection.groups.clear();
        ++collection.revision;
        if (labels_changed) collection.label_revision = collection.revision;
        model->pending.merge(changes);
        return refresh_current(*model);
    } catch (const std::range_error&) { return UI_ERROR_INVALID_ARGUMENT; }
      catch (const std::length_error&) { return UI_ERROR_OUT_OF_MEMORY; }
      catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
}

ui_result ui_collection_reconcile(ui_model* model, const ui_collection_entry* entries, uint32_t count)
{
    return reconcile_rows(model,entries,count,false);
}

ui_result ui_collection_reconcile_labeled(ui_model* model, const ui_collection_entry* entries, uint32_t count)
{
    return reconcile_rows(model,entries,count,true);
}

ui_result ui_collection_move(ui_model* model, uint32_t index, uint32_t count, uint32_t destination) {
    if (auto status = collection_access(model,true); status != UI_OK) return status;
    auto& collection = *model->collection;
    auto& items = collection.items;
    if (index > items.size() || count > items.size()-index || destination > items.size()-count)
        return UI_ERROR_INVALID_ARGUMENT;
    if (!count || index == destination) return UI_OK;
    if (collection.revision == INT64_MAX) return UI_ERROR_INVALID_STATE;
    try {
        std::set<std::string> changes{"Revision"};
        auto begin = items.begin();
        if (destination < index) std::rotate(begin+destination,begin+index,begin+index+count);
        else std::rotate(begin+index,begin+index+count,begin+destination+count);
        collection.groups.clear();
        ++collection.revision;
        model->pending.merge(changes);
        return refresh_current(*model);
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
}
ui_result ui_model_set_data_type(ui_model* model, const char* type)
{
    if (!model || !type || !binding_path(type)) return UI_ERROR_INVALID_ARGUMENT;
    if (auto result = binding_app_check(model->owner); result != UI_OK) return result;
    if (model->callbacks || model->notifying || !model->data_type.empty()) return UI_ERROR_INVALID_STATE;
    try {
        model->data_type = type;
        for (auto& node : binding_app_nodes(model->owner)) {
            if (node->content_template && node->content_template->model_id==model->debug_id)
                queue_items_refresh(*node);
            if (node->local_data_context == model && node->collection_item_id && node->parent &&
                node->inheritance_parent()->items_source && node->parent->tree_header != node.get() &&
                (node->item_owner()->table || supports_item_selector(node->inheritance_parent()->template_owner()->kind))) {
                node->item_selector_dirty = true;
                queue_items_refresh(*node->inheritance_parent());
            }
        }
        return UI_OK;
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
}

ui_result ui_model_add_property(ui_model* model, const ui_model_property* property)
{
    if (!model || !property || property->struct_size != sizeof(*property) || property->version != 1 || !property->path ||
        !binding_path(property->path) || !property->get || property->kind < UI_VALUE_STRING || property->kind > UI_VALUE_DECIMAL) { return UI_ERROR_INVALID_ARGUMENT; }
    if (const auto status = binding_app_check(model->owner); status != UI_OK) { return status; }
    if (model->callbacks || model->notifying) { return UI_ERROR_INVALID_STATE; }
    try {
        return model->properties.emplace(property->path, ui_model::Property{property->kind, property->get, property->set, property->context}).second ? UI_OK : UI_ERROR_INVALID_ARGUMENT;
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
}
namespace {
struct DecimalProperty {
    ui_model* model;
    std::string path;
    ui_decimal* storage;
    int* present;
    bool typed;
    char text[UI_DECIMAL_TEXT_CAPACITY]{};

    static ui_result get(void* context, ui_binding_value* value)
    {
        auto& field = *static_cast<DecimalProperty*>(context);
        const bool missing = field.present && !*field.present;
        if (field.typed) {
            *value = ui_value_from_decimal(missing ? ui_decimal{} : *field.storage);
            field.model->properties.at(field.path).is_null = missing;
            return UI_OK;
        }
        if (missing) field.text[0] = '\0';
        else if (auto status = ui_decimal_format(field.storage, field.text, sizeof(field.text), nullptr); status != UI_OK) return status;
        value->kind = UI_VALUE_STRING;
        value->string = field.text;
        field.model->properties.at(field.path).is_null = missing;
        return UI_OK;
    }
    static ui_result validate(void* context, const ui_binding_value* value)
    {
        auto& field = *static_cast<DecimalProperty*>(context);
        if (value->kind == UI_VALUE_MODEL && !value->model && field.present) return UI_OK;
        if (field.typed) return value->kind == UI_VALUE_DECIMAL ? UI_OK : UI_ERROR_INVALID_ARGUMENT;
        ui_decimal parsed{};
        return value->kind == UI_VALUE_STRING ? ui_decimal_parse(value->string, &parsed) : UI_ERROR_INVALID_ARGUMENT;
    }
    static ui_result set(void* context, const ui_binding_value* value)
    {
        auto& field = *static_cast<DecimalProperty*>(context);
        if (value->kind == UI_VALUE_MODEL && !value->model && field.present) {
            *field.present = 0;
            return UI_OK;
        }
        if (field.typed) {
            if (value->kind != UI_VALUE_DECIMAL) return UI_ERROR_INVALID_ARGUMENT;
            *field.storage = ui_value_as_decimal(*value);
        } else {
            if (value->kind != UI_VALUE_STRING) return UI_ERROR_INVALID_ARGUMENT;
            if (auto status = ui_decimal_parse(value->string, field.storage); status != UI_OK) return status;
        }
        if (field.present) *field.present = 1;
        return UI_OK;
    }
};
}

static ui_result register_decimal(ui_model* model, const char* path, ui_decimal* value, int* has_value, bool typed)
{
    if (!model || !path || !value || (has_value && *has_value != 0 && *has_value != 1)) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status = binding_app_check(model->owner); status != UI_OK) return status;
    try {
        auto field = std::make_shared<DecimalProperty>(DecimalProperty{model, path, value, has_value, typed});
        if (!has_value || *has_value) {
            if (auto status = ui_decimal_format(value, field->text, sizeof(field->text), nullptr); status != UI_OK) return status;
        }
        const ui_model_property descriptor{sizeof(descriptor), 1, path, typed ? UI_VALUE_DECIMAL : UI_VALUE_STRING,
            DecimalProperty::get, DecimalProperty::set, field.get()};
        model->derived_properties.reserve(model->derived_properties.size() + 1);
        if (auto status = ui_model_add_property(model, &descriptor); status != UI_OK) return status;
        auto& property = model->properties.at(field->path);
        property.validate = DecimalProperty::validate;
        property.decimal_separator = '.';
        model->derived_properties.push_back(std::move(field));
        return UI_OK;
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
}

ui_result ui_model_add_decimal_property(ui_model* model, const char* path, ui_decimal* value, int* has_value)
{
    return register_decimal(model, path, value, has_value, false);
}

ui_result ui_model_add_decimal_value(ui_model* model, const char* path, ui_decimal* value, int* has_value)
{
    return register_decimal(model, path, value, has_value, true);
}

ui_result ui_model_set_decimal_separator(ui_model* model, const char* path, char separator)
{
    if (!model || !path || (separator != '.' && separator != ',')) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status = binding_app_check(model->owner); status != UI_OK) return status;
    if (model->callbacks || model->notifying) return UI_ERROR_INVALID_STATE;
    try {
        auto field = model->properties.find(path);
        if (field == model->properties.end() || (field->second.kind != UI_VALUE_STRING && field->second.kind != UI_VALUE_DECIMAL) || field->second.managed)
            return UI_ERROR_INVALID_ARGUMENT;
        auto& property = field->second;
        if (property.decimal_separator == separator) return UI_OK;
        property.decimal_separator = separator;
        return property.observed ? ui_model_notify_property_changed(model, path) : UI_OK;
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
}
ui_result ui_model_set_property_state(ui_model* model,const char* path,uint32_t flags,uint64_t revision)
{
    if (!model || !path || flags>3) return UI_ERROR_INVALID_ARGUMENT;
    const uint32_t state=((flags&UI_PROPERTY_STATE_UNRESOLVED) ? 2u : 0u) | ((flags&UI_PROPERTY_STATE_NULL) ? 1u : 0u);
    return ui_model_set_property_contract(model,path,nullptr,nullptr,nullptr,state,revision);
}
ui_result ui_model_set_property_validator(ui_model* model,const char* path,ui_property_set validator)
{
    if (!model || !path) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status=binding_app_check(model->owner);status!=UI_OK) return status;
    if (model->callbacks || model->notifying) return UI_ERROR_INVALID_STATE;
    auto found=model->properties.find(path);
    if (found==model->properties.end() || !found->second.set) return UI_ERROR_INVALID_ARGUMENT;
    found->second.validate=validator;
    return UI_OK;
}
ui_result ui_model_set_property_contract(ui_model* model,const char* path,const char* clr_type,const char* item_model,const char* item_kind,uint32_t flags,uint64_t revision)
{
    if (!model || !path || (flags & ~7u)) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status=binding_app_check(model->owner);status!=UI_OK) return status;
    auto it=model->properties.find(path);
    if (it==model->properties.end()) return UI_ERROR_INVALID_ARGUMENT;
    auto& prop=it->second;
    try {
        if (clr_type) {
            const auto end=it->first.find_first_of(".[");
            if (!prop.managed && end!=0 && end!=std::string::npos)
                model->dependents[it->first.substr(0,end)].push_back(it->first);
            prop.managed=true;
            prop.clr_type=clr_type;
            prop.item_model=item_model ? item_model : "";
            prop.item_kind=item_kind ? item_kind : "";
            prop.text_read_only=(flags&4)!=0;
        }
        prop.is_null=(flags&1)!=0;
        prop.unresolved=(flags&2)!=0;
        prop.receiver_revision=revision;
        return UI_OK;
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
}
ui_result ui_model_notify_property_changed(ui_model* model, const char* path)
{
    if (!model) { return UI_ERROR_INVALID_ARGUMENT; }
    if (const auto status = binding_app_check(model->owner); status != UI_OK) { return status; }
    if (path && *path && !model->properties.contains(path)) { return UI_ERROR_INVALID_ARGUMENT; }
    try {
        model->pending.insert(path ? path : "");
        return drain(*model);
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
}
ui_result ui_model_begin_update(ui_model* model)
{
    if (!model) { return UI_ERROR_INVALID_ARGUMENT; }
    if (const auto status = binding_app_check(model->owner); status != UI_OK) { return status; }
    if (model->batch >= 64) { return UI_ERROR_INVALID_STATE; }
    ++model->batch;
    return UI_OK;
}
ui_result ui_model_end_update(ui_model* model)
{
    if (!model) { return UI_ERROR_INVALID_ARGUMENT; }
    if (const auto status = binding_app_check(model->owner); status != UI_OK) { return status; }
    if (!model->batch) { return UI_ERROR_INVALID_STATE; }
    --model->batch;
    try { return drain(*model); } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
}
namespace {
// A forwarding property has no validator of its own. Validate at the last
// hop so ordinary, nested and priority updates use the same leaf contract.
ui_result write_property(ui_model::Property& property,const ui_binding_value* value)
{
    if (!property.set) return UI_ERROR_INVALID_STATE;
    if (property.validate) {
        if (auto status=property.validate(property.context,value);status!=UI_OK) return status;
    }
    return property.set(property.context,value);
}

struct NestedMember {
    ui_model* root;
    std::string path;
    std::vector<std::string> segments;
    std::vector<std::shared_ptr<ModelObserver>> subscriptions;
    ui_model* leaf = nullptr;
    std::string leaf_path;
    BindingValue cached;
    std::optional<ui_value_kind> kind;
    bool writable = true;

    void publish(ui_model::Property& target) const {
        target.unresolved=!leaf;
        if (!leaf) return;
        const auto& source=leaf->properties.at(leaf_path);
        target.kind=source.kind;
        target.set=source.set ? set : nullptr;
        target.managed=source.managed;
        target.decimal_separator=source.decimal_separator;
        target.text_read_only=source.text_read_only;
        target.clr_type=source.clr_type;
        target.item_model=source.item_model;
        target.item_kind=source.item_kind;
        target.is_null=source.is_null;
        target.unresolved=source.unresolved;
    }

    ui_result resolve(bool initial = false) {
        ui_model* current = root;
        std::vector<std::shared_ptr<ModelObserver>> next;
        // Keep the connected prefix subscribed even when a link is null or
        // a new object lacks the requested member. Replacing that object
        // must still be able to repair the path.
        const auto finish = [&](ui_result status) {
            subscriptions.swap(next);
            leaf=status==UI_OK ? current : nullptr;
            if (!initial) publish(root->properties.at(path));
            return status;
        };
        for (size_t i=0; i<segments.size(); ++i) {
            if (!current) break;
            auto name=segments[i];
            auto found=current->properties.find(name);
            if (i && (found==current->properties.end() || (i+1<segments.size() && found->second.kind!=UI_VALUE_MODEL))) {
                for (size_t j=i+1;j<segments.size();++j) name+="."+segments[j];
                if (auto status=ensure_model_path(*current,name);status!=UI_OK) return finish(status);
                found=current->properties.find(name);
                i=segments.size()-1;
            }
            if (found==current->properties.end()) return finish(UI_ERROR_INVALID_ARGUMENT);
            if (i) {
                auto observer=std::make_shared<ModelObserver>();
                observer->notify=[this,name](const std::string& changed,bool destroyed){
                    if (destroyed) {
                        leaf=nullptr;
                        if (auto property=root->properties.find(path); property!=root->properties.end()) property->second.unresolved=true;
                        return UI_OK;
                    }
                    if (changed.empty() || changed==name) return ui_model_notify_property_changed(root,path.c_str());
                    return UI_OK;
                };
                std::erase_if(current->observers, [](const auto& weak){ return weak.expired(); });
                current->observers.push_back(observer);
                next.push_back(std::move(observer));
            }
            if (i+1==segments.size()) {
                leaf_path=name;
                kind=found->second.kind;
                writable=found->second.set!=nullptr;
                break;
            }
            BindingValue link;
            if (found->second.kind!=UI_VALUE_MODEL) return finish(UI_ERROR_INVALID_ARGUMENT);
            if (auto status=binding_read_value(*current,name,link);status!=UI_OK) return finish(status);
            current=link.value.model;
            if (current && current->owner!=root->owner) return finish(UI_ERROR_INVALID_ARGUMENT);
        }
        return finish(UI_OK);
    }
    static ui_result get(void* data,ui_binding_value* value) {
        auto& member=*static_cast<NestedMember*>(data);
        if (auto status=member.resolve();status!=UI_OK) return status;
        if (member.leaf) {
            if (auto status=binding_read_value(*member.leaf,member.leaf_path,member.cached);status!=UI_OK) return status;
            member.publish(member.root->properties.at(member.path));
        } else {
            member.cached={};
            member.cached.value.kind=member.kind.value_or(UI_VALUE_STRING);
            member.cached.repoint();
        }
        *value=member.cached.value;
        return UI_OK;
    }
    static ui_result set(void* data,const ui_binding_value* value) {
        auto& member=*static_cast<NestedMember*>(data);
        if (auto status=member.resolve();status!=UI_OK) return status;
        if (!member.leaf) return UI_ERROR_INVALID_STATE;
        auto& prop=member.leaf->properties.at(member.leaf_path);
        if (!prop.set) return UI_ERROR_INVALID_STATE;
        ++member.leaf->callbacks;
        ui_result status;
        try { status=write_property(prop,value); } catch (...) { status=UI_ERROR_INVALID_STATE; }
        --member.leaf->callbacks;
        return status==UI_OK ? ui_model_notify_property_changed(member.leaf,member.leaf_path.c_str()) : status;
    }
};

std::pair<ui_model*, const std::string&> binding_leaf(const PropertyBinding& binding)
{
    if (binding.model) {
        const auto source = binding.model->properties.find(binding.path);
        if (source!=binding.model->properties.end() && source->second.active_candidate)
            return binding_leaf(*source->second.active_candidate);
        if (source != binding.model->properties.end() && source->second.get == NestedMember::get) {
            auto& nested = *static_cast<NestedMember*>(source->second.context);
            return {nested.leaf, nested.leaf_path};
        }
    }
    return {binding.model, binding.path};
}

ui_result ensure_model_path(ui_model& model,const std::string& path) {
    if (model.properties.contains(path)) return UI_OK;
    if (!binding_path(path)) return UI_ERROR_INVALID_ARGUMENT;
    try {
        const auto expanded=binding_expand_currency(path);
        if (auto resolver=model.converters.find("__SunfleckPath");resolver!=model.converters.end() && !model.properties.contains(expanded)) {
            // The resolver is a registration hook, outside an active getter.
            // Ordinary object links stay native so each owner retains its own
            // change subscription, converter and validation state.
            ui_binding_value arg{},answer{};
            arg.kind=UI_VALUE_STRING;
            arg.string=expanded.c_str();
            auto status=resolver->second.convert(resolver->second.context,&arg,1,&answer);
            if (status!=UI_OK) return status;
            if (model.properties.contains(path)) return UI_OK;
        }
        if (expanded==path && (path=="." || path.find('.')==path.npos)) return UI_OK;
        auto member=std::make_shared<NestedMember>();
        member->root=&model;
        member->path=path;
        size_t at=0;
        if (path!=expanded && model.properties.contains(expanded) && model.properties.at(expanded).get!=NestedMember::get) {
            member->segments.push_back(expanded);
            at=expanded.size();
        } else {
            // Generated C++ contracts can export a nested collection directly
            // as "Parent.Rows" without a separate model for "Parent".
            for (auto end=expanded.rfind('.');end!=expanded.npos && end>0;end=expanded.rfind('.',end-1)) {
                auto prefix=model.properties.find(expanded.substr(0,end));
                if (prefix==model.properties.end() || prefix->second.kind!=UI_VALUE_MODEL ||
                    prefix->second.get==NestedMember::get) continue;
                member->segments.push_back(prefix->first);
                at=end+1;
                break;
            }
        }
        while (at<expanded.size()) {
            auto end=expanded.find_first_of(".[",at);
            while (end!=expanded.npos && expanded[end]=='[') {
                auto close=expanded.find(']',end);
                if (close==expanded.npos) return UI_ERROR_INVALID_ARGUMENT;
                end=expanded.find_first_of(".[",close+1);
            }
            member->segments.push_back(expanded.substr(at,end-at));
            if (end==path.npos) break;
            at=end+1;
        }
        if (auto status=member->resolve(true);status!=UI_OK) return status;
        model.derived_properties.reserve(model.derived_properties.size()+1);
        auto& dependents=model.dependents[member->segments.front()];
        dependents.reserve(dependents.size()+1);
        std::string dependency=path;
        // Until the leaf can be inspected, the descriptor carries a private
        // placeholder. No target consumes it while unresolved is set.
        ui_model_property descriptor{sizeof(descriptor),1,path.c_str(),member->kind.value_or(UI_VALUE_STRING),NestedMember::get,
                                    member->writable ? NestedMember::set : nullptr,member.get()};
        if (auto status=ui_model_add_property(&model,&descriptor);status!=UI_OK) return status;
        member->publish(model.properties.at(path));
        dependents.push_back(std::move(dependency));
        model.derived_properties.push_back(std::move(member));
        return UI_OK;
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
}
}
ui_result binding_ensure_path(ui_model& model,const std::string& path)
{
    return ensure_model_path(model,path);
}

ui_result binding_sync_currency(ui_node& node,bool from_selection)
{
    auto* source=node.items_source;
    if (!node.sync_currency || node.applying_currency || !source || !source->collection) return UI_OK;
    if (node.table && node.table->multiple) return UI_ERROR_INVALID_ARGUMENT;
    struct Guard { ui_node& node; ~Guard(){ node.applying_currency=false; } } guard{node};
    node.applying_currency=true;
    auto& view=*source->collection;
    if (from_selection && node.selected_identity!=view.current_identity) {
        if (auto status=ui_collection_move_current_to_identity(source,node.selected_identity,nullptr);status!=UI_OK) return status;
    }
    // Read the actual position after CurrentChanging, which may have vetoed
    // the move. Before-first and after-last both represent an empty selection.
    const auto& rows=view.items;
    const auto index=view.current_position;
    const uint64_t next=view.current_identity;
    if (next==node.selected_identity && node.selection_cleared==!next) return UI_OK;
    node.selected_identity=next;
    node.selection_cleared=!next;
    node.pending_selection_model.reset();
    if (node.table) {
        auto& table=*node.table;
        table.selected_rows.clear();
        if (next) table.selected_rows.insert(next);
        table.selection_source=source->debug_id;
        table.selection_revision=source->collection->revision;
        if (table.single_binding) table.selected_model=next && rows[size_t(index)].model ? rows[size_t(index)].model->debug_id : 0;
    }
    if (next) {
        node.value=static_cast<unsigned>(index);
        if (node.table && !node.table->order.empty()) {
            auto pos=std::find(node.table->order.begin(),node.table->order.end(),index);
            if (pos!=node.table->order.end()) node.value=unsigned(pos-node.table->order.begin());
        }
    }
    queue_items_refresh(node);
    binding_app_dirty(node.owner);
    if (!node.applying_binding && !source->callbacks) {
        binding_user_changed(node,UI_PROPERTY_SELECTED_ITEM);
        if (next) binding_user_changed(node,UI_PROPERTY_VALUE);
    }
    return UI_OK;
}
ui_result ui_node_set_currency_sync(ui_node* node,int enabled)
{
    if (!node || (!is_selector(node->kind) && node->kind!=UI_DATA_GRID) || (enabled!=0 && enabled!=1) ||
        (enabled && node->table && node->table->multiple)) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status=binding_app_check(node->owner);status!=UI_OK) return status;
    bool old=std::exchange(node->sync_currency,enabled!=0);
    auto result=binding_sync_currency(*node,false);
    if (result!=UI_OK) node->sync_currency=old;
    return result;
}
ui_result ui_node_get_currency_sync(ui_node* node,int* enabled)
{
    if (!node || !enabled) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status=binding_app_check(node->owner);status!=UI_OK) return status;
    *enabled=node->sync_currency;
    return UI_OK;
}
ui_result ui_model_set_validation_error(ui_model* model, const char* path, const char* message)
{
    if (!model || !path || !binding_path(path)) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status = binding_app_check(model->owner); status != UI_OK) return status;
    try {
        if (message && *message) {
            (void)utf8_text::decode(message);
            model->errors.insert_or_assign(path,message);
        } else if (!model->errors.erase(path)) return UI_OK;
        binding_app_dirty(model->owner);
        return UI_OK;
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
      catch (const std::range_error&) { return UI_ERROR_INVALID_ARGUMENT; }
}

const std::string* binding_validation_error(const PropertyBinding& binding)
{
    auto* model = binding.model;
    if (!model) return nullptr;
    if (auto error = model->errors.find(binding.path); error != model->errors.end()) return &error->second;
    if (auto prop = model->properties.find(binding.path);
        prop != model->properties.end() && prop->second.get == NestedMember::get) {
        auto& member = *static_cast<NestedMember*>(prop->second.context);
        if (member.leaf) {
            auto error = member.leaf->errors.find(member.leaf_path);
            if (error != member.leaf->errors.end()) return &error->second;
        }
    }
    return nullptr;
}

ui_result ui_model_add_converter(ui_model* model,const char* name,ui_value_kind output,ui_binding_convert convert,void* context)
{
    if (!model || !name || !binding_path(name) || !convert || output<UI_VALUE_STRING || output>UI_VALUE_DECIMAL) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status=binding_app_check(model->owner);status!=UI_OK) return status;
    if (model->callbacks || model->notifying) return UI_ERROR_INVALID_STATE;
    try {
        return model->converters.emplace(name,ui_model::Converter{output,convert,context}).second ? UI_OK : UI_ERROR_INVALID_ARGUMENT;
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
}

ui_result ui_model_set_multi_convert_back(ui_model* model,const char* name,ui_multi_convert_back convert_back,void* context)
{
    if (!model || !name || !convert_back) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status=binding_app_check(model->owner);status!=UI_OK) return status;
    if (model->callbacks || model->notifying) return UI_ERROR_INVALID_STATE;
    const auto method=model->converters.find(name);
    if (method==model->converters.end() || method->second.convert_back) return UI_ERROR_INVALID_ARGUMENT;
    for (const auto& [_,spec]:model->conversion_inputs)
        if (spec.front()==name) return UI_ERROR_INVALID_STATE;
    method->second.convert_back=convert_back;
    method->second.convert_back_context=context;
    return UI_OK;
}

ui_result ui_model_add_multi_binding(ui_model* model,const char* path,const char* converter,const char* const* inputs,uint32_t count)
{
    if (!model || !path || !binding_path(path) || !converter || !inputs || !count) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status=binding_app_check(model->owner);status!=UI_OK) return status;
    if (model->callbacks || model->notifying) return UI_ERROR_INVALID_STATE;
    auto method=model->converters.find(converter);
    if (method==model->converters.end()) return UI_ERROR_INVALID_ARGUMENT;
    struct Computed {
        ui_model* model;
        ui_model::Converter converter;
        ui_model::Converter reverse{};
        std::vector<std::pair<uint64_t,uint64_t>> receivers;
        std::string path;
        std::vector<std::string> inputs;
        BindingValue result;
        static ui_result get(void* data,ui_binding_value* output) {
            auto& self=*static_cast<Computed*>(data);
            std::vector<BindingValue> owned(self.inputs.size());
            std::vector<ui_binding_value> args;
            args.reserve(owned.size());
            auto& property=self.model->properties.at(self.path);
            for (size_t i=0;i<owned.size();++i) {
                const auto& input=self.model->properties.at(self.inputs[i]);
                const char* code=nullptr;
                if (auto status=read(*self.model,input,owned[i],code);status!=UI_OK) return status;
                if (!self.receivers.empty()) {
                    const PropertyBinding original{self.model,UI_PROPERTY_TEXT,self.inputs[i]};
                    const auto [owner,path]=binding_leaf(original);
                    const auto revision=owner ? owner->properties.at(path).receiver_revision : 0;
                    const auto id=owner ? owner->debug_id : 0;
                    if (self.receivers[i]!=std::pair{id,revision}) {
                        self.receivers[i]={id,revision};
                        ++property.receiver_revision;
                    }
                }
                if (input.unresolved) {
                    // Don't feed a fabricated zero or empty string to user code.
                    property.unresolved=true;
                    self.result={};
                    self.result.value.kind=property.kind;
                    self.result.repoint();
                    *output=self.result.value;
                    return UI_OK;
                }
                if (input.managed) {
                    ui_binding_value raw{};
                    PropertyBinding binding{self.model,UI_PROPERTY_TEXT,self.inputs[i]};
                    if (auto status=project(binding,"__SunfleckRawValue",UI_VALUE_MODEL,raw); status!=UI_OK) return status;
                    args.push_back(raw);
                } else args.push_back(owned[i].value);
            }
            property.unresolved=false;
            ui_binding_value result{};
            if (auto status=self.converter.convert(self.converter.context,args.data(),static_cast<uint32_t>(args.size()),&result);status!=UI_OK) return status;
            if (auto status=binding_copy_value(result,self.result,self.converter.output);status!=UI_OK) return status;
            *output=self.result.value;
            return UI_OK;
        }
        static ui_result set(void* data,const ui_binding_value* input) {
            auto& self=*static_cast<Computed*>(data);
            auto& source=self.model->properties.at(self.inputs.front());
            if (!source.managed || source.unresolved || !source.set) return UI_ERROR_INVALID_STATE;
            ui_binding_value raw{};
            if (auto status=self.reverse.convert(self.reverse.context,input,1,&raw);status!=UI_OK) return status;
            if (raw.kind!=UI_VALUE_MODEL || (raw.model && raw.model->owner!=self.model->owner)) return UI_ERROR_INVALID_ARGUMENT;
            if (auto status=source.set(source.context,&raw);status!=UI_OK) return status;
            return ui_model_notify_property_changed(self.model,self.inputs.front().c_str());
        }
    };
    try {
        auto state=std::make_shared<Computed>();
        state->model=model;
        state->converter=method->second;
        state->path=path;
        std::vector<std::string> specification{converter};
        for (uint32_t i=0;i<count;++i) {
            if (!inputs[i] || !binding_path(inputs[i]) || std::string_view(inputs[i])==path) return UI_ERROR_INVALID_ARGUMENT;
            state->inputs.emplace_back(inputs[i]);
            specification.emplace_back(inputs[i]);
        }
        if (model->properties.contains(path)) {
            auto old=model->conversion_inputs.find(path);
            return old!=model->conversion_inputs.end() && old->second==specification ? UI_OK : UI_ERROR_INVALID_ARGUMENT;
        }
        for (const auto& input : state->inputs) {
            if (auto status=ensure_model_path(*model,input);status!=UI_OK) return status;
            if (!model->properties.contains(input)) return UI_ERROR_INVALID_ARGUMENT;
        }
        auto dependencies=model->dependents;
        auto conversions=model->conversion_inputs;
        for (const auto& input : state->inputs) dependencies[input].emplace_back(path);
        conversions.emplace(path,std::move(specification));
        model->derived_properties.reserve(model->derived_properties.size()+1);
        ui_model_property property{sizeof(property),1,path,method->second.output,Computed::get,nullptr,state.get()};
        const bool reversible=method->second.convert_back &&
            std::all_of(state->inputs.begin(),state->inputs.end(),[&](const auto& name){
                return model->properties.at(name).set!=nullptr;
            }) && std::set<std::string>(state->inputs.begin(),state->inputs.end()).size()==state->inputs.size();
        if (!method->second.convert_back && count==1 && model->properties.at(inputs[0]).set) {
            const auto back=model->converters.find(std::string("__SunfleckBack_")+converter);
            if (back!=model->converters.end() && back->second.output==UI_VALUE_MODEL) {
                state->reverse=back->second;
                property.set=Computed::set;
            }
        }
        if (reversible || state->reverse.convert) state->receivers.resize(count);
        if (auto status=ui_model_add_property(model,&property);status!=UI_OK) return status;
        if (reversible) {
            auto& computed=model->properties.at(state->path);
            computed.convert_back=method->second.convert_back;
            computed.convert_back_context=method->second.convert_back_context;
        }
        model->derived_properties.push_back(std::move(state));
        model->dependents.swap(dependencies);
        model->conversion_inputs.swap(conversions);
        return UI_OK;
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
}

int ui_binding_reading_candidate(void) { return previewing_source ? 2 : reading_candidate ? 1 : 0; }

namespace {
// A priority expression is a derived property of the source model, just like
// a conversion. It retains no visual handles and is safe across page reloads.
struct PriorityMember {
    ui_model* model;
    ui_node_kind kind;
    std::string path;
    std::vector<PropertyBinding> inputs;
    std::vector<std::optional<Value>> snapshots;
    std::vector<std::optional<FrozenTarget>> targets;
    Value result;
    static ui_result get(void* data,ui_binding_value* output) {
        auto& state=*static_cast<PriorityMember*>(data);
        auto& published=state.model->properties.at(state.path);
        published.active_candidate=nullptr;
        published.unresolved=true;
        published.managed=false;
        published.decimal_separator=0;
        published.set=nullptr;
        published.is_null=false;
        published.kind=UI_VALUE_STRING;
        published.clr_type.clear();
        struct Reading { bool previous=std::exchange(reading_candidate,true); ~Reading(){ reading_candidate=previous; } } guard;
        for (size_t i=0;i<state.inputs.size();++i) {
            auto& child=state.inputs[i];
            const auto found=state.model->properties.find(child.path);
            if (found==state.model->properties.end()) continue;
            auto& source=found->second;
            Value value;
            const char* diagnostic=nullptr;
            if (state.snapshots[i]) value=*state.snapshots[i];
            else {
                const bool observed=source.observed;
                const auto status=read(*state.model,source,value,diagnostic);
                source.observed=observed;
                if (status!=UI_OK || (source.unresolved && !Presentation(child.format).fallback)) continue;
                if (child.mode==UI_BIND_TWO_WAY && (!source.set || (child.property==UI_PROPERTY_TEXT && !editable_text(source)))) continue;
            }
            if (!state.targets[i] && child.property!=UI_PROPERTY_TEXT && child.property!=UI_PROPERTY_CONTENT &&
                child.property!=UI_PROPERTY_SELECTED_ITEM && child.property!=UI_PROPERTY_COMMAND_PARAMETER) {
                ui_node probe(state.model->owner,state.kind);
                Value target;
                bool clear=false;
                if (convert(probe,child,value,target,clear,child.property!=UI_PROPERTY_VALUE && state.kind!=UI_SLIDER)!=UI_OK) continue;
            } else if (value.value.kind==UI_VALUE_COMMAND && child.property!=UI_PROPERTY_COMMAND_PARAMETER) continue;
            if (child.mode==UI_BIND_ONE_TIME && !state.snapshots[i] &&
                value.value.kind!=UI_VALUE_MODEL && value.value.kind!=UI_VALUE_COMMAND) state.snapshots[i]=value;
            state.result=std::move(value);
            published.kind=state.result.value.kind;
            published.managed=source.managed;
            published.decimal_separator=source.decimal_separator;
            published.active_candidate=&child;
            published.set=child.mode==UI_BIND_TWO_WAY && !source.unresolved ? set : nullptr;
            published.unresolved=false;
            published.is_null=source.is_null;
            published.clr_type=source.clr_type;
            *output=state.result.value;
            return UI_OK;
        }
        state.result={};
        state.result.value.kind=UI_VALUE_STRING;
        state.result.repoint();
        *output=state.result.value;
        return UI_OK;
    }
    static ui_result set(void* data,const ui_binding_value* value) {
        auto& state=*static_cast<PriorityMember*>(data);
        auto* child=state.model->properties.at(state.path).active_candidate;
        if (!child || child->mode!=UI_BIND_TWO_WAY) return UI_ERROR_INVALID_STATE;
        auto& source=state.model->properties.at(child->path);
        if (!source.set || source.unresolved) return UI_ERROR_INVALID_STATE;
        if (auto status=write_property(source,value);status!=UI_OK) return status;
        return ui_model_notify_property_changed(state.model,child->path.c_str());
    }
};
std::optional<FrozenTarget>& frozen_target(const ui_model::Property& source)
{
    auto& state=*static_cast<PriorityMember*>(source.context);
    return state.targets.at(source.active_candidate-state.inputs.data());
}
ui_result ensure_priority(ui_node& node,ui_model& model,const std::string& path,const std::string& encoded,ui_property target)
{
    if (auto existing=model.properties.find(path);existing!=model.properties.end())
        return existing->second.priority ? UI_OK : UI_ERROR_INVALID_ARGUMENT;
    std::vector<fleck::Binding> inputs;
    if (!fleck::parse_priority(encoded,inputs) || target==UI_PROPERTY_DATA_CONTEXT) return UI_ERROR_INVALID_ARGUMENT;
    auto state=std::make_shared<PriorityMember>();
    state->model=&model;
    state->kind=node.kind;
    state->path=path;
    for (auto& child:inputs) {
        ui_binding_options options{sizeof(options),1,target,child.path.c_str(),child.mode,child.trigger,child.format.c_str()};
        if (binding_validate(node,options)!=UI_OK) return UI_ERROR_INVALID_ARGUMENT;
        if (child.mode==UI_BIND_DEFAULT) child.mode=child.target.empty() && writable(node,target) ? UI_BIND_TWO_WAY : UI_BIND_ONE_WAY;
        if (!child.target.empty()) {
            auto derived=fleck::conversion_path(child.target+" "+child.path);
            const char* input=child.path.c_str();
            if (auto status=ui_model_add_multi_binding(&model,derived.c_str(),child.target.c_str(),&input,1);status!=UI_OK) return status;
            child.path=std::move(derived);
        } else if (auto status=ensure_model_path(model,child.path);status!=UI_OK && status!=UI_ERROR_INVALID_ARGUMENT) return status;
        state->inputs.push_back({&model,target,std::move(child.path),std::move(child.format),child.mode,child.trigger});
    }
    state->snapshots.resize(state->inputs.size());
    state->targets.resize(state->inputs.size());
    auto dependencies=model.dependents;
    for (const auto& child:state->inputs) dependencies[child.path].push_back(path);
    model.derived_properties.reserve(model.derived_properties.size()+1);
    ui_model_property property{sizeof(property),1,path.c_str(),UI_VALUE_STRING,PriorityMember::get,nullptr,state.get()};
    if (auto status=ui_model_add_property(&model,&property);status!=UI_OK) return status;
    model.properties.at(path).priority=true;
    model.dependents.swap(dependencies);
    model.derived_properties.push_back(std::move(state));
    return UI_OK;
}
}
static ui_result ensure_node_path(ui_node& node,ui_model& model,const std::string& path,ui_property property)
{
    if (auto priority=node.binding_priorities.find(path);priority!=node.binding_priorities.end()) {
        try { return ensure_priority(node,model,path,priority->second,canonical(property)); }
        catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
    }
    auto found=node.binding_conversions.find(path);
    if (found==node.binding_conversions.end()) return ensure_model_path(model,path);
    const auto& values=found->second;
    if (values.size() < 2 || values.size()-1 > UINT32_MAX) return UI_ERROR_INVALID_ARGUMENT;
    try {
        std::vector<const char*> inputs;
        inputs.reserve(values.size()-1);
        for (size_t i=1; i<values.size(); ++i) inputs.push_back(values[i].c_str());
        return ui_model_add_multi_binding(&model,path.c_str(),values.front().c_str(),inputs.data(),static_cast<uint32_t>(inputs.size()));
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
}

void binding_element_changed(ui_node& node, ui_property property)
{
    if (!node.element_property_source) return;
    auto model = node.element_property_source->model.lock();
    if (!model) return;
    const char* name = properties::name(properties::canonical(property));
    if (model->properties.contains(name)) binding_app_error(node.owner,ui_model_notify_property_changed(model.get(),name));
}

ui_result ui_node_bind_element_property(ui_node* target,ui_node* source,const ui_binding_options* options)
{
    if (!target || !source || target->owner!=source->owner || !options || !options->path)
        return UI_ERROR_INVALID_ARGUMENT;
    if (auto status=binding_app_check(target->owner);status!=UI_OK) return status;
    if (auto status=binding_validate(*target,*options);status!=UI_OK) return status;
    ui_property property;
    if (!properties::find(properties::canonical_name(source->kind, options->path),property)) return UI_ERROR_INVALID_ARGUMENT;
    property=properties::canonical(property);
    ui_property_descriptor descriptor{sizeof(descriptor),1};
    if (auto status=ui_property_describe(source->kind,property,&descriptor);status!=UI_OK) return status;
    try {
        auto* upstream=source;
        auto path=property;
        while (upstream) {
            if (upstream==target && path==properties::canonical(options->property)) return UI_ERROR_INVALID_ARGUMENT;
            auto link=std::find_if(upstream->bindings.begin(),upstream->bindings.end(),[&](const auto& b){
                return b.property==path && b.element_source;
            });
            if (link==upstream->bindings.end()) break;
            auto owner=link->element_source->element_owner.lock();
            if (!owner || !properties::find(link->path,path)) break;
            path=properties::canonical(path);
            upstream=owner->node;
        }
        auto& anchor=source->element_property_source;
        if (!anchor) anchor=std::make_shared<ElementPropertySource>();
        anchor->node=source;
        auto model=anchor->model.lock();
        if (!model) {
            model=std::make_shared<ui_model>();
            model->owner=source->owner;
            model->debug_id=devtools::next_id(source->owner);
            model->element_owner=anchor;
            anchor->model=model;
        }
        const auto* name=properties::name(property);
        if (!model->properties.contains(name)) {
            struct Slot {
                std::weak_ptr<ElementPropertySource> owner;
                ui_property property;
                static ui_result get(void* ctx,ui_binding_value* value) {
                    auto& slot=*static_cast<Slot*>(ctx);
                    auto owner=slot.owner.lock();
                    return owner ? ui_node_get_property(owner->node,slot.property,value) : UI_ERROR_INVALID_STATE;
                }
                static ui_result set(void* ctx,const ui_binding_value* value) {
                    auto& slot=*static_cast<Slot*>(ctx);
                    auto owner=slot.owner.lock();
                    return owner ? ui_node_set_property(owner->node,slot.property,value) : UI_ERROR_INVALID_STATE;
                }
            };
            auto slot=std::make_shared<Slot>(Slot{anchor,property});
            model->derived_properties.reserve(model->derived_properties.size()+1);
            ui_model_property member{sizeof(member),1,name,descriptor.kind,Slot::get,Slot::set,slot.get()};
            if (auto status=ui_model_add_property(model.get(),&member);status!=UI_OK) return status;
            model->derived_properties.push_back(std::move(slot));
        }
        auto binding=*options;
        binding.path=name;
        if (auto status=ui_node_bind_property(target,model.get(),&binding);status!=UI_OK) return status;
        for (auto& item : target->bindings) if (item.model==model.get()) item.element_source=model;
        for (auto& item : target->declared_bindings) if (item.model==model.get()) item.element_source=model;
        return UI_OK;
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
}

template<class Attach>
static ui_result bind_adapter(ui_node* node, const void* options,
    ui_result (*initialize)(void*, ui_model*), void* context, void (*release)(void*), Attach attach)
{
    if (!release) { return UI_ERROR_INVALID_ARGUMENT; }
    try {
        std::shared_ptr<void> lifetime(context, release);
        if (!node || !options || !initialize) { return UI_ERROR_INVALID_ARGUMENT; }
        if (auto status = binding_app_check(node->owner); status != UI_OK) { return status; }
        auto model = std::make_shared<ui_model>();
        model->owner = node->owner;
        model->debug_id = devtools::next_id(node->owner);
        model->adapter_owner = model;
        model->derived_properties.push_back(std::move(lifetime));
        if (auto status = initialize(context, model.get()); status != UI_OK) { return status; }
        return attach(model.get());
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
}

ui_result ui_node_bind_adapter(ui_node* node, const ui_binding_options* options,
    ui_result (*initialize)(void*, ui_model*), void* context, void (*release)(void*))
{
    return bind_adapter(node,options,initialize,context,release,[&](ui_model* model) {
        return ui_node_bind_property(node,model,options);
    });
}

ui_result ui_node_bind_priority_adapter(ui_node* node, const ui_priority_binding_options* options,
    ui_result (*initialize)(void*, ui_model*), void* context, void (*release)(void*))
{
    return bind_adapter(node,options,initialize,context,release,[&](ui_model* model) {
        if (options->struct_size!=sizeof(*options) || !options->bindings || options->count>128) return UI_ERROR_INVALID_ARGUMENT;
        for (uint32_t i=0;i<options->count;++i) if (options->bindings[i].source) return UI_ERROR_INVALID_ARGUMENT;
        return ui_node_bind_priority_options(node,model,options);
    });
}

ui_result ui_node_bind_property(ui_node* node, ui_model* model, const ui_binding_options* options)
{
    if (!node || !options || options->struct_size != sizeof(*options) || options->version != 1) { return UI_ERROR_INVALID_ARGUMENT; }
    if (const auto status = binding_app_check(node->owner); status != UI_OK) { return status; }
    const auto fail = [&](ui_result status, const char* code, const char* message) {
        devtools::report(*node, model, *options, status, code, "bind", message);
        return status;
    };
    if (!model) { return fail(UI_ERROR_INVALID_ARGUMENT, "model_missing", "Binding requires an explicit model"); }
    if (model->owner != node->owner) { return fail(UI_ERROR_INVALID_ARGUMENT, "model_owner", "Binding model belongs to another App"); }
    if (components::registry(node->owner).retiring == model) { return fail(UI_ERROR_INVALID_STATE, "model_busy", "Binding model is being destroyed"); }
    if (model->notifying || model->callbacks) { return fail(UI_ERROR_INVALID_STATE, "model_busy", "Binding model is executing a callback"); }
    const char* validation = nullptr;
    if (const auto status = binding_validate(*node, *options, &validation); status != UI_OK) { return fail(status, "invalid_binding", validation); }
    if (auto entry=node->binding_priorities.find(options->path);entry!=node->binding_priorities.end() && model->properties.contains(options->path)) {
        try {
            std::vector<fleck::Binding> inputs;
            if (!fleck::parse_priority(entry->second,inputs)) return UI_ERROR_INVALID_ARGUMENT;
            if (std::any_of(inputs.begin(),inputs.end(),[](const auto& child){return child.mode==UI_BIND_ONE_TIME;})) {
                auto unique=entry->first+"_"+std::to_string(devtools::next_id(node->owner));
                node->binding_priorities.emplace(unique,entry->second);
                auto copy=*options;
                copy.path=unique.c_str();
                return ui_node_bind_property(node,model,&copy);
            }
        } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
    }
    if (auto status=ensure_node_path(*node,*model,options->path,options->property);status!=UI_OK) return fail(status,"path_missing","Cannot resolve the model path or converter inputs");
    const auto found = model->properties.find(options->path);
    if (found == model->properties.end()) { return fail(UI_ERROR_INVALID_ARGUMENT, "path_missing", "Binding path is not exported by this model"); }
    try {
        const auto property = canonical(options->property);
        const auto mode = options->mode == UI_BIND_DEFAULT ? (writable(*node, property) ? UI_BIND_TWO_WAY : UI_BIND_ONE_WAY) : options->mode;
        if (writes_source(mode) && property != UI_PROPERTY_SELECTED_ITEMS && !found->second.writable_binding()) { return fail(UI_ERROR_INVALID_ARGUMENT, "read_only", "Binding requires a writable source property"); }
        if (writes_source(mode) && property == UI_PROPERTY_TEXT && !editable_text(found->second)) {
            return fail(UI_ERROR_INVALID_ARGUMENT, "type_mismatch", "Unsupported source type for editable text");
        }
        PropertyBinding binding{model, property, options->path, options->string_format ? options->string_format : "", mode, options->trigger};
        binding.expression_id = devtools::next_id(node->owner);
        binding.model_id = model->debug_id;
        binding.adapter_source = model->adapter_owner.lock();
        Value value;
        const char* code = nullptr;
        if (const auto status = mode == UI_BIND_ONE_WAY_TO_SOURCE && !found->second.convert_back ? UI_OK : read(*model, found->second, value, code); status != UI_OK) {
            devtools::report(*node, model, *options, status, code, "bind", "Model getter failed or returned an invalid value", code == std::string_view("getter_failed") ? nullptr : devtools::value_type(value.value.kind));
            return status;
        }
        node->bindings.reserve(node->bindings.size() + 1);
        node->declared_bindings.reserve(node->declared_bindings.size() + 1);
        auto declaration = binding;
        if (const auto status = apply(*node, binding, value); status != UI_OK) { return fail(status, apply_error(*node, property, value.value.kind), "Source type, value or command mode is incompatible with the target"); }
        binding_detach(*node, property);
        if (mode != UI_BIND_ONE_TIME) { node->bindings.push_back(std::move(binding)); }
        node->declared_bindings.push_back(std::move(declaration));
        if (property == UI_PROPERTY_DATA_CONTEXT) model->has_context_targets = true;
        if (mode != UI_BIND_ONE_WAY_TO_SOURCE && !found->second.unresolved) properties::written(*node, property);
        devtools::recover(*node, property, options->path);
        if (property == UI_PROPERTY_TEXT) { node->text_source = nullptr; }
        return drain(*model);
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
}
ui_result binding_read_command(ui_node& node,const std::string& path,ui_command*& command)
{
    command = nullptr;
    auto* model = binding_data_context(node);
    if (!model) return UI_OK;
    if (auto status=ensure_model_path(*model,path);status!=UI_OK) return status;
    auto found = model->properties.find(path);
    if (found == model->properties.end() || found->second.kind != UI_VALUE_COMMAND) return UI_ERROR_INVALID_ARGUMENT;
    BindingValue value;
    const char* code = nullptr;
    if (auto status = read(*model,found->second,value,code); status != UI_OK) return status;
    if (value.value.command && value.value.command->owner != node.owner) return UI_ERROR_INVALID_ARGUMENT;
    command = value.value.command;
    return UI_OK;
}

ui_node* ui_node::command_scope(const std::string& name)
{
    for (auto* scope = this; scope; scope = scope->inheritance_parent())
        if (scope->command_bindings.contains(name) || scope->command_paths.contains(name)) return scope;
    return nullptr;
}

ui_result ui_node::resolve_command(const std::string& name, ui_command*& target, ui_model*& model)
{
    model = nullptr;
    target = nullptr;
    auto* scope = command_scope(name);
    if (!scope) return UI_OK;
    if (const auto found = scope->command_bindings.find(name); found != scope->command_bindings.end()) {
        target = found->second;
        return UI_OK;
    }
    model = binding_data_context(*scope);
    return binding_read_command(*scope, scope->command_paths.at(name), target);
}

void ui_node::refresh_command(ui_command* changed)
{
    auto* target = command;
    if (!routed_command.empty()) {
        ui_model* model = nullptr;
        binding_app_error(owner, resolve_command(routed_command, target, model));
    }
    if (changed && target != changed) return;
    set_command_enabled(target ? !target->query || allows(target) : routed_command.empty());
}

ui_model* binding_data_context(const ui_node& node)
{
    for (auto* current = &node; current; current = current->inheritance_parent())
        if (current->has_local_data_context) return current->local_data_context;
    return nullptr;
}
namespace {
thread_local bool changing_context = false;
thread_local bool committing_context = false;
thread_local bool releasing_model = false;
struct ContextUpdate {
    ui_node* node;
    PropertyBinding binding;
    Value value;
    bool clear = false;
};
static ui_result prepare_column_paths(const ui_node& node, ui_model* model)
{
    if (model) {
        for (const auto& column : node.table->columns) {
            for (const auto* path : {&column.header_path, &column.width_path}) {
                if (path->empty()) continue;
                if (auto status = ensure_model_path(*model, *path); status != UI_OK) return status;
                const auto source = model->properties.find(*path);
                if (source == model->properties.end()) return UI_ERROR_INVALID_ARGUMENT;
                if (path == &column.header_path && source->second.kind != UI_VALUE_STRING) return UI_ERROR_INVALID_ARGUMENT;
                if (path == &column.width_path && column.write_width && !source->second.set) return UI_ERROR_INVALID_ARGUMENT;
            }
        }
    }
    return UI_OK;
}
struct ContextPlan {
    std::vector<DataMatch> data_matches;
    std::vector<ContextUpdate> nodes;
    std::vector<ui_node*> routed;
    std::vector<ui_node*> content_hosts;
    std::vector<std::pair<ui_node*, ui_model*>> grids;
    std::vector<components::ContextBindingUpdate> components;
};
ui_result prepare_node_context(ui_node& node, ui_model* model, ContextPlan& updates)
{
    if (!node.routed_command.empty()) updates.routed.push_back(&node);
    if (node.content_template) updates.content_hosts.push_back(&node);
    if (node.table && !binding_releasing_model()) {
        if (auto status = prepare_column_paths(node, model); status != UI_OK) return status;
        updates.grids.emplace_back(&node, model);
    }
    if (auto status = prepare_data_context(node,model,updates.data_matches); status != UI_OK) return status;
    auto layout = node.layout;
    double minimum = node.minimum, maximum = node.maximum;
    std::optional<ui_model*> prepared_items;
    for (const auto& declaration : node.declared_bindings) {
        if (declaration.property == UI_PROPERTY_DATA_CONTEXT) continue;
        auto* source = declaration.uses_data_context ? model : declaration.model;
        const auto* prepared = declaration.mode == UI_BIND_ONE_TIME && !declaration.uses_data_context ? nullptr :
            components::prepared_binding_value(updates.components, source, declaration.path);
        if (source == declaration.model && !prepared) continue;
        ContextUpdate update{&node, declaration, {}};
        update.binding.model = source;
        update.binding.model_id = source ? source->debug_id : 0;
        update.binding.pending = false;
        if (source) {
            if (source->callbacks) return UI_ERROR_INVALID_STATE;
            if (auto status=ensure_node_path(node,*source,declaration.path,declaration.property);status!=UI_OK) return status;
            auto property = source->properties.find(declaration.path);
            if (property == source->properties.end() ||
                (writes_source(declaration.mode) && declaration.property != UI_PROPERTY_SELECTED_ITEMS && (!property->second.writable_binding() ||
                 (declaration.property == UI_PROPERTY_TEXT && !editable_text(property->second)))))
                return UI_ERROR_INVALID_ARGUMENT;
            if (declaration.mode != UI_BIND_ONE_WAY_TO_SOURCE) {
                Value value;
                const char* code = nullptr;
                if (prepared) value = *prepared;
                else if (auto status = read(*source, property->second, value, code); status != UI_OK) return status;
                if (auto status = convert(node, update.binding, value, update.value, update.clear, true, prepared_items); status != UI_OK) return status;
            } else if (property->second.convert_back) {
                Value current;
                if (auto status=binding_read_value(*source,declaration.path,current);status!=UI_OK) return status;
            }
        }
        if (declaration.mode == UI_BIND_ONE_WAY_TO_SOURCE) {
            updates.nodes.push_back(std::move(update));
            continue;
        }
        // During a DataContext switch the old list is still installed. The
        // selection must use the staged list, including for OneTime bindings.
        if (declaration.property == UI_PROPERTY_ITEMS_SOURCE)
            prepared_items = source && !update.clear ? update.value.value.model : nullptr;
        // Each individual write was validated against the old range. Check
        // the new values together, in commit order, before publishing any
        // inherited properties or switching subscriptions.
        if (source && !update.clear && devtools::range_control(node.kind) &&
            (declaration.property == UI_PROPERTY_MINIMUM || declaration.property == UI_PROPERTY_MAXIMUM ||
             declaration.property == UI_PROPERTY_VALUE)) {
            const auto& next = update.value.value;
            const auto number = next.kind == UI_VALUE_DOUBLE ? next.number : double(next.integer);
            if (declaration.property == UI_PROPERTY_MINIMUM) minimum = number;
            else if (declaration.property == UI_PROPERTY_MAXIMUM) maximum = number;
            if (number < minimum || number > maximum) return UI_ERROR_INVALID_ARGUMENT;
        }
        if (visual_layout::property(declaration.property)) {
            ui_property_descriptor descriptor{};
            descriptor.struct_size = sizeof(descriptor); descriptor.version = 1;
            if (auto status = ui_property_describe(node.kind, declaration.property, &descriptor); status != UI_OK) return status;
            auto slot = node.property_slots.find(declaration.property);
            if (slot == node.property_slots.end() || !slot->second.values.contains(UI_PRECEDENCE_ANIMATION)) {
                auto fallback = slot == node.property_slots.end() ? properties::Slot{} : slot->second;
                fallback.values.erase(UI_PRECEDENCE_LOCAL);
                const auto* selected = fallback.effective();
                const auto& next = source && !update.clear ? update.value.value : selected ? selected->value : descriptor.default_value;
                if (!visual_layout::set(layout, declaration.property, next) || !visual_layout::valid(layout)) return UI_ERROR_INVALID_ARGUMENT;
            }
        }
        updates.nodes.push_back(std::move(update));
    }
    return UI_OK;
}
ui_result prepare_context(ui_node& node, ui_model* inherited, ContextPlan& updates,
                          bool override_context = false, ui_model* proposed = nullptr, bool local = false,
                          ui_model* releasing = nullptr)
{
    auto* effective = override_context ? (local ? proposed : inherited) :
        node.has_local_data_context ? node.local_data_context : inherited;
    if (releasing && effective == releasing) effective = nullptr;
    if (!override_context) for (const auto& declaration : node.declared_bindings) {
        if (declaration.property != UI_PROPERTY_DATA_CONTEXT) continue;
        auto* source = declaration.uses_data_context ? inherited : declaration.model;
        if (releasing && source == releasing) source = nullptr;
        const auto* prepared = declaration.mode == UI_BIND_ONE_TIME && !declaration.uses_data_context ? nullptr :
            components::prepared_binding_value(updates.components, source, declaration.path);
        if (source == declaration.model && !prepared) continue;
        ContextUpdate update{&node, declaration, {}};
        update.binding.model = source;
        update.binding.model_id = source ? source->debug_id : 0;
        update.binding.pending = false;
        update.value.value.kind = UI_VALUE_MODEL;
        if (source) {
            if (source->callbacks) return UI_ERROR_INVALID_STATE;
            if (auto status=ensure_node_path(node,*source,declaration.path,declaration.property);status!=UI_OK) return status;
            const auto property = source->properties.find(declaration.path);
            if (property == source->properties.end()) return UI_ERROR_INVALID_ARGUMENT;
            Value value; const char* code = nullptr;
            if (prepared) value = *prepared;
            else if (auto status = read(*source, property->second, value, code); status != UI_OK) return status;
            if (auto status = convert(node, update.binding, value, update.value, update.clear); status != UI_OK) return status;
        }
        effective = update.value.value.model;
        if (releasing && effective == releasing) effective = update.value.value.model = nullptr;
        updates.nodes.push_back(std::move(update));
    }
    if (node.component || node.extended_properties || (node.owner && !components::registry(node.owner).extensions.empty())) {
        if (auto status = components::prepare_inherited_values(node, updates.components); status != UI_OK) return status;
        if (node.component) {
            if (auto status = components::prepare_context_bindings(*node.component, effective, updates.components); status != UI_OK) return status;
        }
        if (node.extended_properties) {
            if (auto status = components::prepare_context_bindings(*node.extended_properties, effective, updates.components); status != UI_OK) return status;
        }
    }
    if (auto status = prepare_node_context(node, effective, updates); status != UI_OK) return status;
    for (auto* child : node.children) {
        if (child->content_owner) continue;
        if (auto status = prepare_context(*child, effective, updates, false, nullptr, false, releasing); status != UI_OK) return status;
    }
    if (node.component) {
        auto visit = [&](auto& self, ui_node& visual) -> ui_result {
            if (visual.content_owner == &node) return prepare_context(visual, effective, updates, false, nullptr, false, releasing);
            if (visual.component) return UI_OK;
            for (auto* child : visual.children) if (auto status = self(self, *child); status != UI_OK) return status;
            return UI_OK;
        };
        for (auto* visual : node.children) if (auto status = visit(visit, *visual); status != UI_OK) return status;
    }
    return UI_OK;
}
ui_result commit_context(ContextPlan& updates)
{
    // Reserve before publishing any values. The prepared values own strings and
    // geometry; no user getter is called during the commit pass.
    for (auto& update : updates.nodes) update.node->bindings.reserve(update.node->declared_bindings.size());
    struct Guard { ~Guard() { committing_context = false; } } guard;
    committing_context = true;
    if (auto status = components::commit_context_bindings(updates.components); status != UI_OK) return status;
    for (auto& update : updates.nodes) {
        auto& node = *update.node;
        const auto property = update.binding.property;
        const bool previous = std::exchange(node.applying_binding, true);
        const auto status = update.binding.mode == UI_BIND_ONE_WAY_TO_SOURCE ? UI_OK :
            (update.binding.model && !update.clear) || property == UI_PROPERTY_DATA_CONTEXT
            ? ui_node_set_property(&node, property, &update.value.value)
            : ui_node_clear_property(&node, property);
        node.applying_binding = previous;
        if (status != UI_OK) return status;
        std::erase_if(node.bindings, [&](const auto& binding) { return binding.property == property; });
        for (auto& declaration : node.declared_bindings)
            if (declaration.property == property) declaration = update.binding;
        if (update.binding.model && update.binding.mode != UI_BIND_ONE_TIME)
        {
            if (property == UI_PROPERTY_DATA_CONTEXT) update.binding.model->has_context_targets = true;
            node.bindings.push_back(std::move(update.binding));
        }
    }
    for (auto [grid, model] : updates.grids)
        if (auto status = refresh_grid_bindings(*grid, model); status != UI_OK) return status;
    for (auto* host : updates.content_hosts) queue_items_refresh(*host);
    return commit_data_matches(updates.data_matches);
}
ui_result refresh_context(ui_node& root, ui_model* proposed, bool local, bool reevaluate_root)
{
    ContextPlan updates;
    if (auto status = prepare_context(root, root.inheritance_parent() ? binding_data_context(*root.inheritance_parent()) : nullptr, updates,
        !reevaluate_root, proposed, local); status != UI_OK) return status;
    if (auto status = commit_context(updates); status != UI_OK) return status;
    if (!reevaluate_root) {
        root.local_data_context = proposed;
        root.has_local_data_context = local;
    }
    for (auto* source : updates.routed) source->refresh_command();
    return UI_OK;
}
ui_result change_context(ui_node* node, ui_model* model, bool local, bool reevaluate_root = false)
{
    if (!node || (model && model->owner != node->owner)) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status = binding_app_check(node->owner); status != UI_OK) return status;
    if (changing_context || (model && model->callbacks)) return UI_ERROR_INVALID_STATE;
    struct Guard { ~Guard() { changing_context = false; } } guard;
    changing_context = true;
    ui_result status;
    try { status = refresh_context(*node, model, local, reevaluate_root); }
    catch (const std::bad_alloc&) { status = UI_ERROR_OUT_OF_MEMORY; }
    return status;
}
}
ui_result binding_initialize_data_triggers(ui_node& node)
{
    if (node.table) {
        auto* model = binding_data_context(node);
        if (auto status = prepare_column_paths(node, model); status != UI_OK) return status;
        if (auto status = refresh_grid_bindings(node, model); status != UI_OK) return status;
    }
    std::vector<DataMatch> updates;
    if (auto status = prepare_data_context(node,binding_data_context(node),updates); status != UI_OK) return status;
    return commit_data_matches(updates);
}
ui_result binding_refresh_data_context(ui_node& root)
{
    return change_context(&root, root.local_data_context, root.has_local_data_context, true);
}
// Preflight all detached siblings before publishing any new binding sources.
ui_result binding_refresh_data_contexts(const std::vector<ui_node*>& roots)
{
    if (roots.size() == 1) return binding_refresh_data_context(*roots.front());
    if (changing_context) return UI_ERROR_INVALID_STATE;
    struct Guard { ~Guard() { changing_context = false; } } guard;
    changing_context = true;
    try {
        ContextPlan updates;
        for (auto* root : roots) {
            auto* parent = root->inheritance_parent();
            if (auto status = prepare_context(*root, parent ? binding_data_context(*parent) : nullptr, updates); status != UI_OK) return status;
        }
        if (auto status = commit_context(updates); status != UI_OK) return status;
        for (auto* source : updates.routed) source->refresh_command();
        return UI_OK;
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
}
ui_result binding_set_data_context(ui_node* node, ui_model* model, bool has_value)
{
    if (committing_context) {
        node->local_data_context = model;
        node->has_local_data_context = has_value;
        return UI_OK;
    }
    return change_context(node, model, has_value);
}
ui_result binding_release_data_context(ui_model& model)
{
    if (changing_context) return UI_ERROR_INVALID_STATE;
    struct Guard { ~Guard() { changing_context = false; releasing_model = false; } } guard;
    changing_context = true;
    releasing_model = true;
    try {
        ContextPlan updates;
        for (auto& node : binding_app_nodes(model.owner)) {
            if (!node->parent)
                if (auto status = prepare_context(*node, nullptr, updates, false, nullptr, false, &model); status != UI_OK) return status;
        }
        if (auto status = commit_context(updates); status != UI_OK) return status;
        // Keep the local-value marker: destroying a local context creates an
        // explicit null boundary, rather than unexpectedly exposing a parent.
        for (auto& node : binding_app_nodes(model.owner)) {
            if (node->command_parameter && node->command_parameter->value.kind == UI_VALUE_MODEL &&
                node->command_parameter->value.model == &model) {
                node->command_parameter.reset();
                node->refresh_command();
            }
            for (auto key : {UI_PROPERTY_COMMAND_PARAMETER, UI_PROPERTY_SELECTED_ITEM}) {
                if (auto slot = node->property_slots.find(key); slot != node->property_slots.end())
                    for (auto& [_, value] : slot->second.values)
                        if (value.value.kind == UI_VALUE_MODEL && value.value.model == &model) value.value.model = nullptr;
            }
            if (node->table && node->table->selection_model == model.debug_id) {
                node->table->selection_model = 0;
                queue_items_refresh(*node);
            }
            if (auto slot = node->property_slots.find(UI_PROPERTY_SELECTED_ITEMS); slot != node->property_slots.end())
                for (auto& [_, value] : slot->second.values)
                    if (value.value.model == &model) value.value.model = nullptr;
            if (node->items_source == &model) {
                node->items_source = nullptr;
                queue_items_refresh(*node);
                node->realized_source_id = 0;
                binding_app_dirty(model.owner);
            }
            if (auto slot = node->property_slots.find(UI_PROPERTY_ITEMS_SOURCE); slot != node->property_slots.end())
                for (auto& [_, value] : slot->second.values)
                    if (value.value.model == &model) value.value.model = nullptr;
            if (node->local_data_context == &model) node->local_data_context = nullptr;
            if (auto slot = node->property_slots.find(UI_PROPERTY_DATA_CONTEXT); slot != node->property_slots.end())
                for (auto& [_, value] : slot->second.values)
                    if (value.value.model == &model) value.value.model = nullptr;
        }
        for (auto* source : updates.routed) source->refresh_command();
        return UI_OK;
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
}
bool binding_releasing_model() { return releasing_model; }
ui_result ui_node_set_data_context(ui_node* node, ui_model* model) {
    ui_binding_value value{}; value.kind = UI_VALUE_MODEL; value.model = model;
    return ui_node_set_property(node, UI_PROPERTY_DATA_CONTEXT, &value);
}
ui_result ui_node_clear_data_context(ui_node* node) {
    return ui_node_clear_property(node, UI_PROPERTY_DATA_CONTEXT);
}
ui_result ui_node_get_data_context(const ui_node* node, ui_model** model)
{
    if (!node || !model) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status = binding_app_check(node->owner); status != UI_OK) return status;
    *model = binding_data_context(*node);
    return UI_OK;
}
ui_result ui_node_get_data_context_source(const ui_node* node, ui_property_source* source)
{
    return ui_node_get_property_source(node, UI_PROPERTY_DATA_CONTEXT, source);
}
ui_result ui_node_bind_context_property(ui_node* node, const ui_binding_options* options)
{
    if (!node || !options) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status = binding_app_check(node->owner); status != UI_OK) return status;
    if (changing_context) return UI_ERROR_INVALID_STATE;
    if (auto status = binding_validate(*node, *options); status != UI_OK) return status;
    const auto property = canonical(options->property);
    auto* source = property == UI_PROPERTY_DATA_CONTEXT ? (node->inheritance_parent() ? binding_data_context(*node->inheritance_parent()) : nullptr) : binding_data_context(*node);
    if (auto* model = source) {
        if (auto status = ui_node_bind_property(node, model, options); status != UI_OK) return status;
        for (auto& binding : node->bindings) if (binding.property == property) binding.uses_data_context = true;
        for (auto& binding : node->declared_bindings) if (binding.property == property) binding.uses_data_context = true;
        return UI_OK;
    }
    try {
        PropertyBinding declaration{nullptr, property, options->path, options->string_format ? options->string_format : "",
            options->mode == UI_BIND_DEFAULT ? (writable(*node, property) ? UI_BIND_TWO_WAY : UI_BIND_ONE_WAY) : options->mode, options->trigger};
        declaration.expression_id = devtools::next_id(node->owner);
        declaration.uses_data_context = true;
        node->declared_bindings.reserve(node->declared_bindings.size() + 1);
        ui_binding_value empty{}; empty.kind = UI_VALUE_MODEL;
        if (declaration.mode == UI_BIND_ONE_WAY_TO_SOURCE) binding_detach(*node,property);
        else if (auto status = property == UI_PROPERTY_DATA_CONTEXT ? ui_node_set_property(node, property, &empty) : ui_node_clear_property(node, property); status != UI_OK) return status;
        node->declared_bindings.push_back(std::move(declaration));
        return UI_OK;
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
}
ui_result ui_node_binding_state(ui_node* node, ui_property property, ui_binding_state* state)
{
    if (!node || !state || !properties::valid(property)) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status = binding_app_check(node->owner); status != UI_OK) return status;
    *state = {};
    if (node->item_states) {
        for (const auto& b : *node->item_states) {
            if (!b.expression_id || b.target != canonical(property)) continue;
            const auto* host = template_states::host(*node);
            *state = {b.expression_id, host ? host->debug_id : 0, b.path, UI_BIND_ONE_WAY, 0, !host};
            return UI_OK;
        }
    }
    for (const auto* bindings : {&node->bindings, &node->declared_bindings}) {
        for (const auto& b : *bindings) {
            if (b.property == canonical(property)) {
                const auto& active=active_binding(b);
                const std::string* path=&active.path;
                if (&active!=&b) {
                    const auto input=b.model->conversion_inputs.find(*path);
                    if (input!=b.model->conversion_inputs.end() && input->second.size()==2) path=&input->second.back();
                }
                const bool no_candidate=&active==&b && node->binding_priorities.contains(b.path);
                const auto source=&active!=&b ? binding_priority_source(b,*path) : PrioritySourceInfo{path->c_str(),b.model_id};
                *state = {b.expression_id,no_candidate ? 0 : source.model_id,no_candidate ? nullptr : source.path,
                          active.mode,b.pending,b.invalid};
                return UI_OK;
            }
        }
    }
    return UI_OK;
}

ui_result ui_node_update_target(ui_node* node, ui_property property)
{
    if (!node) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status = binding_app_check(node->owner); status != UI_OK) return status;
    if (node->item_states) {
        for (auto& b : *node->item_states) {
            if (b.expression_id && b.target == canonical(property)) return template_states::refresh(*node, b);
        }
    }
    try {
        for (auto& active : node->bindings) {
            if (active.property != canonical(property)) continue;
            if (active.mode == UI_BIND_ONE_WAY_TO_SOURCE) {
                active.pending = false;
                outcome(*node,active,UI_OK,nullptr,"refresh",nullptr);
                return UI_OK;
            }
            const auto binding = active;
            auto* model = binding.model;
            if (!model || model->callbacks || model->notifying) return UI_ERROR_INVALID_STATE;
            auto source = model->properties.find(binding.path);
            if (source == model->properties.end()) return UI_ERROR_INVALID_STATE;
            active.pending = false;
            Value value;
            const char* code = nullptr;
            auto status = read(*model,source->second,value,code);
            if (status == UI_OK) {
                status = apply(*node,binding,value);
                code = apply_error(*node,binding.property,value.value.kind);
            }
            outcome(*node,binding,status,code,"refresh","Cannot refresh binding target");
            return status == UI_OK ? drain(*model) : status;
        }
        return UI_ERROR_INVALID_STATE;
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
}

namespace {
// One presentation encoder for the C, C++ and managed structured descriptors.
// The delimiters are private to the Fleck representation.
bool binding_presentation(std::string& output,const char* format,const char* fallback,const char* null_value,
                          const char* group,bool immediate)
{
    for (auto* part:{format,fallback,null_value,group})
        if (part && std::strpbrk(part,"\x1d\x1e\x1f")) return false;
    if (group && (!binding_path(group) || std::strpbrk(group,".[/"))) return false;
    if (format) output=format;
    if (fallback) { output+="\x1f" "F"; output+=fallback; }
    if (null_value) { output+="\x1fN"; output+=null_value; }
    if (group) { output+="\x1fG"; output+=group; }
    if (immediate) output+="\x1fT";
    return true;
}

bool candidate_presentation(const ui_binding_candidate& binding,std::string& output)
{
    if (!binding.path || !binding_path(binding.path) || binding.mode<UI_BIND_ONE_WAY || binding.mode>UI_BIND_ONE_WAY_TO_SOURCE ||
        binding.trigger<UI_UPDATE_PROPERTY_CHANGED || binding.trigger>UI_UPDATE_EXPLICIT ||
        (binding.flags & ~UI_BIND_TRIGGER_SPECIFIED) ||
        (binding.converter && !binding_path(binding.converter))) return false;
    if (!binding_presentation(output,binding.string_format,binding.fallback_value,binding.target_null_value,
        binding.binding_group_name,binding.trigger==UI_UPDATE_PROPERTY_CHANGED && (binding.flags & UI_BIND_TRIGGER_SPECIFIED)))
        return false;
    if (binding.selected_value_path) {
        if (*binding.selected_value_path && !binding_path(binding.selected_value_path)) return false;
        output+="\x1fP";
        output+=binding.selected_value_path;
    }
    return true;
}

// Different sources use the same nested-property machinery as a page model.
// The expression owns the bridge, never the application models it references.
struct PriorityLink {
    ui_model* source;
    std::shared_ptr<ModelObserver> observer;
    static ui_result get(void* data,ui_binding_value* value) {
        value->kind=UI_VALUE_MODEL;
        value->model=static_cast<PriorityLink*>(data)->source;
        return UI_OK;
    }
};
ui_result priority_link(const std::shared_ptr<ui_model>& bridge,ui_model* source,const std::string& name)
{
    auto link=std::make_shared<PriorityLink>();
    link->source=source;
    link->observer=std::make_shared<ModelObserver>();
    link->observer->notify=[weak=std::weak_ptr(bridge),ptr=link.get(),name](const std::string&,bool destroyed) {
        if (!destroyed) return UI_OK;
        auto model=weak.lock();
        if (!model) return UI_OK;
        ptr->source=nullptr;
        return ui_model_notify_property_changed(model.get(),name.c_str());
    };
    ui_model_property prop{sizeof(prop),1,name.c_str(),UI_VALUE_MODEL,PriorityLink::get,nullptr,link.get()};
    if (auto status=ui_model_add_property(bridge.get(),&prop);status!=UI_OK) return status;
    std::erase_if(source->observers,[](const auto& observer){return observer.expired();});
    source->observers.push_back(link->observer);
    bridge->derived_properties.push_back(std::move(link));
    return UI_OK;
}
}

PrioritySourceInfo binding_priority_source(const PropertyBinding& binding,const std::string& path)
{
    // Only strip the implementation prefix for a real bridge. A user model
    // may legitimately have a member whose name starts with the same string.
    if (binding.model && path.starts_with("__SunfleckPrioritySource")) {
        const auto dot=path.find('.');
        if (dot!=path.npos) {
            const auto prefix=std::string_view(path).substr(0,dot);
            for (const auto& [name,property] : binding.model->properties) {
                if (property.get!=PriorityLink::get || name!=prefix) continue;
                const auto* model=static_cast<PriorityLink*>(property.context)->source;
                return {path.c_str()+dot+1, model ? model->debug_id : 0};
            }
        }
    }
    return {path.c_str(),binding.model_id};
}

int binding_priority_index(const PropertyBinding& binding)
{
    if (!binding.model) return -1;
    const auto found=binding.model->properties.find(binding.path);
    if (found==binding.model->properties.end() || !found->second.active_candidate) return -1;
    const auto& member=*static_cast<const PriorityMember*>(found->second.context);
    return static_cast<int>(found->second.active_candidate-member.inputs.data());
}

ui_result ui_binding_candidate_format(const ui_binding_candidate* binding,char* output,size_t* size)
{
    if (!binding || !size) return UI_ERROR_INVALID_ARGUMENT;
    try {
        std::string presentation;
        if (!candidate_presentation(*binding,presentation)) return UI_ERROR_INVALID_ARGUMENT;
        const auto capacity=*size;
        *size=presentation.size()+1;
        if (output) {
            if (capacity<*size) return UI_ERROR_INVALID_ARGUMENT;
            std::memcpy(output,presentation.c_str(),*size);
        }
        return UI_OK;
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
}

ui_result ui_node_bind_model_options(ui_node* node,ui_model* model,ui_property property,const ui_binding_candidate* binding)
{
    if (!node || !binding) return UI_ERROR_INVALID_ARGUMENT;
    try {
        std::string presentation;
        if (!candidate_presentation(*binding,presentation)) return UI_ERROR_INVALID_ARGUMENT;
        if (binding->source) model=binding->source;
        ui_binding_options options{sizeof(options),1,property,binding->path,binding->mode,binding->trigger,presentation.c_str()};
        if (binding->converter) return ui_node_bind_converter(node,model,&options,binding->converter);
        return model ? ui_node_bind_property(node,model,&options) : ui_node_bind_context_property(node,&options);
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
}

ui_result ui_node_bind_priority_options(ui_node* node,ui_model* model,const ui_priority_binding_options* options)
{
    if (!node || !options || options->struct_size!=sizeof(*options) || options->version!=1 ||
        !options->bindings || !options->count || options->count>128 || !properties::valid(options->property))
        return UI_ERROR_INVALID_ARGUMENT;
    if (auto status=binding_app_check(node->owner);status!=UI_OK) return status;
    try {
        std::string spec,presentation;
        if (!binding_presentation(presentation,options->string_format,options->fallback_value,options->target_null_value,
                                  options->binding_group_name,false)) return UI_ERROR_INVALID_ARGUMENT;
        const auto source=[&](uint32_t i){return options->bindings[i].source ? options->bindings[i].source : model;};
        auto* common=source(0);
        bool mixed=false;
        for (uint32_t i=0;i<options->count;++i) {
            if (source(i) && source(i)->owner!=node->owner) return UI_ERROR_INVALID_ARGUMENT;
            if (source(i) && components::registry(node->owner).retiring == source(i)) return UI_ERROR_INVALID_STATE;
            if (source(i)!=common) mixed=true;
        }
        std::shared_ptr<ui_model> bridge;
        if (mixed) {
            bridge=std::make_shared<ui_model>();
            bridge->owner=node->owner;
            bridge->debug_id=devtools::next_id(node->owner);
            bridge->adapter_owner=bridge;
            common=bridge.get();
        }
        for (uint32_t i=0;i<options->count;++i) {
            const auto& child=options->bindings[i];
            std::string format;
            if (child.mode==UI_BIND_ONE_WAY_TO_SOURCE || child.binding_group_name || child.selected_value_path || !candidate_presentation(child,format))
                return UI_ERROR_INVALID_ARGUMENT;
            if (i) spec+='\x1e';
            spec+=char('0'+child.mode);
            spec+=char('0'+child.trigger);
            if (mixed) {
                if (!source(i) || child.converter || std::string_view(child.path)==".") return UI_ERROR_INVALID_ARGUMENT;
                auto name="__SunfleckPrioritySource"+std::to_string(i);
                if (auto status=priority_link(bridge,source(i),name);status!=UI_OK) return status;
                spec+=name+".";
            }
            spec+=child.path;
            spec+='\x1d';
            if (child.converter) spec+=child.converter;
            spec+='\x1d';
            spec+=format;
        }
        return ui_node_bind_priority(node,common,options->property,spec.c_str(),presentation.c_str());
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
}

ui_result ui_node_bind_priority(ui_node* node,ui_model* model,ui_property property,const char* specification,const char* presentation)
{
    if (!node || !specification || !properties::valid(property)) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status=binding_app_check(node->owner);status!=UI_OK) return status;
    try {
        std::vector<fleck::Binding> children;
        if (!fleck::parse_priority(specification,children)) return UI_ERROR_INVALID_ARGUMENT;
        auto path=fleck::priority_path(node->kind,property,specification);
        auto [entry,added]=node->binding_priorities.try_emplace(path,specification);
        if (!added && entry->second!=specification) return UI_ERROR_INVALID_ARGUMENT;
        ui_binding_options options{sizeof(options),1,property,path.c_str(),UI_BIND_ONE_WAY,UI_UPDATE_PROPERTY_CHANGED,presentation};
        auto result=model ? ui_node_bind_property(node,model,&options) : ui_node_bind_context_property(node,&options);
        if (added && result!=UI_OK) node->binding_priorities.erase(path);
        return result;
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
}
ui_result ui_node_bind_converter(ui_node* node, ui_model* model, const ui_binding_options* options,
                                 const char* converter)
{
    if (!node || !options || options->struct_size != sizeof(*options) || options->version != 1 ||
        !converter || !options->path || !binding_path(converter) || !binding_path(options->path)) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status = binding_app_check(node->owner); status != UI_OK) return status;
    try {
        auto path = fleck::conversion_path(std::string(converter) + " " + options->path);
        std::vector<std::string> inputs{converter,options->path};
        auto [where,added] = node->binding_conversions.try_emplace(path,inputs);
        if (!added && where->second != inputs) return UI_ERROR_INVALID_ARGUMENT;
        auto converted = *options;
        if (converted.mode == UI_BIND_DEFAULT) converted.mode = UI_BIND_ONE_WAY;
        converted.path = path.c_str();
        auto status = model ? ui_node_bind_property(node,model,&converted) : ui_node_bind_context_property(node,&converted);
        if (added && status != UI_OK) node->binding_conversions.erase(path);
        return status;
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
}

namespace {
ui_node* binding_group_owner(ui_node& node,const PropertyBinding& binding)
{
    const Presentation options(binding.format);
    for (auto* ancestor=&node;ancestor;ancestor=ancestor->inheritance_parent()) {
        if (!ancestor->binding_group) continue;
        if (options.group) {
            if (*ancestor->binding_group==*options.group) return ancestor;
        } else return binding_data_context(*ancestor)==binding_data_context(node) ? ancestor : nullptr;
    }
    return nullptr;
}
ui_update_source_trigger effective_trigger(ui_node& node,const PropertyBinding& binding)
{
    const auto& active=active_binding(binding);
    if (active.trigger!=UI_UPDATE_PROPERTY_CHANGED || Presentation(active.format).immediate) return active.trigger;
    return binding_group_owner(node,binding) ? UI_UPDATE_EXPLICIT : UI_UPDATE_PROPERTY_CHANGED;
}
// Follow the input of a reversible converter without invoking a setter.
std::pair<ui_model*,const std::string*> group_source(const PropertyBinding& binding,ui_binding_value* proposed=nullptr,size_t index=0)
{
    const auto& active=active_binding(binding);
    auto input=active.model->conversion_inputs.find(active.path);
    if (input==active.model->conversion_inputs.end()) {
        const auto [model,path]=binding_leaf(active);
        return {model,&path};
    }
    const auto& spec=input->second;
    const bool multi=active.model->properties.at(active.path).convert_back;
    if ((!multi && spec.size()!=2) || index>=spec.size()-1) return {};
    if (proposed && !multi) {
        auto back=active.model->converters.find("__SunfleckBack_"+spec.front());
        if (back==active.model->converters.end()) return {};
        ui_binding_value converted{};
        if (back->second.convert(back->second.context,proposed,1,&converted)!=UI_OK) return {};
        *proposed=converted;
    }
    PropertyBinding original{active.model,active.property,spec[index+1]};
    const auto [model,path]=binding_leaf(original);
    return {model,model && model->properties.contains(path) ? &model->properties.find(path)->first : nullptr};
}
}

ui_node* binding_effective_options(ui_node& node,const PropertyBinding& binding,ui_binding_mode& mode,ui_update_source_trigger& trigger)
{
    mode=active_binding(binding).mode;
    trigger=effective_trigger(node,binding);
    return writes_source(mode) ? binding_group_owner(node,binding) : nullptr;
}

ui_result ui_node_set_binding_group(ui_node* node,const char* name)
{
    if (!node || (name && *name && (!binding_path(name) || std::strpbrk(name,".[/")))) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status=binding_app_check(node->owner);status!=UI_OK) return status;
    if (binding_group_busy(*node)) return UI_ERROR_INVALID_STATE;
    try {
        if (name) node->binding_group=name;
        else node->binding_group.reset();
        node->binding_group_state.reset();
        binding_app_dirty(node->owner);
        return UI_OK;
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
}
ui_result ui_node_get_binding_group(ui_node* node,const char** name)
{
    if (!node || !name) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status=binding_app_check(node->owner);status!=UI_OK) return status;
    *name=node->binding_group ? node->binding_group->c_str() : nullptr;
    return UI_OK;
}
bool binding_receiver_matches(const PropertyBinding& binding) { return current_receiver(binding); }
size_t binding_proposal_count(const PropertyBinding& binding)
{
    const auto& active=active_binding(binding);
    if (!active.model || !writes_source(active.mode)) return 0;
    const auto property=active.model->properties.find(active.path);
    if (property!=active.model->properties.end() && property->second.convert_back)
        return active.model->conversion_inputs.at(active.path).size()-1;
    return 1;
}
bool binding_proposal_source(const PropertyBinding& binding,ui_model*& model,const std::string*& path,size_t index)
{
    if (!binding.model || !writes_source(active_binding(binding).mode)) return false;
    auto result=group_source(binding,nullptr,index);
    model=result.first;
    path=result.second;
    return true;
}
ui_result ui_node_group_member(ui_node* root,uint32_t index,ui_node** member,ui_property* target,ui_model** source,const char** path,int* pending)
{
    if (!root || !member || !target || !source || !path || !pending) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status=binding_app_check(root->owner);status!=UI_OK) return status;
    *member=nullptr; *source=nullptr; *path=nullptr; *pending=0;
    try {
        for (const auto& node:binding_app_nodes(root->owner)) {
            for (const auto& binding:node->bindings) {
                if (!binding.model || !writes_source(active_binding(binding).mode) ||
                    binding_group_owner(*node,binding)!=root) continue;
                const auto count=binding_proposal_count(binding);
                if (index>=count) { index-=static_cast<uint32_t>(count); continue; }
                const auto [model,name]=group_source(binding,nullptr,index);
                *member=node.get();
                *target=binding.property;
                *pending=binding.pending;
                if (model && name && model->properties.contains(*name)) {
                    *source=model;
                    *path=name->c_str();
                }
                return UI_OK;
            }
        }
        return UI_OK;
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
}

// The property always receives invariant text. Normalize before preview so
// "1.0" and "1.00" are the same proposal even in a multi-editor group.
static ui_result canonical_decimal_text(std::string& text, char separator)
{
    if (text.find('\0') != text.npos) return UI_ERROR_INVALID_ARGUMENT;
    if (separator == ',') {
        if (text.find('.') != text.npos) return UI_ERROR_INVALID_ARGUMENT;
        std::replace(text.begin(), text.end(), ',', '.');
    }
    ui_decimal value{};
    if (auto status = ui_decimal_parse(text.c_str(), &value); status != UI_OK) return status;
    char canonical[UI_DECIMAL_TEXT_CAPACITY];
    if (auto status = ui_decimal_format(&value, canonical, sizeof(canonical), nullptr); status != UI_OK) return status;
    text = canonical;
    return UI_OK;
}

static ui_result preview_proposals(const PropertyBinding& binding,ui_binding_value value,std::vector<Value>& proposals)
{
    if (previewing_source) return UI_ERROR_INVALID_STATE;
    auto& model=*binding.model;
    const auto& property=model.properties.at(binding.path);
    const auto count=binding_proposal_count(binding);
    std::vector<ui_binding_value> outputs(count);
    if (property.convert_back) {
        ++model.callbacks;
        ui_result status;
        try {
            status=property.convert_back(property.convert_back_context,&value,static_cast<uint32_t>(count),outputs.data());
        } catch (...) { status=UI_ERROR_INVALID_STATE; }
        --model.callbacks;
        if (status!=UI_OK) return status;
    } else {
        if (count!=1) return UI_ERROR_INVALID_STATE;
        outputs.front()=value;
    }
    // Own all strings and geometries before the first user validator runs.
    proposals.resize(count);
    std::vector<std::pair<ui_model*,const std::string*>> fields;
    fields.reserve(count);
    for (size_t i=0;i<count;++i) {
        auto& output=outputs[i];
        const auto field=group_source(binding,&output,i);
        if (!field.first || !field.second) return UI_ERROR_INVALID_ARGUMENT;
        if (std::find(fields.begin(),fields.end(),field)!=fields.end()) return UI_ERROR_INVALID_ARGUMENT;
        fields.push_back(field);
        if (auto status=binding_copy_value(output,proposals[i],output.kind);status!=UI_OK) return status;
    }
    for (size_t i=0;i<count;++i) {
        const auto [owner,name]=fields[i];
        auto& leaf=owner->properties.at(*name);
        if (!leaf.set || leaf.unresolved || owner->callbacks || owner->notifying) return UI_ERROR_INVALID_STATE;
        const auto& proposed=proposals[i].value;
        if (proposed.kind==UI_VALUE_MODEL && proposed.model && proposed.model->owner!=owner->owner)
            return UI_ERROR_INVALID_ARGUMENT;
        previewing_source=true;
        ++owner->callbacks;
        ui_result status=UI_OK;
        try {
            // Managed adapters retain the actual CLR object. A native
            // business setter must never run during validation.
            if (leaf.managed) status=leaf.set(leaf.context,&proposed);
            else if (leaf.validate) status=leaf.validate(leaf.context,&proposed);
            else if (leaf.kind!=proposed.kind) status=UI_ERROR_INVALID_ARGUMENT;
        } catch (...) { status=UI_ERROR_INVALID_STATE; }
        --owner->callbacks;
        previewing_source=false;
        if (status!=UI_OK) return status;
    }
    return UI_OK;
}

static ui_result update_source(ui_node* node, ui_property property, bool interactive,bool preview=false,std::vector<Value>* proposals=nullptr)
{
    if (!node) { return UI_ERROR_INVALID_ARGUMENT; }
    if (const auto status = binding_app_check(node->owner); status != UI_OK) { return status; }
    auto found = std::find_if(node->bindings.begin(), node->bindings.end(), [&](const auto& b) { return b.property == canonical(property); });
    if (found == node->bindings.end() || !writes_source(active_binding(*found).mode)) { return UI_ERROR_INVALID_ARGUMENT; }
    if (!preview) {
        auto* group=binding_group_owner(*node,*found);
        if (group && binding_group_busy(*group)) return UI_ERROR_INVALID_STATE;
    }
    const auto slot = node->property_slots.find(canonical(property));
    if (slot == node->property_slots.end() || !slot->second.values.contains(UI_PRECEDENCE_ANIMATION)) {
        properties::capture(*node, property);
    }
    auto* model = found->model;
    const auto binding = *found;
    bool retain_draft = node->grid_cell_editor || binding.mode == UI_BIND_ONE_WAY_TO_SOURCE;
    const auto fail = [&](ui_result status, const char* code, const char* message) {
        outcome(*node, binding, status, code, "write", message);
        return status;
    };
    const auto invalid_text = [&](const Value& current) {
        // A partial edit (e.g. "-" or a date prefix) is valid editor state.
        // Report the validation error locally and let the user finish typing.
        if (!interactive && !preview) {
            // An unsuccessful explicit/grid commit must remain correctable,
            // and a second commit must not skip the invalid editor. A setter
            // may rebind the target, so don't retain an iterator across it.
            if (!retain_draft) (void)apply(*node, binding, current);
            else if (binding.pending) {
                for (auto& active : node->bindings) {
                    if (active.expression_id == binding.expression_id && current_receiver(active)) active.pending = true;
                }
            }
        }
        fail(UI_ERROR_INVALID_ARGUMENT, "invalid_source_value", "Editor text does not match the source type");
        return interactive ? UI_OK : UI_ERROR_INVALID_ARGUMENT;
    };
    if (model->callbacks || model->notifying) { return fail(UI_ERROR_INVALID_STATE, "model_busy", "Cannot write back during a model callback"); }
    const auto path = found->path;
    const auto source = model->properties.find(path);
    if (source == model->properties.end() || !source->second.writable_binding()) { return fail(UI_ERROR_INVALID_STATE, "read_only", "Binding source is missing or read-only"); }
    try {
        if (!preview) {
            if ((node->grid_cell_editor || source->second.convert_back) && binding_grid_committing(node->owner)) return UI_ERROR_INVALID_STATE;
            found->normalize_on_blur = false;
            if (source->second.convert_back) {
                if (!found->pending) {
                    found->edit_owner=model->debug_id;
                    found->edit_path=path;
                    found->edit_revision=source->second.receiver_revision;
                    found->pending=true;
                }
                const auto status=binding_commit_multi(*node,binding.property);
                // User converters and setters can replace an expression.
                for (auto& active:node->bindings) {
                    if (active.expression_id!=binding.expression_id || active.model!=model) continue;
                    if (status!=UI_OK) {
                        active.rejected_proposal=true;
                        fail(status,"invalid_source_value","MultiBinding conversion, validation or write failed");
                        return interactive && status==UI_ERROR_INVALID_ARGUMENT ? UI_OK : status;
                    }
                    active.pending=false;
                    active.rejected_proposal=false;
                    outcome(*node,binding,UI_OK,nullptr,"write",nullptr);
                    if (interactive && binding.trigger==UI_UPDATE_PROPERTY_CHANGED && binding.property==UI_PROPERTY_TEXT && !node->numeric) {
                        active.normalize_on_blur=true;
                        return UI_OK;
                    }
                    return ui_node_update_target(node,binding.property);
                }
                return status;
            }
            found->pending = false;
        }
        Value current;
        const char* code = nullptr;
        if (const auto status = read(*model, source->second, current, code); status != UI_OK) {
            outcome(*node, binding, status, code, "write", "Cannot read the current source before writeback", code == std::string_view("getter_failed") ? nullptr : devtools::value_type(current.value.kind));
            return status;
        }
        if (binding.pending && !current_receiver(binding)) return preview ? UI_ERROR_INVALID_STATE : apply(*node, binding, current);
        if (source->second.unresolved) {
            if (preview) return UI_ERROR_INVALID_STATE;
            // Let the editor finish this input transaction with its own text
            // and caret. The next path notification replaces the draft, which
            // must never be committed to a newly assigned object.
            if (interactive && canonical(property) == UI_PROPERTY_TEXT) return UI_OK;
            return apply(*node, binding, current);
        }
        if (!source->second.writable_binding()) return fail(UI_ERROR_INVALID_STATE, "read_only", "Binding source is read-only");
        ui_binding_value value{};
        value.kind = source->second.kind;
        std::string text;
        bool equal;
        Value parsed;
        if (canonical(property) == UI_PROPERTY_TEXT) {
            const auto& field = source->second;
            retain_draft = retain_draft || field.decimal_separator || field.kind == UI_VALUE_DECIMAL ||
                (field.managed && (field.clr_type == "System.Decimal" || field.clr_type == "System.Decimal?"));
            uint32_t size = 0;
            if (const auto status = ui_node_get_text(node, nullptr, &size); status != UI_OK) { return status; }
            text.resize(size);
            if (const auto status = ui_node_get_text(node, text.data(), &size); status != UI_OK) { return status; }
            text.resize(size - 1);
            if (text.find_first_of("\r\n") != std::string::npos && !binding_allows_line_breaks(*node)) {
                if (retain_draft) return invalid_text(current);
                if (!preview) (void)apply(*node, binding, current);
                return fail(UI_ERROR_INVALID_ARGUMENT, "invalid_source_value", "A single-line editor cannot accept line breaks");
            }
            // A text converter may reject syntactically valid input. Preserve
            // that draft, but keep normal single-line rejection above.
            retain_draft = retain_draft || (field.kind == UI_VALUE_STRING && field.validate);
            if (node->numeric) {
                ui_decimal amount{};
                bool present = false;
                if (numeric_box::draft(*node, amount, present) != UI_OK) return invalid_text(current);
                if (!present) {
                    if (field.managed && (field.clr_type == "System.Decimal" || field.clr_type == "Sunfleck.Decimal128")) return invalid_text(current);
                    value.kind = UI_VALUE_MODEL;
                    equal = field.is_null;
                } else if (field.kind == UI_VALUE_DECIMAL) {
                    value = ui_value_from_decimal(amount);
                    equal = property_values::equal(value, current.value);
                } else {
                    char canonical[UI_DECIMAL_TEXT_CAPACITY];
                    if (!field.decimal_separator || ui_decimal_format(&amount, canonical, sizeof(canonical), nullptr) != UI_OK)
                        return invalid_text(current);
                    text = canonical;
                    value.kind = UI_VALUE_STRING;
                    value.string = text.c_str();
                    equal = text == current.text;
                }
            } else if (!field.managed && field.kind == UI_VALUE_DECIMAL && !text.empty()) {
                if (field.decimal_separator == ',') {
                    if (text.find('.') != text.npos) return invalid_text(current);
                    std::replace(text.begin(), text.end(), ',', '.');
                }
                auto status = binding_parse_value(text, UI_VALUE_DECIMAL, parsed);
                if (status == UI_ERROR_OUT_OF_MEMORY) return status;
                if (status != UI_OK) return invalid_text(current);
                value = parsed.value;
                equal = current.equals(parsed);
            } else if ((field.decimal_separator || (!field.managed && field.kind == UI_VALUE_DECIMAL)) && text.empty()) {
                // Reuse the nullable sentinel for validation, write and undo.
                value.kind = UI_VALUE_MODEL;
                equal = source->second.is_null;
            } else if (source->second.managed || value.kind == UI_VALUE_STRING) {
                if (source->second.decimal_separator) {
                    const auto status = canonical_decimal_text(text, source->second.decimal_separator);
                    if (status == UI_ERROR_OUT_OF_MEMORY) return status;
                    if (status != UI_OK) return invalid_text(current);
                }
                equal = value.kind==UI_VALUE_STRING && text == current.text;
                value.kind = UI_VALUE_STRING;
                value.string = text.c_str();
            } else {
                if (auto status = binding_parse_value(text, value.kind, parsed); status != UI_OK) {
                    if (status == UI_ERROR_INVALID_ARGUMENT) return invalid_text(current);
                    (void)apply(*node, binding, current);
                    return fail(status, "invalid_source_value", "Editor text does not match the source type");
                }
                value = parsed.value;
                equal = current.equals(parsed);
            }
        } else if (property == UI_PROPERTY_SELECTED_ITEM) {
            if (auto status = ui_node_get_property(node, property, &value); status != UI_OK) return status;
            if (current.value.kind == UI_VALUE_MODEL && !source->second.managed) {
                equal = value.model == current.value.model;
            } else if (!source->second.managed) {
                // Keep the owned key alive through preview, validation and
                // writeback. A cleared selection uses the nullable sentinel.
                if (value.model) {
                    if (auto status=read_selection_key(*value.model,selection_key(*node,binding),parsed);status!=UI_OK)
                        return fail(status,"path_missing","Cannot read the selected row key");
                    value=parsed.value;
                    if (value.kind!=current.value.kind && !(value.kind==UI_VALUE_MODEL && !value.model))
                        return fail(UI_ERROR_INVALID_ARGUMENT,"type_mismatch","Selected row key has a different source type");
                } else if (node->selected_identity && node->items_source && is_selector(node->kind) &&
                           current.value.kind==UI_VALUE_STRING && selection_key(*node,binding)=="Value") {
                    const auto& rows=node->items_source->collection->items;
                    auto it=std::find_if(rows.begin(),rows.end(),[&](const auto& row){return row.identity==node->selected_identity;});
                    if (it!=rows.end() && !it->model) {
                        parsed.value.kind=UI_VALUE_STRING;
                        parsed.text=it->text;
                        parsed.repoint();
                        value=parsed.value;
                    }
                }
                equal = value.kind==UI_VALUE_MODEL ? source->second.is_null : current.equals(parsed);
            } else {
                // Only an opted-in adapter can accept a row in its scalar setter.
                // An unmatched source and a cleared target both map to a null
                // handle. Let the adapter distinguish them using the CLR value.
                ui_binding_value selected{};
                if (auto status = managed_selection(*node, binding, node->items_source, selected); status != UI_OK)
                    return fail(status, "type_mismatch", "Cannot resolve the selected item");
                equal = value.model && value.model == selected.model;
                const auto key_path=Presentation(binding.format).key.value_or(node->selected_value_path);
                if (!equal && value.model && !key_path.empty() && key_path!=".") {
                    PropertyBinding key{value.model,UI_PROPERTY_SELECTED_ITEM,std::string(key_path)};
                    Value item;
                    if (auto status=binding_read_value(*key.model,key.path,item);status!=UI_OK) return status;
                    if (key.model->properties.at(key.path).unresolved) return UI_ERROR_INVALID_STATE;
                    if (auto status=project(key,"__SunfleckRawValue",UI_VALUE_MODEL,value);status!=UI_OK) return status;
                }
            }
        } else {
            ui_binding_value base{};
            if (auto status = ui_node_get_base_property(node, property, &base); status != UI_OK) return status;
            const bool projected=source->second.managed && (value.kind==UI_VALUE_STRING || value.kind==UI_VALUE_DECIMAL);
            if (projected) value.kind = base.kind;
            if (node->kind == UI_SLIDER && property == UI_PROPERTY_VALUE) {
                value.number = base.number;
                if (value.kind == UI_VALUE_INT) {
                    const double rounded = std::nearbyint(base.number);
                    if (rounded < double(INT64_MIN) || rounded >= -double(INT64_MIN)) {
                        if (!preview) (void)apply(*node, binding, current);
                        return fail(UI_ERROR_INVALID_ARGUMENT, "invalid_source_value", "Slider value exceeds the source integer range");
                    }
                    value.integer = static_cast<int64_t>(rounded);
                }
            } else {
                value.integer = base.integer;
                value.number = static_cast<double>(base.integer);
            }
            equal = !projected && (value.kind == UI_VALUE_DOUBLE ? value.number == current.value.number : value.integer == current.value.integer);
        }
        if (source->second.is_null && value.kind!=UI_VALUE_MODEL) equal=false;
        if (preview) {
            std::vector<Value> local;
            const auto status=preview_proposals(binding,value,proposals ? *proposals : local);
            if (status!=UI_OK) return fail(status,"invalid_source_value","The group contains an invalid proposed value");
            outcome(*node,binding,UI_OK,nullptr,"validate",nullptr);
            return UI_OK;
        }
        // Do not normalize away the decimal separator or reset the caret on
        // every keystroke. Other targets still see the freshly parsed value.
        struct Draft {
            ui_node* node;
            uint64_t id;
            ~Draft() {
                if (id) for (auto& active : node->bindings)
                    if (active.expression_id == id) active.pending = false;
            }
        } draft{node, 0};
        if (interactive && binding.mode != UI_BIND_ONE_WAY_TO_SOURCE && binding.property == UI_PROPERTY_TEXT && binding.trigger == UI_UPDATE_PROPERTY_CHANGED) {
            // NumericBox needs the setter's actual result for value() even
            // while it preserves the spelling of a focused, valid input.
            if (!node->numeric) {
                draft.id = binding.expression_id;
                found->pending = true;
            }
            found->normalize_on_blur = true;
        }
        if (!equal) {
            ++model->callbacks;
            ui_result status;
            try {
                status=write_property(source->second,&value);
            } catch (...) { status = UI_ERROR_INVALID_STATE; }
            --model->callbacks;
            if (status != UI_OK) {
                if (status == UI_ERROR_INVALID_ARGUMENT && binding.property == UI_PROPERTY_TEXT) {
                    (void)drain(*model);
                    return invalid_text(current);
                }
                (void)apply(*node, binding, current);
                (void)drain(*model);
                return fail(status, "setter_failed", "Model setter rejected the value or raised an exception");
            }
        }
        outcome(*node, binding, UI_OK, nullptr, "write", nullptr);
        return ui_model_notify_property_changed(model, path.c_str());
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
}
ui_result ui_node_update_source(ui_node* node, ui_property property)
{
    return update_source(node, property, false);
}
ui_result ui_node_preview_source(ui_node* node,ui_property property)
{
    if (!node) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status=binding_app_check(node->owner);status!=UI_OK) return status;
    // A validator can run before later proposal sources are read.
    TreeEditScope scope(*node->owner);
    return update_source(node,property,false,true);
}
ui_result binding_preview_values(ui_node* node,ui_property property,std::vector<BindingValue>& proposals)
{
    return update_source(node,property,false,true,&proposals);
}
bool binding_allows_line_breaks(const ui_node& node)
{
    for (const auto& binding : node.bindings) {
        if (binding.property != UI_PROPERTY_TEXT) { continue; }
        for (const auto& other : binding_app_nodes(node.owner)) {
            if (!is_editor(other->kind) || other->accepts_return) { continue; }
            for (const auto& candidate : other->bindings) {
                if (candidate.property == UI_PROPERTY_TEXT && candidate.model == binding.model && candidate.path == binding.path) { return false; }
            }
        }
    }
    return true;
}
void binding_user_changed(ui_node& node, ui_property property)
{
    if (node.numeric && property == UI_PROPERTY_TEXT) node.numeric->dirty = true;
    properties::capture(node, property);
    for (auto& binding : node.bindings) {
        if (binding.property != canonical(property) || !writes_source(active_binding(binding).mode)) { continue; }
        binding.rejected_proposal=false;
        if (effective_trigger(node,binding) != UI_UPDATE_PROPERTY_CHANGED && !binding.model->properties.at(binding.path).unresolved) {
            const auto [owner, path] = binding_leaf(binding);
            if (!owner) return;
            binding.edit_owner = owner->debug_id;
            binding.edit_path = path;
            binding.edit_revision = owner->properties.at(path).receiver_revision;
            binding.pending = true;
            return;
        }
        binding_app_error(node.owner, update_source(&node, property, true));
        return;
    }
}
void binding_flush_focus(ui_app* app)
{
    for (auto& node : binding_app_nodes(app)) {
        if (binding_node_focused(node.get())) { continue; }
        if (node->grid_cell_editor) {
            const auto* edit = node->grid_edit_binding();
            if (!edit || effective_trigger(*node, *edit) == UI_UPDATE_EXPLICIT) continue;
            if (edit->pending || node->editing_row()) {
                auto* row = node->grid_row();
                const auto result = row ? binding_finish_grid_row(row,true,true) : ui_data_grid_finish_edit(node.get(),1);
                if (result != UI_OK) {
                    if (result != UI_ERROR_INVALID_ARGUMENT) binding_app_error(app, result);
                }
                continue;
            }
        }
        for (size_t i = 0; i < node->bindings.size(); ++i) {
            if (node->bindings[i].pending && !node->bindings[i].rejected_proposal &&
                effective_trigger(*node,node->bindings[i]) != UI_UPDATE_EXPLICIT) { binding_app_error(app, update_source(node.get(), node->bindings[i].property, true)); }
            else if (node->bindings[i].normalize_on_blur) {
                node->bindings[i].normalize_on_blur = false;
                if (!node->bindings[i].invalid) binding_app_error(app, ui_node_update_target(node.get(), node->bindings[i].property));
            }
        }
    }
}

ui_result ui_model_add_text_source(ui_model* model, const char* path, ui_text_source* source)
{
    if (!model || !source || model->owner != source->owner || !path) { return UI_ERROR_INVALID_ARGUMENT; }
    if (const auto status = binding_app_check(model->owner); status != UI_OK) { return status; }
    try {
        auto adapter = std::make_unique<ui_model::Adapter>();
        adapter->source = source;
        const ui_model_property property{sizeof(property), 1, path, UI_VALUE_STRING,
            [](void* context, ui_binding_value* value) -> ui_result {
                auto& adapter = *static_cast<ui_model::Adapter*>(context);
                if (!adapter.source) { return UI_ERROR_INVALID_STATE; }
                adapter.text = utf8_text::encode(adapter.source->value);
                *value = {}; value->kind = UI_VALUE_STRING; value->string = adapter.text.c_str(); return UI_OK;
            }, [](void* context, const ui_binding_value* value) -> ui_result {
                auto& adapter = *static_cast<ui_model::Adapter*>(context);
                return adapter.source ? ui_text_source_set(adapter.source, value->string) : UI_ERROR_INVALID_STATE;
            }, adapter.get()};
        model->adapters.reserve(model->adapters.size() + 1);
        source->property_observers.reserve(source->property_observers.size() + 1);
        std::pair<ui_model*, std::string> observer{model, path};
        if (const auto status = ui_model_add_property(model, &property); status != UI_OK) { return status; }
        model->adapters.push_back(std::move(adapter));
        source->property_observers.push_back(std::move(observer));
        return UI_OK;
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
}
ui_result ui_model_add_command(ui_model* model, const char* path, ui_command* command)
{
    if (!model || !command || command->owner != model->owner) { return UI_ERROR_INVALID_ARGUMENT; }
    if (const auto status = binding_app_check(model->owner); status != UI_OK) { return status; }
    if (components::registry(model->owner).retiring == command) return UI_ERROR_INVALID_STATE;
    try {
        auto adapter = std::make_unique<ui_model::Adapter>();
        adapter->command = command;
        const ui_model_property property{sizeof(property), 1, path, UI_VALUE_COMMAND,
            [](void* context, ui_binding_value* value) -> ui_result {
                *value = {}; value->kind = UI_VALUE_COMMAND; value->command = static_cast<ui_model::Adapter*>(context)->command; return UI_OK;
            }, nullptr, adapter.get()};
        model->adapters.reserve(model->adapters.size() + 1);
        if (const auto status = ui_model_add_property(model, &property); status != UI_OK) { return status; }
        model->properties.at(path).command_modes = command->asynchronous() ? UI_COMMAND_SUPPORTS_ASYNC : UI_COMMAND_SUPPORTS_SYNC;
        model->adapters.push_back(std::move(adapter));
        return UI_OK;
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
}
void binding_text_source_changed(ui_text_source& source)
{
    for (const auto& [model, path] : source.property_observers) {
        binding_app_error(source.owner, ui_model_notify_property_changed(model, path.c_str()));
    }
}

ui_result ui_value_parse(ui_value_kind kind, const char* utf8, ui_binding_value* value, double* geometry, uint32_t geometry_count) {
    if (!utf8 || !value) return UI_ERROR_INVALID_ARGUMENT;
    const auto count = property_values::dimensions(kind);
    if (count && (!geometry || geometry_count < count)) return UI_ERROR_INVALID_ARGUMENT;
    try {
        BindingValue parsed;
        const auto status = binding_parse_value(utf8, kind, parsed);
        if (status != UI_OK) return status;
        auto result = parsed.value;
        if (count) { std::memcpy(geometry, parsed.geometry.data(), count * sizeof(double)); result.geometry = geometry; }
        if (kind == UI_VALUE_STRING) result.string = utf8;
        *value = result;
        return UI_OK;
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
}
