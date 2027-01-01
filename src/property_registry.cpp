#include "property.h"
#include "components.h"
#include "ui_tree.h"
#include <atomic>
#include <limits>

// Tokens never contain addresses and are never recycled. Failed registrations
// may consume tokens, so a stale token cannot accidentally identify a new type.
ui_property_id properties::allocate_id() {
    static std::atomic<ui_property_id> next{ui_property_id{1} << 32};
    auto id = next.load(std::memory_order_relaxed);
    while (id != std::numeric_limits<ui_property_id>::max()) {
        if (next.compare_exchange_weak(id, id + 1, std::memory_order_relaxed)) return id;
    }
    return 0;
}

namespace {
using components::Key;
using components::ExtendedMetadata;
using components::ExtendedProperty;

Key owner_of(const ui_node& node) {
    if (node.component) return node.component->type->key;
    const auto* name = devtools::control_name(node.public_kind());
    return {"urn:sunfleck:v1", name ? name : ""};
}

bool valid_owner(const char* ns, const char* owner) {
    return ns && *ns && owner && fleck::valid_binding_name(owner);
}

bool occupied(ui_app* app, const Key& owner, const std::string& name) {
    auto& registry = components::registry(app);
    for (const auto& [id, property] : registry.extensions) {
        if (property.name == name && property.owners.contains(owner)) return true;
    }
    const auto type = registry.types.find(owner);
    if (type != registry.types.end()) {
        for (const auto& property : type->second->properties) {
            if (property.name == name) return true;
        }
    }
    return false;
}

ui_result copy_metadata(const ui_extended_property_metadata* input, ui_property_id id, ExtendedMetadata& output) {
    if (!input || input->struct_size != sizeof(*input)) return UI_ERROR_INVALID_ARGUMENT;
    if (input->version != 1) return UI_ERROR_VERSION_MISMATCH;
    auto& property = output.defaults;
    const auto& value = input->default_value;
    property.metadata = {sizeof(property.metadata), 1, input->flags, nullptr, nullptr, nullptr};
    if (value.kind < UI_VALUE_STRING || value.kind > UI_VALUE_DECIMAL ||
        ((value.kind == UI_VALUE_COMMAND || value.kind == UI_VALUE_MODEL) && value.command) ||
        !components::valid_metadata(property.metadata, value.kind, false) ||
        input->default_mode < UI_BIND_ONE_WAY || input->default_mode > UI_BIND_DEFAULT ||
        (input->default_mode == UI_BIND_TWO_WAY && !(input->flags & UI_PROPERTY_TWO_WAY))) {
        return UI_ERROR_INVALID_ARGUMENT;
    }
    if (auto status = binding_copy_value(value, property, value.kind); status != UI_OK) return status;
    property.id = id;
    // The internal key must never collide with a different owner's same-named
    // attached property, or with a special binding name such as DataContext.
    property.name = std::to_string(id);
    property.mode = input->default_mode == UI_BIND_DEFAULT ? UI_BIND_ONE_WAY : input->default_mode;
    output.callbacks = *input;
    output.callbacks.default_value = {}; // Owned, pointer-repaired copy is in defaults.
    return UI_OK;
}

ui_result register_extension(ui_app* app, const char* ns, const char* owner, const char* name,
                             const ui_extended_property_metadata* metadata, ui_property_id* result, bool attached) {
    if (auto status = binding_app_check(app); status != UI_OK) return status;
    if (!valid_owner(ns, owner) || !name || !fleck::valid_binding_name(name) || !result) return UI_ERROR_INVALID_ARGUMENT;
    try {
        ExtendedProperty entry;
        entry.declaring = {ns, owner};
        entry.name = name;
        entry.qualified_name = entry.declaring.second + "." + name;
        entry.attached = attached;
        if (occupied(app, entry.declaring, name)) return UI_ERROR_INVALID_ARGUMENT;
        const auto id = properties::allocate_id();
        if (!id) return UI_ERROR_OUT_OF_MEMORY;
        if (auto status = copy_metadata(metadata, id, entry.owners[entry.declaring]); status != UI_OK) return status;
        components::registry(app).extensions.emplace(id, std::move(entry));
        *result = id;
        return UI_OK;
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
}

ui_result extend_owner(ui_app* app, ui_property_id id, const char* ns, const char* owner,
                       const ui_extended_property_metadata* metadata, bool replace) {
    if (auto status = binding_app_check(app); status != UI_OK) return status;
    if (!valid_owner(ns, owner)) return UI_ERROR_INVALID_ARGUMENT;
    auto& extensions = components::registry(app).extensions;
    const auto found = extensions.find(id);
    if (found == extensions.end()) return UI_ERROR_INVALID_ARGUMENT;
    try {
        const Key key{ns, owner};
        auto& entry = found->second;
        if (entry.sealed.contains(key)) return UI_ERROR_INVALID_STATE;
        if (replace) {
            if (!metadata || (!entry.attached && !entry.owners.contains(key))) return UI_ERROR_INVALID_ARGUMENT;
        } else if (occupied(app, key, entry.name)) return UI_ERROR_INVALID_ARGUMENT;
        const auto& original = entry.owners.at(entry.declaring);
        ExtendedMetadata next;
        if (metadata) {
            if (auto status = copy_metadata(metadata, id, next); status != UI_OK) return status;
            if (next.defaults.value.kind != original.defaults.value.kind ||
                ((next.defaults.metadata.flags ^ original.defaults.metadata.flags) & UI_PROPERTY_INHERITS))
                return UI_ERROR_INVALID_ARGUMENT;
        } else next = original;
        entry.owners.insert_or_assign(key, std::move(next));
        return UI_OK;
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
}

struct Target {
    ui_property builtin{};
    const components::Property* custom = nullptr;
    ui_component* holder = nullptr;
    const ExtendedProperty* extension = nullptr;
};

const ExtendedMetadata* metadata_for(const ui_node& node, ExtendedProperty& entry,
                                     const ui_registered_binding_options* binding) {
    const auto owner = owner_of(node);
    auto match = entry.owners.find(owner);
    if (match == entry.owners.end()) {
        if (!entry.attached) return nullptr;
        match = entry.owners.find(entry.declaring);
    }
    if (binding) {
        const auto flags = match->second.defaults.metadata.flags;
        if (!(flags & UI_PROPERTY_BINDABLE) ||
            (binding->mode == UI_BIND_TWO_WAY && !(flags & UI_PROPERTY_TWO_WAY))) return nullptr;
    }
    entry.sealed.insert(owner);
    if (owner != match->first) entry.sealed.insert(match->first);
    return &match->second;
}

ui_result resolve(ui_node* node, ui_property_id id, Target& target, const ui_registered_binding_options* binding = nullptr) {
    if (!node || !id) return UI_ERROR_INVALID_ARGUMENT;
    if (auto result = binding_app_check(node->owner); result != UI_OK) return result;
    if (node->component && node->component->destroyed) return UI_ERROR_INVALID_STATE;
    if (id <= properties::count) {
        target.builtin = ui_property(id - 1);
        ui_property_descriptor descriptor{sizeof(descriptor), 1};
        return ui_property_describe(node->kind, target.builtin, &descriptor);
    }
    // Lazy extension initialization seals metadata and can run application
    // callbacks. Reject unsupported options before the first value access.
    if (binding && (!binding->path || binding->mode < UI_BIND_ONE_WAY || binding->mode > UI_BIND_DEFAULT ||
                    binding->trigger != UI_UPDATE_PROPERTY_CHANGED || (binding->string_format && *binding->string_format)))
        return UI_ERROR_INVALID_ARGUMENT;
    if (node->component) for (const auto& property : node->component->type->properties) {
        if (property.id == id) { target.custom = &property; target.holder = node->component.get(); return UI_OK; }
    }
    auto& extensions = components::registry(node->owner).extensions;
    const auto found = extensions.find(id);
    if (found == extensions.end()) return UI_ERROR_INVALID_ARGUMENT;
    try {
        auto& entry = found->second;
        if (binding && !binding_path(binding->path)) return UI_ERROR_INVALID_ARGUMENT;
        const auto* metadata = metadata_for(*node, entry, binding);
        if (!metadata) return UI_ERROR_INVALID_ARGUMENT;
        if (auto status = components::initialize_extension(*node, *metadata); status != UI_OK) return status;
        target.custom = &metadata->defaults;
        target.holder = node->extended_properties.get();
        target.extension = &entry;
        return UI_OK;
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
}
}

const components::ExtendedMetadata* components::extension_metadata(const ui_node& node, ExtendedProperty& entry) {
    return metadata_for(node, entry, nullptr);
}

ui_result ui_app_register_property(ui_app* app, const char* ns, const char* owner, const char* name,
                                   const ui_extended_property_metadata* metadata, ui_property_id* property) {
    return register_extension(app, ns, owner, name, metadata, property, false);
}
ui_result ui_app_register_attached_property(ui_app* app, const char* ns, const char* owner, const char* name,
                                            const ui_extended_property_metadata* metadata, ui_property_id* property) {
    return register_extension(app, ns, owner, name, metadata, property, true);
}
ui_result ui_app_add_property_owner(ui_app* app, ui_property_id property, const char* ns, const char* owner,
                                    const ui_extended_property_metadata* metadata) {
    return extend_owner(app, property, ns, owner, metadata, false);
}
ui_result ui_app_override_property_metadata(ui_app* app, ui_property_id property, const char* ns, const char* owner,
                                            const ui_extended_property_metadata* metadata) {
    return extend_owner(app, property, ns, owner, metadata, true);
}

ui_result ui_node_resolve_property(ui_node* node, const char* name, ui_property_id* property) {
    if (!node || !name || !property) return UI_ERROR_INVALID_ARGUMENT;
    if (auto result = binding_app_check(node->owner); result != UI_OK) return result;
    if (node->component) {
        if (node->component->destroyed) return UI_ERROR_INVALID_STATE;
        for (const auto& candidate : node->component->type->properties) {
            if (candidate.name == name) { *property = candidate.id; return UI_OK; }
        }
    }
    ui_property builtin;
    if (properties::find(properties::canonical_name(node->public_kind(), name), builtin)) {
        Target target;
        const auto id = ui_property_id(builtin) + 1;
        if (resolve(node, id, target) == UI_OK) { *property = id; return UI_OK; }
    }
    try {
        const auto owner = owner_of(*node);
        ui_property_id resolved = 0;
        for (const auto& [id, entry] : components::registry(node->owner).extensions) {
            if (!entry.attached && !entry.owners.contains(owner)) continue;
            if (entry.qualified_name != name && entry.name != name) continue;
            if (resolved) return UI_ERROR_INVALID_ARGUMENT;
            resolved = id;
        }
        if (!resolved) return UI_ERROR_INVALID_ARGUMENT;
        *property = resolved;
        return UI_OK;
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
}

ui_result ui_node_describe_registered_property(ui_node* node, ui_property_id property, ui_registered_property_descriptor* descriptor) {
    if (!descriptor || descriptor->struct_size != sizeof(*descriptor)) return UI_ERROR_INVALID_ARGUMENT;
    if (descriptor->version != 1) return UI_ERROR_VERSION_MISMATCH;
    Target target;
    if (auto result = resolve(node, property, target); result != UI_OK) return result;
    ui_registered_property_descriptor output{};
    output.struct_size = sizeof(output); output.version = 1; output.id = property;
    if (target.custom) {
        const auto& value = *target.custom;
        const auto& key = target.extension ? target.extension->declaring : target.holder->type->key;
        output.name = target.extension ? target.extension->name.c_str() : value.name.c_str();
        output.owner_namespace = key.first.c_str();
        output.owner_name = key.second.c_str();
        output.kind = value.value.kind; output.flags = value.metadata.flags;
        output.read_only = value.read_only; output.default_value = value.value;
    } else {
        ui_property_descriptor builtin{sizeof(builtin), 1};
        if (auto result = ui_property_describe(node->kind, target.builtin, &builtin); result != UI_OK) return result;
        output.name = builtin.name;
        output.owner_namespace = "urn:sunfleck:v1"; output.owner_name = "VisualElement";
        output.kind = builtin.kind; output.flags = builtin.flags; output.default_value = builtin.default_value;
    }
    *descriptor = output;
    return UI_OK;
}

ui_result ui_node_get_registered_property(ui_node* node, ui_property_id property, ui_binding_value* value) {
    if (!value) return UI_ERROR_INVALID_ARGUMENT;
    Target target;
    if (auto result = resolve(node, property, target); result != UI_OK) return result;
    return target.custom ? ui_component_get_property(target.holder, target.custom->name.c_str(), value)
                         : ui_node_get_property(node, target.builtin, value);
}
ui_result ui_node_get_registered_base_property(ui_node* node, ui_property_id property, ui_binding_value* value) {
    if (!value) return UI_ERROR_INVALID_ARGUMENT;
    Target target;
    if (auto result = resolve(node, property, target); result != UI_OK) return result;
    return target.custom ? ui_component_get_base_property(target.holder, target.custom->name.c_str(), value)
                         : ui_node_get_base_property(node, target.builtin, value);
}
ui_result ui_node_get_registered_property_source(ui_node* node, ui_property_id property, ui_property_source* source) {
    if (!source) return UI_ERROR_INVALID_ARGUMENT;
    Target target;
    if (auto result = resolve(node, property, target); result != UI_OK) return result;
    return target.custom ? ui_component_get_property_source(target.holder, target.custom->name.c_str(), source)
                         : ui_node_get_property_source(node, target.builtin, source);
}
ui_result ui_node_set_registered_property(ui_node* node, ui_property_id property, ui_value_precedence precedence, const ui_binding_value* value) {
    if (!value || precedence < UI_PRECEDENCE_INHERITED || precedence > UI_PRECEDENCE_ANIMATION) return UI_ERROR_INVALID_ARGUMENT;
    Target target;
    if (auto result = resolve(node, property, target); result != UI_OK) return result;
    if (target.custom && target.custom->read_only) return UI_ERROR_INVALID_ARGUMENT;
    return target.custom ? ui_component_set_property_layer(target.holder, target.custom->name.c_str(), precedence, value)
                         : ui_node_set_property_layer(node, target.builtin, precedence, value);
}
ui_result ui_node_clear_registered_property(ui_node* node, ui_property_id property, ui_value_precedence precedence) {
    if (precedence < UI_PRECEDENCE_INHERITED || precedence > UI_PRECEDENCE_ANIMATION) return UI_ERROR_INVALID_ARGUMENT;
    Target target;
    if (auto result = resolve(node, property, target); result != UI_OK) return result;
    if (target.custom && target.custom->read_only) return UI_ERROR_INVALID_ARGUMENT;
    return target.custom ? ui_component_clear_property_layer(target.holder, target.custom->name.c_str(), precedence)
                         : ui_node_clear_property_layer(node, target.builtin, precedence);
}
ui_result ui_node_bind_registered_property(ui_node* node, ui_model* model, const ui_registered_binding_options* options) {
    if (!options || options->struct_size != sizeof(*options)) return UI_ERROR_INVALID_ARGUMENT;
    if (options->version != 1) return UI_ERROR_VERSION_MISMATCH;
    if (!node || !model || model->owner != node->owner) return UI_ERROR_INVALID_ARGUMENT;
    Target target;
    if (auto result = resolve(node, options->property, target, options); result != UI_OK) return result;
    if (target.custom) {
        return ui_component_bind_property(target.holder, target.custom->name.c_str(), model, options->path, options->mode);
    }
    const ui_binding_options binding{sizeof(binding), 1, target.builtin, options->path, options->mode, options->trigger, options->string_format};
    return ui_node_bind_property(node, model, &binding);
}

ui_result ui_node_bind_registered_context_property(ui_node* node, const ui_registered_binding_options* options) {
    if (!options || options->struct_size != sizeof(*options)) return UI_ERROR_INVALID_ARGUMENT;
    if (options->version != 1) return UI_ERROR_VERSION_MISMATCH;
    Target target;
    if (auto result = resolve(node, options->property, target, options); result != UI_OK) return result;
    if (target.custom) {
        return components::bind_context_property(*target.holder, target.custom->name.c_str(), options->path, options->mode);
    }
    const ui_binding_options binding{sizeof(binding), 1, target.builtin, options->path, options->mode, options->trigger, options->string_format};
    return ui_node_bind_context_property(node, &binding);
}
