#include "fleck.h"
#include "numeric_box.h"
#include "standard_resources.h"
#include "resource_limits.h"
#include "utf8_text.h"
#include "ui_tree.h"
#include "command_options.h"
#include "dock.h"
#include "fleck_schema.h"

#include <algorithm>
#include <charconv>
#include <utility>
#include <cstdio>

namespace fleck {
bool prepare_cell_editor(Element& root)
{
    unsigned inputs = 0;
    auto prepare = [&](auto& self, Element& part) -> bool {
        part.editing_input = false;
        for (auto& binding : part.bindings) {
            // Only declared inputs write to the row. Auxiliary bindings stay read-only.
            if (binding.mode == UI_BIND_DEFAULT) binding.mode = UI_BIND_ONE_WAY;
            if (binding.mode == UI_BIND_ONE_WAY_TO_SOURCE) return false;
            if (binding.mode != UI_BIND_TWO_WAY) continue;
            const bool text = part.kind == UI_TEXT_BOX && binding.property == UI_PROPERTY_TEXT;
            const bool value = binding.property == UI_PROPERTY_VALUE &&
                (part.kind == UI_CHECK_BOX || part.kind == UI_TOGGLE_BUTTON ||
                 part.kind == UI_SLIDER || part.kind == UI_SPIN_BOX);
            const bool choice = part.kind == UI_COMBO_BOX &&
                (binding.property == UI_PROPERTY_VALUE || (binding.property == UI_PROPERTY_SELECTED_ITEM &&
                    std::any_of(part.bindings.begin(), part.bindings.end(), [](const auto& source) {
                        return source.property == UI_PROPERTY_ITEMS_SOURCE;
                    })));
            if ((!text && !value && !choice) || binding.source != Binding::Context || part.editing_input) return false;
            ++inputs;
            // Keep an explicit draft until commit or cancellation. Other
            // editors defer writeback so Escape can discard their changes.
            if (binding.trigger != UI_UPDATE_EXPLICIT) binding.trigger = UI_UPDATE_LOST_FOCUS;
            part.editing_input = true;
        }
        for (auto& child : part.children) if (!self(self, child)) return false;
        return true;
    };
    return prepare(prepare,root) && inputs != 0;
}

bool parse_conversion(std::string_view encoded, Conversion& conversion)
{
    while (!encoded.empty()) {
        auto end = encoded.find(' ');
        auto part = encoded.substr(0,end);
        if (!binding_path(part)) return false;
        if (conversion.converter.empty()) conversion.converter = part;
        else conversion.inputs.emplace_back(part);
        if (end==encoded.npos) break;
        encoded.remove_prefix(end+1);
    }
    return !conversion.inputs.empty();
}
std::string conversion_path(std::string_view encoded)
{
    uint64_t hash = 14695981039346656037ull;
    for (unsigned char c : encoded) hash = (hash ^ c) * 1099511628211ull;
    return "_FleckConvert_" + std::to_string(hash);
}
std::string priority_path(ui_node_kind kind, ui_property target, std::string_view encoded)
{
    return "_Priority_"+std::to_string(kind)+"_"+std::to_string(target)+conversion_path(encoded);
}
// The separators cannot occur in XML literals. Each child contains a mode,
// trigger, path, optional converter name and the ordinary binding presentation.
bool parse_priority(std::string_view encoded,std::vector<Binding>& inputs)
{
    while (!encoded.empty()) {
        auto end=encoded.find('\x1e');
        auto item=encoded.substr(0,end);
        if (item.size()<5 || item[0]<'0' || item[0]>'0'+UI_BIND_DEFAULT ||
            item[1]<'0' || item[1]>'0'+UI_UPDATE_EXPLICIT || inputs.size()>=128) return false;
        auto split=item.find('\x1d',2);
        if (split==item.npos) return false;
        auto format=item.find('\x1d',split+1);
        if (format==item.npos) return false;
        auto& child=inputs.emplace_back();
        child.mode=ui_binding_mode(item[0]-'0');
        child.trigger=ui_update_source_trigger(item[1]-'0');
        child.path=item.substr(2,split-2);
        child.target=item.substr(split+1,format-split-1);
        child.format=item.substr(format+1);
        if (!binding_path(child.path) || (!child.target.empty() && !binding_path(child.target))) return false;
        if (end==encoded.npos) break;
        encoded.remove_prefix(end+1);
    }
    return !inputs.empty();
}
namespace {
struct Failure {
    std::size_t offset;
    ui_fleck_error code;
    const char* message;
};

// Boolean controls store Value as 0/1, whether set inline or by a style.
std::string_view value_literal(ui_node_kind kind, std::string_view text)
{
    if (devtools::boolean_target(kind) || implementation_kind(kind) == UI_TREE_ITEM) {
        if (devtools::three_values(kind) && text == "null") return "2";
        if (text == "true") return "1";
        if (text == "false") return "0";
    }
    return text;
}

bool space(char c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

bool letter(char c)
{
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_';
}

bool name_char(char c)
{
    return letter(c) || (c >= '0' && c <= '9') || c == '-' || c == '.' || c == ':';
}

struct Attribute {
    std::string_view name;
    std::string value;
    std::size_t offset;
    size_t length = 0, value_offset = 0, value_length = 0;
};

Binding parse_binding(const Attribute& attribute, ui_property property, Element* owner=nullptr)
{
    auto reject = [&]() -> void { throw Failure{attribute.offset, UI_FLECK_VALUE, "Invalid Binding expression or option"}; };
    std::string expression = attribute.value;
    if (expression=="{Binding}") expression="{Binding .}";
    if (expression.starts_with("{TemplateBinding ") && expression.back() == '}') {
        expression = "{Binding " + expression.substr(17, expression.size() - 18) + ", RelativeSource=TemplatedParent, Mode=OneWay}";
    }
    std::string_view input = expression;
    if (!input.starts_with("{Binding") || input.size() < 10 || input.back() != '}' || !space(input[8])) { reject(); }
    input = input.substr(9, input.size() - 10);
    const auto trim = [](std::string_view s) {
        while (!s.empty() && space(s.front())) { s.remove_prefix(1); }
        while (!s.empty() && space(s.back())) { s.remove_suffix(1); }
        return s;
    };
    Binding result;
    std::string converter;
    std::string element_name, ancestor_type;
    std::string replacements;
    result.property = property;
    unsigned seen = 0;
    while (!input.empty()) {
        char quote = 0;
        bool escape = false;
        size_t end = 0;
        for (; end < input.size(); ++end) {
            const char c = input[end];
            if (escape) { escape = false; continue; }
            if (c == '\\') { escape = true; continue; }
            if (quote) { if (c == quote) { quote = 0; } }
            else if (c == '\'' || c == '"') { quote = c; }
            else if (c == ',') { break; }
        }
        if (quote || escape) { reject(); }
        auto part = trim(input.substr(0, end));
        const auto equal = part.find('=');
        auto key = equal == part.npos ? std::string_view("Path") : trim(part.substr(0, equal));
        auto raw = trim(equal == part.npos ? part : part.substr(equal + 1));
        if (raw.empty()) { reject(); }
        if (raw.front() == '\'' || raw.front() == '"') {
            if (raw.size() < 2 || raw.back() != raw.front()) { reject(); }
            raw = raw.substr(1, raw.size() - 2);
        }
        std::string value;
        for (size_t i = 0; i < raw.size(); ++i) {
            if (raw[i] == '\\') { if (++i == raw.size()) { reject(); } }
            value += raw[i];
        }
        unsigned flag = 0;
        if (key == "Path") { flag = 1; result.path = value; }
        else if (key == "Mode") {
            flag = 2;
            if (value == "Default") { result.mode = UI_BIND_DEFAULT; }
            else if (value == "OneWay") { result.mode = UI_BIND_ONE_WAY; }
            else if (value == "OneTime") { result.mode = UI_BIND_ONE_TIME; }
            else if (value == "TwoWay") { result.mode = UI_BIND_TWO_WAY; }
            else if (value == "OneWayToSource") { result.mode = UI_BIND_ONE_WAY_TO_SOURCE; }
            else { reject(); }
        } else if (key == "UpdateSourceTrigger") {
            flag = 4;
            if (value == "PropertyChanged") { result.trigger = UI_UPDATE_PROPERTY_CHANGED; }
            else if (value == "LostFocus") { result.trigger = UI_UPDATE_LOST_FOCUS; }
            else if (value == "Explicit") { result.trigger = UI_UPDATE_EXPLICIT; }
            else { reject(); }
        } else if (key == "RelativeSource") {
            flag = 16;
            if (value == "Self") { result.source = Binding::Self; }
            else if (value == "TemplatedParent") { result.source = Binding::TemplatedParent; }
            else if (value == "FindAncestor") { result.source = Binding::Ancestor; }
            else { reject(); }
        } else if (key=="ElementName" && owner && valid_binding_name(value)) {
            flag=64; element_name=value;
        } else if (key=="AncestorType" && owner && valid_binding_name(value)) {
            flag=128; ancestor_type=value;
        } else if (key == "Converter" && owner && binding_path(value)) { flag = 32; converter = value; }
        else if (key == "StringFormat") { flag = 8; result.format = value; }
        else if (key=="BindingGroupName" && binding_path(value) && value.find_first_of(".[/")==value.npos) {
            flag=1024;
            replacements+="\x1fG"+value;
        }
        else if (key == "FallbackValue" || key == "TargetNullValue") {
            flag = key=="FallbackValue" ? 256 : 512;
            replacements+='\x1f';
            replacements+=flag==256 ? 'F' : 'N';
            replacements+=value;
        }
        else { reject(); }
        if (seen & flag) { reject(); }
        seen |= flag;
        if (end == input.size()) { input = {}; }
        else { input.remove_prefix(end + 1); if (trim(input).empty()) { reject(); } }
    }
    if ((seen&4) && result.trigger==UI_UPDATE_PROPERTY_CHANGED) replacements+="\x1fT";
    result.format+=replacements;
    if (!binding_path(result.path)) { reject(); }
    if (!element_name.empty()) {
        if (seen & 16) reject();
        result.source=Binding::NamedElement;
    }
    if ((result.source==Binding::Ancestor)!=!ancestor_type.empty()) reject();
    if (result.source==Binding::Ancestor || result.source==Binding::NamedElement) {
        if (!owner) reject();
        owner->properties[".BindingSource."+std::to_string(property)] = element_name.empty() ? ancestor_type : element_name;
    }
    if (!converter.empty()) {
        if (result.source!=Binding::Context) reject();
        auto encoded=converter+" "+result.path;
        result.path=conversion_path(encoded);
        owner->properties[".Conversion."+result.path]=std::move(encoded);
        if (result.mode==UI_BIND_DEFAULT) result.mode=UI_BIND_ONE_WAY;
    }
    return result;
}

class Parser {
public:
    explicit Parser(std::string_view input) : input_(input), source_index_(input) {}

    std::string_view document_root()
    {
        if (take("\xef\xbb\xbf")) {
            // The UTF-8 BOM is optional.
        }
        if (take("<?xml")) {
            if (offset_ == input_.size() || !space(input_[offset_])) {
                fail(UI_FLECK_SYNTAX, "Invalid XML declaration");
            }
            const auto declaration = attributes();
            if (declaration.empty() || declaration.front().name != "version" ||
                declaration.front().value != "1.0") {
                fail(UI_FLECK_VALUE, "Expected XML version 1.0");
            }
            for (std::size_t i = 1; i < declaration.size(); ++i) {
                const auto& a = declaration[i];
                if (a.name != "encoding" || (a.value != "UTF-8" && a.value != "utf-8")) {
                    throw Failure{a.offset, UI_FLECK_VALUE, "Fleck requires UTF-8"};
                }
            }
            expect("?>");
        }
        trivia();
        open_tag();
        return name();
    }
    const DictionarySources* dictionaries = nullptr;
    std::string_view source;
    size_t* imported_bytes = nullptr;
    const Parser* importer = nullptr;

    bool collect_bindings = false;
    Element* resource_owner = nullptr;

    std::string model_name(std::string_view raw, size_t offset) const
    {
        std::string resolved;
        const auto colon = raw.find(':');
        if (colon == raw.npos) {
            resolved = std::string(raw);
        } else {
            const auto prefix = raw.substr(0, colon);
            const auto local = raw.substr(colon + 1);
            const auto ns = namespaces_.find(std::string(prefix));
            if (!valid_binding_name(prefix) || prefix.find_first_of(".:") != prefix.npos ||
                ns == namespaces_.end() || local.find_first_of(".:") != local.npos) {
                throw Failure{offset, UI_FLECK_VALUE, "Invalid or undeclared Model prefix"};
            }
            std::string_view value = ns->second;
            const bool cpp = value.starts_with("cpp-namespace:");
            if (!cpp && !value.starts_with("clr-namespace:")) {
                throw Failure{offset, UI_FLECK_VALUE, "Expected cpp-namespace: or clr-namespace:"};
            }
            value.remove_prefix(14);
            resolved = std::string(value) + (cpp ? "::" : ".") + std::string(local);
        }
        if (!valid_model_name(resolved)) {
            throw Failure{offset, UI_FLECK_VALUE, "Invalid model name"};
        }
        return resolved;
    }

    // A template is parsed here and later serialized as an independent Window.
    // Keep its own xmlns declarations active through both operations only.
    struct TemplateDeclaration {
        using Namespaces = std::map<std::string,std::string>;
        Namespaces& current;
        std::optional<Namespaces> previous;
        std::string model;
        TemplateDeclaration(Parser& parser, std::vector<Attribute>& attrs) : current(parser.namespaces_)
        {
            std::erase_if(attrs,[&](const auto& a) {
                if (a.name != "xmlns" && !a.name.starts_with("xmlns:")) return false;
                if (!previous) previous = current;
                current[a.name == "xmlns" ? "" : std::string(a.name.substr(6))] = a.value;
                return true;
            });
            auto it = std::find_if(attrs.begin(),attrs.end(),[](const auto& a){return a.name == "Model";});
            if (it != attrs.end()) {
                model = parser.model_name(it->value,it->value_offset);
                attrs.erase(it);
            }
        }
        ~TemplateDeclaration() { if (previous) current = std::move(*previous); }
    };

    void path(Element& owner, const Attribute& attr, const std::string& value, bool item = true, bool writable = false)
    {
        if (collect_bindings) owner.binding_scope().paths.push_back(
            {value,item,writable,source_index_.span(attr.value_offset,attr.value_length)});
    }

    Page document()
    {
        Page page;
        const auto root_tag = document_root();
        if (root_tag == "ResourceDictionary") {
            page.document_kind = root_tag;
            std::map<std::string,std::string> declared;
            declared_literals_ = &declared;
            resource_owner = &page.root;
            dictionary_document(1);
            return page;
        }
        if (root_tag != "Window" && root_tag != "UserControl" && root_tag != "ControlTemplate") {
            fail(UI_FLECK_ELEMENT, "Expected Window, UserControl or ControlTemplate root");
        }
        page.document_kind = root_tag;
        std::string target, window_corner_mode;
        bool has_namespace = false;
        for (const auto& a : attributes()) {
            if (a.name == "xmlns") {
                if (a.value != "urn:sunfleck:v1") {
                    throw Failure{a.offset, UI_FLECK_VALUE, "Unsupported Fleck namespace"};
                }
                has_namespace = true;
                namespaces_[""] = a.value;
            } else if (a.name.starts_with("xmlns:")) {
                namespaces_[std::string(a.name.substr(6))] = a.value;
            } else if (root_tag != "Window" && a.name == "Class") {
                if (!binding_path(a.value)) { fail(UI_FLECK_VALUE, "Invalid component Class"); }
                page.class_name = a.value;
            } else if (root_tag != "Window" && a.name == "Namespace") {
                page.type_namespace = a.value;
            } else if (root_tag == "ControlTemplate" && a.name == "TargetType") {
                target = a.value;
            } else if (a.name == "Model") {
                page.model_text = a.value;
                page.model_offset = a.value_offset;
            } else if (root_tag == "Window" && a.name == "CornerMode") {
                ui_corner_mode mode;
                if (!corners::parse(a.value, mode)) throw Failure{a.offset, UI_FLECK_VALUE, "Invalid Window CornerMode"};
                window_corner_mode = a.value;
            } else if (a.name == "Title") {
                page.title = a.value;
            } else if (a.name == "Width") {
                page.width = number(a, schema::window_attributes);
            } else if (a.name == "Height") {
                page.height = number(a, schema::window_attributes);
            } else {
                throw Failure{a.offset, UI_FLECK_ATTRIBUTE, "Unknown Window attribute"};
            }
        }
        if (page.model_offset) page.model = model_name(page.model_text, page.model_offset);
        if (!resource_limits::dimensions(page.width, page.height)) fail(UI_FLECK_LIMIT, "Window exceeds pixel budget");
        if (!has_namespace) {
            fail(UI_FLECK_ATTRIBUTE, "Window requires xmlns");
        }
        expect(">");
        trivia();
        if (root_tag != "Window" && (page.class_name.empty() || page.type_namespace.empty())) {
            fail(UI_FLECK_ATTRIBUTE, "Component requires Class and Namespace");
        }
        if (root_tag == "ControlTemplate") {
            auto qualified = qualify(target);
            page.target_namespace = qualified.first; page.target_name = qualified.second;
            items_control_template_ = page.target_namespace == "urn:sunfleck:v1" &&
                (page.target_name == "ItemsControl" || page.target_name == "ComboBox" ||
                 page.target_name == "TreeView" || page.target_name == "DataGrid");
        }
        std::map<std::string,std::string> page_literals;
        Element page_resources;
        resources_property(root_tag,page_literals,page_resources);
        page.root = element(2);
        if (page_resources.scope) {
            auto& target = page.root.binding_scope().templates;
            for (auto& item : page_resources.scope->templates) target.push_back(std::move(item));
        }
        if (items_control_template_ && !found_items_presenter_)
            fail(UI_FLECK_ELEMENT,"Collection template requires exactly one ItemsPresenter");
        if (!window_corner_mode.empty()) page.root.properties[".WindowCornerMode"] = window_corner_mode;
        for (const auto& [key,value] : page_literals) page.root.properties.try_emplace(key.starts_with(".ItemType.") ? key : ".Resource."+key,value);
        if (is_inline(page.root.kind)) fail(UI_FLECK_ELEMENT,"Run and Span require a TextBlock or Span parent");
        trivia();
        close_tag(root_tag);
        trivia();
        if (offset_ != input_.size()) {
            fail(UI_FLECK_SYNTAX, "Unexpected data after Window");
        }
        return page;
    }

    docking::Theme theme_document()
    {
        docking::Theme theme;
        if (take("\xef\xbb\xbf")) { }
        if (take("<?xml")) {
            if (offset_ == input_.size() || !space(input_[offset_])) { fail(UI_FLECK_SYNTAX, "Invalid XML declaration"); }
            const auto declaration = attributes();
            if (declaration.empty() || declaration.front().name != "version" || declaration.front().value != "1.0") { fail(UI_FLECK_VALUE, "Expected XML version 1.0"); }
            for (size_t i = 1; i < declaration.size(); ++i) {
                if (declaration[i].name != "encoding" || (declaration[i].value != "UTF-8" && declaration[i].value != "utf-8")) { fail(UI_FLECK_VALUE, "Fleck requires UTF-8"); }
            }
            expect("?>");
        }
        trivia(); open_tag();
        if (name() != "Theme") { fail(UI_FLECK_ELEMENT, "Expected Theme root"); }
        ui_builtin_theme base = UI_BUILTIN_SUNFLECK_LITE;
        bool dark = false, compact = false;
        for (const auto& a : attributes()) {
            if (a.name == "Version") {
                if (a.value != "1") { throw Failure{a.offset, UI_FLECK_VALUE, "Unsupported theme version"}; }
            } else if (a.name == "Base") {
                const auto& bases = schema::bases;
                const auto found = std::find(std::begin(bases), std::end(bases), a.value);
                if (found == std::end(bases)) { throw Failure{a.offset, UI_FLECK_VALUE, "Unknown base theme"}; }
                base = static_cast<ui_builtin_theme>(found - std::begin(bases));
            } else if (a.name == "Dark" || a.name == "Compact") {
                if (a.value != "true" && a.value != "false") { throw Failure{a.offset, UI_FLECK_VALUE, "Expected true or false"}; }
                (a.name == "Dark" ? dark : compact) = a.value == "true";
            } else if (a.name == "Skin") {
                if (!valid_binding_name(a.value)) { throw Failure{a.offset, UI_FLECK_VALUE, "Invalid skin name"}; } theme.skin = a.value;
            } else if (a.name != "xmlns" || a.value != "urn:sunfleck:v1") { throw Failure{a.offset, UI_FLECK_ATTRIBUTE, "Unknown Theme attribute"}; }
        }
        theme.palette = builtin_palette(base, dark, compact); theme.shape = builtin_themes[base].shape;
        if (take("/>")) { trivia(); if (offset_ != input_.size()) { fail(UI_FLECK_SYNTAX, "Trailing theme data"); } return theme; }
        expect(">"); trivia();
        std::set<std::string> resources;
        while (!input_.substr(offset_).starts_with("</")) {
            if (++nodes_ > resource_limits::expanded_items) { fail(UI_FLECK_LIMIT, "Too many theme resources"); }
            open_tag(); const auto tag = name();
            if (tag == "Resource") {
                std::string key, value;
                for (const auto& a : attributes()) {
                    if (a.name == "Key") { key = a.value; }
                    else if (a.name == "Value") { value = a.value; }
                    else { throw Failure{a.offset, UI_FLECK_ATTRIBUTE, "Unknown Resource attribute"}; }
                }
                if (key.empty() || value.empty() || !resources.insert(key).second) { fail(UI_FLECK_VALUE, "Resource requires unique Key and Value"); }
                if (key == "corner_mode" || key == "popup.child_corner_mode" || key == "card.child_corner_mode") {
                    auto& mode = key == "corner_mode" ? theme.shape.corner_mode :
                        key == "popup.child_corner_mode" ? theme.shape.popup_child_mode : theme.shape.card_child_mode;
                    if (!corners::parse(value, mode)) fail(UI_FLECK_VALUE, "Invalid corner mode");
                } else if (const auto status = std::find(std::begin(status_color_keys), std::end(status_color_keys), key);
                           status != std::end(status_color_keys) || key.starts_with("dock.") || key.starts_with("custom.")) {
                    if (value.size() == 7 && value.front() == '#') {
                        uint32_t rgb = 0; const auto parsed = std::from_chars(value.data() + 1, value.data() + value.size(), rgb, 16);
                        if (parsed.ec != std::errc{} || parsed.ptr != value.data() + value.size()) { fail(UI_FLECK_VALUE, "Invalid theme color"); }
                        if (status != std::end(status_color_keys)) {
                            theme.shape.status_colors[status - std::begin(status_color_keys)] = rgb;
                        }
                        theme.colors[key] = rgb;
                    } else {
                        if (status != std::end(status_color_keys)) fail(UI_FLECK_VALUE, "Invalid status color");
                        const auto* metric = schema::find(schema::dock_metrics, key);
                        if (!metric) { fail(UI_FLECK_VALUE, "Unknown Dock metric"); }
                        const Attribute number_attribute{"Value", value, offset_};
                        theme.metrics[key] = number(number_attribute, metric->minimum, metric->maximum);
                    }
                } else if (const auto* metric = schema::find(schema::shape_metrics, key)) {
                    const Attribute number_attribute{"Value", value, offset_}; const int radius = number(number_attribute, metric->minimum, metric->maximum);
                    if (key == "button_radius") { theme.shape.button_radius = radius; }
                    else if (key == "input_radius") { theme.shape.input_radius = radius; }
                    else if (key == "card_radius") { theme.shape.card_radius = radius; }
                    else { theme.shape.popup_radius = radius; }
                } else if (ui_theme_apply_overrides(&theme.palette, (key + '=' + value).c_str()) != UI_OK) { fail(UI_FLECK_VALUE, "Invalid theme resource"); }
                expect("/>");
            } else if (tag == "DockTemplate") {
                ui_dock_part part = UI_DOCK_PART_COUNT; unsigned state = 0;
                for (const auto& a : attributes()) {
                    if (a.name == "Part") {
                        const auto& names = schema::parts;
                        const auto found = std::find(std::begin(names), std::end(names), a.value);
                        if (found == std::end(names)) { throw Failure{a.offset, UI_FLECK_VALUE, "Unknown Dock template part"}; }
                        part = static_cast<ui_dock_part>(found - std::begin(names));
                    } else if (a.name == "State") {
                        size_t start = 0;
                        while (start < a.value.size()) {
                            const auto end = a.value.find('|', start); const auto name = a.value.substr(start, end == std::string::npos ? end : end - start);
                            const auto found = std::find(std::begin(schema::states), std::end(schema::states), name);
                            if (found == std::end(schema::states)) { throw Failure{a.offset, UI_FLECK_VALUE, "Unknown template state"}; }
                            state |= schema::state_flags[found - std::begin(schema::states)];
                            if (end == std::string::npos) { break; } start = end + 1;
                        }
                    } else { throw Failure{a.offset, UI_FLECK_ATTRIBUTE, "Unknown DockTemplate attribute"}; }
                }
                if (part == UI_DOCK_PART_COUNT) { fail(UI_FLECK_ATTRIBUTE, "DockTemplate requires Part"); }
                expect(">"); trivia(); auto element = template_element(0); trivia(); close_tag("DockTemplate");
                if (!theme.templates.emplace(std::pair{part, state}, std::move(element)).second) { fail(UI_FLECK_VALUE, "Duplicate Dock template"); }
            } else { fail(UI_FLECK_ELEMENT, "Unknown theme element"); }
            trivia();
        }
        close_tag("Theme"); trivia(); if (offset_ != input_.size()) { fail(UI_FLECK_SYNTAX, "Trailing theme data"); }
        const auto validate = [&](const auto& self, const docking::TemplateElement& node) -> void {
            for (const auto* resource : {&node.background, &node.foreground}) {
                if (resource->empty() || *resource == "{Background}" || *resource == "{Foreground}" || *resource == "{Border}") { continue; }
                if (resource->front() == '#') {
                    unsigned value = 0;
                    const auto parsed = std::from_chars(resource->data() + 1, resource->data() + resource->size(), value, 16);
                    if (resource->size() != 7 || parsed.ec != std::errc{} || parsed.ptr != resource->data() + resource->size()) { fail(UI_FLECK_VALUE, "Invalid template color"); }
                    continue;
                }
                const auto& colors = schema::colors;
                if (!theme.colors.contains(*resource) && std::find(std::begin(colors), std::end(colors), *resource) == std::end(colors)) { fail(UI_FLECK_VALUE, "Template references an unknown resource"); }
            }
            for (const auto& child : node.children) { self(self, child); }
        };
        for (const auto& [key, element] : theme.templates) { (void)key; validate(validate, element); }
        return theme;
    }

    void drawing_fragment(drawing::Brush* brush,ui_effect_desc* effect) {
        drawing_object(brush,effect);
        trivia();
        if (offset_!=input_.size()) fail(UI_FLECK_SYNTAX,"Unexpected content after drawing object");
    }
    void storyboard_fragment(ui_node_kind kind,std::vector<animation::Track>& tracks) {
        storyboard_object(kind,tracks);
        trivia();
        if (offset_ != input_.size()) fail(UI_FLECK_SYNTAX,"Unexpected content after Storyboard");
    }
private:
    std::string_view input_;
    devtools::SourceIndex source_index_;
    std::size_t offset_ = 0;
    unsigned nodes_ = 0;
    std::map<std::string, std::string> namespaces_;
    bool items_control_template_ = false;
    bool found_items_presenter_ = false;
    struct Style {
        std::string key, target_type, based_on;
        bool custom = false;
        std::pair<std::string,std::string> control_template;
        std::map<std::string,std::string> setters;
        struct Trigger {
            std::map<std::string,std::string> data;
            std::map<std::string,std::string> conditions;
            std::map<std::string,std::string> setters;
        };
        std::vector<Trigger> triggers;
    };
    std::map<std::string,Style> styles_;
    static std::string style_target(const std::pair<std::string,std::string>& name)
    {
        // Namespace aliases are local to the document (including merged dictionaries).
        return name.first == "urn:sunfleck:v1" ? name.second : "{" + name.first + "}" + name.second;
    }
    std::pair<std::string, std::string> qualify(std::string_view name) {
        const auto colon = name.find(':');
        if (name.empty() || colon == 0 || colon + 1 == name.size()) { fail(UI_FLECK_VALUE, "Expected a namespace-qualified type"); }
        const auto found = namespaces_.find(colon == name.npos ? std::string() : std::string(name.substr(0, colon)));
        if (found == namespaces_.end()) { fail(UI_FLECK_VALUE, "Unknown component namespace prefix"); }
        return {found->second, std::string(colon == name.npos ? name : name.substr(colon + 1))};
    }

    [[noreturn]] void fail(ui_fleck_error code, const char* message) const
    {
        throw Failure{offset_, code, message};
    }

    bool take(std::string_view token)
    {
        if (!input_.substr(offset_).starts_with(token)) {
            return false;
        }
        offset_ += token.size();
        return true;
    }

    void expect(std::string_view token)
    {
        if (!take(token)) {
            fail(UI_FLECK_SYNTAX, "Unexpected XML token");
        }
    }

    void whitespace()
    {
        while (offset_ < input_.size() && space(input_[offset_])) {
            ++offset_;
        }
    }

    void trivia()
    {
        for (;;) {
            whitespace();
            if (!take("<!--")) {
                break;
            }
            const auto end = input_.find("--", offset_);
            if (end == std::string_view::npos || !input_.substr(end).starts_with("-->")) {
                fail(UI_FLECK_SYNTAX, "Invalid XML comment");
            }
            offset_ = end + 3;
        }
    }

    void open_tag()
    {
        if (input_.substr(offset_).starts_with("<!") || input_.substr(offset_).starts_with("<?")) {
            fail(UI_FLECK_FORBIDDEN, "DTD, declarations and processing instructions are forbidden here");
        }
        expect("<");
    }

    std::string_view name()
    {
        const auto start = offset_;
        if (offset_ == input_.size() || !letter(input_[offset_])) {
            fail(UI_FLECK_SYNTAX, "Expected XML name");
        }
        while (offset_ < input_.size() && name_char(input_[offset_])) {
            ++offset_;
        }
        return input_.substr(start, offset_ - start);
    }

    std::string quoted()
    {
        if (offset_ == input_.size() || (input_[offset_] != '"' && input_[offset_] != '\'')) {
            fail(UI_FLECK_SYNTAX, "Expected quoted attribute");
        }
        const char quote = input_[offset_++];
        std::string result;
        while (offset_ < input_.size() && input_[offset_] != quote) {
            const char c = input_[offset_++];
            if (c == '<') {
                fail(UI_FLECK_SYNTAX, "Unescaped less-than in attribute");
            }
            if (c != '&') {
                if (c == '\r' && offset_ < input_.size() && input_[offset_] == '\n') {
                    ++offset_;
                }
                result.push_back(space(c) ? ' ' : c);
                continue;
            }
            const auto end = input_.find(';', offset_);
            if (end == std::string_view::npos || end - offset_ > 12) {
                fail(UI_FLECK_SYNTAX, "Invalid character reference");
            }
            const auto ref = input_.substr(offset_, end - offset_);
            if (ref == "amp") {
                result.push_back('&');
            } else if (ref == "lt") {
                result.push_back('<');
            } else if (ref == "gt") {
                result.push_back('>');
            } else if (ref == "quot") {
                result.push_back('"');
            } else if (ref == "apos") {
                result.push_back('\'');
            } else if (ref.starts_with("#")) {
                const bool hex = ref.starts_with("#x");
                const auto digits = ref.substr(hex ? 2 : 1);
                unsigned scalar = 0;
                const auto parsed = std::from_chars(digits.data(), digits.data() + digits.size(),
                                                    scalar, hex ? 16 : 10);
                if (parsed.ec != std::errc{} || parsed.ptr != digits.data() + digits.size() ||
                    !xml_scalar(scalar)) {
                    fail(UI_FLECK_SYNTAX, "Invalid XML character reference");
                }
                append_scalar(result, scalar);
            } else {
                fail(UI_FLECK_FORBIDDEN, "Only predefined and numeric references are allowed");
            }
            offset_ = end + 1;
        }
        if (offset_ == input_.size()) {
            fail(UI_FLECK_SYNTAX, "Unclosed attribute");
        }
        ++offset_;
        return result;
    }

    static bool xml_scalar(unsigned value)
    {
        return value == 9 || value == 10 || value == 13 ||
            (value >= 32 && value <= 0xd7ff) ||
            (value >= 0xe000 && value <= 0xfffd) ||
            (value >= 0x10000 && value <= 0x10ffff);
    }

    static void append_scalar(std::string& out, unsigned value)
    {
        if (value < 0x80) {
            out.push_back(static_cast<char>(value));
            return;
        }
        const int count = value < 0x800 ? 1 : value < 0x10000 ? 2 : 3;
        constexpr unsigned prefixes[] = {0, 0xc0, 0xe0, 0xf0};
        out.push_back(static_cast<char>(prefixes[count] | (value >> (6 * count))));
        for (int i = count - 1; i >= 0; --i) {
            out.push_back(static_cast<char>(0x80 | ((value >> (6 * i)) & 0x3f)));
        }
    }

    std::vector<Attribute> attributes()
    {
        std::vector<Attribute> values;
        std::set<std::string_view> keys;
        for (;;) {
            const auto previous = offset_;
            whitespace();
            if (offset_ == input_.size() || !letter(input_[offset_])) {
                return values;
            }
            if (offset_ == previous) {
                fail(UI_FLECK_SYNTAX, "Expected whitespace before attribute");
            }
            const auto start = offset_;
            const auto key = name();
            if (!keys.insert(key).second) {
                throw Failure{start, UI_FLECK_ATTRIBUTE, "Duplicate attribute"};
            }
            if (values.size() == resource_limits::attributes) {
                fail(UI_FLECK_LIMIT, "Too many attributes");
            }
            whitespace();
            expect("=");
            whitespace();
            const auto value_start = offset_ + 1;
            auto value = quoted();
            values.push_back({key, std::move(value), start, offset_ - start, value_start, offset_ - value_start - 1});
        }
    }

    static int number(const Attribute& a, int low, int high)
    {
        int value = 0;
        const auto* end = a.value.data() + a.value.size();
        const auto parsed = std::from_chars(a.value.data(), end, value);
        if (parsed.ec != std::errc{} || parsed.ptr != end || value < low || value > high) {
            throw Failure{a.offset, UI_FLECK_VALUE, "Integer attribute outside allowed range"};
        }
        return value;
    }

    static int number(const Attribute& a, std::span<const schema::Attribute> rules)
    {
        const auto* rule = schema::find(rules, a.name);
        if (!rule || rule->minimum < 0) { throw Failure{a.offset, UI_FLECK_ATTRIBUTE, "Unknown integer attribute"}; }
        return number(a, rule->minimum, rule->maximum);
    }

    void close_tag(std::string_view expected)
    {
        expect("</");
        if (name() != expected) {
            fail(UI_FLECK_SYNTAX, "Mismatched closing tag");
        }
        whitespace();
        expect(">");
    }

    docking::TemplateElement template_element(unsigned depth)
    {
        if (depth > 16 || ++nodes_ > resource_limits::expanded_items) { fail(UI_FLECK_LIMIT, "Theme template limit exceeded"); }
        open_tag(); const auto tag = name(); docking::TemplateElement node;
        const auto found = std::find(std::begin(schema::template_names), std::end(schema::template_names), tag);
        if (found == std::end(schema::template_names)) { fail(UI_FLECK_ELEMENT, "Unknown template element"); }
        static_assert(docking::TemplateElement::Stack + 1 == std::size(schema::template_names));
        node.kind = static_cast<docking::TemplateElement::Kind>(found - std::begin(schema::template_names));
        for (const auto& a : attributes()) {
            if (a.name == "Background") { node.background = a.value; }
            else if (a.name == "Foreground") { node.foreground = a.value; }
            else if (a.name == "Text") { node.text = a.value; }
            else if (a.name == "Role") {
                if (std::find(std::begin(schema::roles), std::end(schema::roles), a.value) == std::end(schema::roles)) { throw Failure{a.offset, UI_FLECK_VALUE, "Unknown Dock template role"}; }
                node.role = a.value;
            } else if (a.name == "Orientation") {
                if (std::find(std::begin(schema::orientations), std::end(schema::orientations), a.value) == std::end(schema::orientations)) { throw Failure{a.offset, UI_FLECK_VALUE, "Invalid template orientation"}; }
                node.horizontal = a.value == "Horizontal";
            } else if (a.name == "Radius") { node.radius = number(a, schema::template_attributes); }
            else if (a.name == "Thickness") { node.thickness = number(a, schema::template_attributes); }
            else if (a.name == "Width") { node.width = number(a, schema::template_attributes); }
            else if (a.name == "Height") { node.height = number(a, schema::template_attributes); }
            else if (a.name == "Padding") { node.padding = number(a, schema::template_attributes); }
            else { throw Failure{a.offset, UI_FLECK_ATTRIBUTE, "Unknown template attribute"}; }
        }
        if (node.kind == docking::TemplateElement::Button && node.role != "Close" && node.role != "Pin" && node.role != "Float" && node.role != "Menu") { fail(UI_FLECK_ATTRIBUTE, "Template Button requires Close, Pin, Float or Menu Role"); }
        if (take("/>")) { return node; }
        expect(">"); trivia();
        while (!input_.substr(offset_).starts_with("</")) { node.children.push_back(template_element(depth + 1)); trivia(); }
        close_tag(tag); return node;
    }

    void drawing_object(drawing::Brush* brush,ui_effect_desc* effect) {
        open_tag();
        const auto tag=name();
        const auto attrs=attributes();
        ui_brush_desc desc{};
        desc.end={1,1};
        desc.stretch=UI_STRETCH_FILL;
        std::vector<uint8_t> image;
        std::vector<ui_gradient_stop> stops;
        if (effect) {
            if (tag=="BlurEffect") *effect={UI_EFFECT_BLUR,5,{},{}};
            else if (tag=="DropShadowEffect") *effect={UI_EFFECT_DROP_SHADOW,5,{3,3},{0xff000000}};
            else fail(UI_FLECK_ELEMENT,"Expected BlurEffect or DropShadowEffect");
        } else if (tag=="SolidColorBrush") desc.kind=UI_BRUSH_SOLID;
        else if (tag=="LinearGradientBrush") desc.kind=UI_BRUSH_LINEAR;
        else if (tag=="RadialGradientBrush") { desc.kind=UI_BRUSH_RADIAL; desc.start=desc.end={.5,.5}; }
        else if (tag=="ImageBrush") desc.kind=UI_BRUSH_IMAGE;
        else fail(UI_FLECK_ELEMENT,"Unknown brush type");
        const auto scalar=[](const Attribute& a) {
            double value;
            if (!numeric_literal::real_literal(a.value,value)) throw Failure{a.offset,UI_FLECK_VALUE,"Expected finite number"};
            return value;
        };
        const auto color=[](const Attribute& a) {
            BindingValue value;
            if (binding_parse_value(a.value,UI_VALUE_COLOR,value)!=UI_OK) throw Failure{a.offset,UI_FLECK_VALUE,"Expected color"};
            return ui_color{uint32_t(value.value.integer)};
        };
        const auto point=[](const Attribute& a) {
            BindingValue value;
            if (binding_parse_value(a.value,UI_VALUE_POINT,value)!=UI_OK) throw Failure{a.offset,UI_FLECK_VALUE,"Expected point"};
            return ui_point{value.geometry[0],value.geometry[1]};
        };
        for (const auto& a:attrs) {
            if (effect && a.name=="Radius") effect->radius=scalar(a);
            else if (tag=="DropShadowEffect" && a.name=="Offset") effect->offset=point(a);
            else if (tag=="DropShadowEffect" && a.name=="Color") effect->color=color(a);
            else if (tag=="SolidColorBrush" && a.name=="Color") desc.color=color(a);
            else if (tag=="LinearGradientBrush" && a.name=="StartPoint") desc.start=point(a);
            else if (tag=="LinearGradientBrush" && a.name=="EndPoint") desc.end=point(a);
            else if (tag=="RadialGradientBrush" && a.name=="Center") desc.start=point(a);
            else if (tag=="RadialGradientBrush" && a.name=="RadiusX") desc.end.x=scalar(a);
            else if (tag=="RadialGradientBrush" && a.name=="RadiusY") desc.end.y=scalar(a);
            else if (tag=="ImageBrush" && a.name=="Width") desc.width=number(a,1,resource_limits::image_axis);
            else if (tag=="ImageBrush" && a.name=="Height") desc.height=number(a,1,resource_limits::image_axis);
            else if (tag=="ImageBrush" && a.name=="Stretch" && visual_layout::parse_stretch(a.value,desc.stretch)) {}
            else if (tag=="ImageBrush" && a.name=="Rgba") {
                if (a.value.size()%8) throw Failure{a.offset,UI_FLECK_VALUE,"Expected packed RGBA8 hex pixels"};
                for(size_t i=0;i<a.value.size();i+=2) {
                    unsigned byte;
                    const char* at=a.value.data()+i;
                    auto r=std::from_chars(at,at+2,byte,16);
                    if (r.ec!=std::errc{} || r.ptr!=at+2) throw Failure{a.offset,UI_FLECK_VALUE,"Invalid hex pixel"};
                    image.push_back(uint8_t(byte));
                }
            } else throw Failure{a.offset,UI_FLECK_ATTRIBUTE,"Invalid drawing object attribute"};
        }
        if (!take("/>")) {
            expect(">"); trivia();
            while (!input_.substr(offset_).starts_with("</")) {
                if (effect || (desc.kind!=UI_BRUSH_LINEAR && desc.kind!=UI_BRUSH_RADIAL))
                    fail(UI_FLECK_ELEMENT,"This drawing object accepts no children");
                open_tag();
                if (name()!="GradientStop") fail(UI_FLECK_ELEMENT,"Expected GradientStop");
                ui_gradient_stop stop{};
                const auto values=attributes();
                if(values.size()!=2 || stops.size()>=256) fail(UI_FLECK_VALUE,"GradientStop requires Offset and Color (256 stops maximum)");
                for (const auto& a:values) {
                    if (a.name=="Offset") stop.offset=scalar(a);
                    else if (a.name=="Color") stop.color=color(a);
                    else throw Failure{a.offset,UI_FLECK_ATTRIBUTE,"Unknown GradientStop attribute"};
                }
                if (!take("/>")) { expect(">"); trivia(); close_tag("GradientStop"); }
                stops.push_back(stop); trivia();
            }
            close_tag(tag);
        }
        if (effect) {
            if (!drawing::valid_effect(*effect)) fail(UI_FLECK_VALUE,"Invalid effect");
        } else {
            if (desc.kind==UI_BRUSH_IMAGE && image.size()!=size_t(desc.width)*desc.height*4)
                fail(UI_FLECK_VALUE,"ImageBrush pixel count differs from its dimensions");
            desc.rgba=image.data(); desc.stops=stops.data(); desc.stop_count=uint32_t(stops.size());
            auto result=drawing::Brush::copy(desc);
            if (!result) fail(UI_FLECK_VALUE,"Invalid brush");
            *brush=std::move(*result);
        }
    }

    std::string named_state_object(std::string_view tag) {
        open_tag();
        if (name() != tag) fail(UI_FLECK_ELEMENT,"Unexpected visual state element");
        const auto attrs = attributes();
        if (attrs.size() != 1 || attrs.front().name != "Name" || !valid_binding_name(attrs.front().value))
            fail(UI_FLECK_ATTRIBUTE,"Expected a visual state Name");
        return attrs.front().value;
    }

    void visual_state_groups(Element& node) {
        std::set<std::string> groups;
        whitespace(); expect(">"); trivia();
        while (!input_.substr(offset_).starts_with("</")) {
            auto group = named_state_object("VisualStateGroup");
            if (!groups.insert(group).second) fail(UI_FLECK_VALUE,"Duplicate VisualStateGroup");
            expect(">"); trivia();
            while (!input_.substr(offset_).starts_with("</")) {
                auto state = named_state_object("VisualState");
                std::string storyboard;
                if (!take("/>")) {
                    expect(">"); trivia();
                    if (!input_.substr(offset_).starts_with("</")) {
                        const auto begin = offset_;
                        std::vector<animation::Track> tracks;
                        storyboard_object(node.kind,tracks);
                        storyboard = input_.substr(begin,offset_-begin);
                        trivia();
                    }
                    close_tag("VisualState");
                }
                if (!node.properties.emplace(".State."+group+"/"+state,std::move(storyboard)).second)
                    fail(UI_FLECK_VALUE,"Duplicate VisualState");
                trivia();
            }
            close_tag("VisualStateGroup"); trivia();
        }
    }

    void storyboard_object(ui_node_kind kind,std::vector<animation::Track>& tracks) {
        open_tag();
        if (name() != "Storyboard") fail(UI_FLECK_ELEMENT,"Expected Storyboard");
        whitespace(); expect(">"); trivia();
        while (!input_.substr(offset_).starts_with("</")) {
            open_tag();
            if (name() != "Timeline") fail(UI_FLECK_ELEMENT,"Expected Timeline");
            animation::Track track;
            ui_property_descriptor descriptor{sizeof(descriptor),1};
            bool has_duration = false;
            for (const auto& a : attributes()) {
                if (a.name == "Property") {
                    if (!properties::find(a.value,track.property) ||
                        ui_property_describe(kind,track.property,&descriptor) != UI_OK ||
                        !(descriptor.flags & UI_PROPERTY_ANIMATABLE))
                        throw Failure{a.offset,UI_FLECK_VALUE,"Expected an animatable property of the owner"};
                } else if (a.name == "DurationMs") {
                    track.timeline.duration_ms = number(a,1,INT32_MAX);
                    has_duration = true;
                } else if (a.name == "DelayMs") track.timeline.delay_ms = number(a,0,INT32_MAX);
                else if (a.name == "RepeatCount") track.timeline.repeat = number(a,0,INT32_MAX);
                else if (a.name == "AutoReverse" || a.name == "HoldEnd") {
                    if (a.value != "true" && a.value != "false") throw Failure{a.offset,UI_FLECK_VALUE,"Expected boolean"};
                    (a.name == "HoldEnd" ? track.hold : track.timeline.auto_reverse) = a.value == "true";
                } else throw Failure{a.offset,UI_FLECK_ATTRIBUTE,"Unknown Timeline attribute"};
            }
            if (!descriptor.flags || !has_duration) fail(UI_FLECK_ATTRIBUTE,"Timeline requires Property and DurationMs");
            if (std::any_of(tracks.begin(),tracks.end(),[&](const auto& other){ return other.property == track.property; }))
                fail(UI_FLECK_VALUE,"Duplicate Storyboard target");
            expect(">"); trivia();
            auto& frames = track.timeline.frames;
            while (!input_.substr(offset_).starts_with("</")) {
                open_tag();
                if (name() != "KeyFrame") fail(UI_FLECK_ELEMENT,"Expected KeyFrame");
                animation::KeyFrame frame{};
                frame.position = -1;
                bool has_value = false;
                for (const auto& a : attributes()) {
                    if (a.name == "Position") {
                        if (!numeric_literal::real_literal(a.value,frame.position) || frame.position < 0 || frame.position > 1)
                            throw Failure{a.offset,UI_FLECK_VALUE,"Expected position between zero and one"};
                    } else if (a.name == "Value") {
                        if (binding_parse_value(a.value,descriptor.kind,frame.value) != UI_OK ||
                            (descriptor.kind == UI_VALUE_LENGTH && frame.value.value.integer != UI_LENGTH_PIXELS))
                            throw Failure{a.offset,UI_FLECK_VALUE,"Invalid key frame value"};
                        has_value = true;
                    } else if (a.name == "Easing") {
                        if (a.value == "EaseIn") frame.easing = animation::Easing::ease_in;
                        else if (a.value == "EaseOut") frame.easing = animation::Easing::ease_out;
                        else if (a.value == "EaseInOut") frame.easing = animation::Easing::ease_in_out;
                        else if (a.value != "Linear") throw Failure{a.offset,UI_FLECK_VALUE,"Unknown easing"};
                    } else throw Failure{a.offset,UI_FLECK_ATTRIBUTE,"Unknown KeyFrame attribute"};
                }
                if (!has_value || (frames.empty() ? frame.position != 0 : frame.position <= frames.back().position))
                    fail(UI_FLECK_VALUE,"Expected an ordered key frame with Position and Value");
                if (!take("/>")) { expect(">"); trivia(); close_tag("KeyFrame"); }
                frames.push_back(std::move(frame)); trivia();
            }
            if (frames.empty() || frames.back().position != 1) fail(UI_FLECK_VALUE,"Last key frame must be at one");
            close_tag("Timeline"); trivia(); tracks.push_back(std::move(track));
        }
        if (tracks.empty()) fail(UI_FLECK_ELEMENT,"Expected at least one Timeline");
        close_tag("Storyboard");
    }

    ui_matrix transform_object(unsigned depth)
    {
        if (depth > 64) fail(UI_FLECK_LIMIT,"Transform nesting too deep");
        open_tag();
        const auto tag = name();
        const auto attrs = attributes();
        auto matrix = affine::identity;
        if (tag == "TransformGroup") {
            if (!attrs.empty()) fail(UI_FLECK_ATTRIBUTE,"Unexpected TransformGroup attribute");
            if (take("/>")) return matrix;
            expect(">"); trivia();
            while (!input_.substr(offset_).starts_with("</")) {
                matrix = affine::compose(matrix,transform_object(depth+1));
                trivia();
            }
            close_tag(tag);
        } else {
            const bool translate = tag == "TranslateTransform", scale = tag == "ScaleTransform";
            const bool rotate = tag == "RotateTransform", skew = tag == "SkewTransform";
            if (!translate && !scale && !rotate && !skew && tag != "MatrixTransform")
                fail(UI_FLECK_ELEMENT,"Unknown transform object");
            double x=0,y=0,angle=0,center_x=0,center_y=0;
            constexpr double radians = 3.14159265358979323846 / 180;
            for (const auto& attr : attrs) {
                if (tag == "MatrixTransform" && attr.name == "Matrix") {
                    BindingValue parsed;
                    if (binding_parse_value(attr.value,UI_VALUE_MATRIX,parsed) != UI_OK)
                        throw Failure{attr.offset,UI_FLECK_VALUE,"Expected six matrix coefficients"};
                    const auto& v = parsed.geometry;
                    matrix = {v[0],v[1],v[2],v[3],v[4],v[5]};
                    continue;
                }
                double number;
                if (!numeric_literal::real_literal(attr.value,number))
                    throw Failure{attr.offset,UI_FLECK_VALUE,"Expected finite transform coefficient"};
                if (translate && attr.name == "X") matrix.offset_x = number;
                else if (translate && attr.name == "Y") matrix.offset_y = number;
                else if (scale && attr.name == "ScaleX") matrix.m11 = number;
                else if (scale && attr.name == "ScaleY") matrix.m22 = number;
                else if (rotate && attr.name == "Angle") angle = number*radians;
                else if (skew && attr.name == "AngleX") x = number*radians;
                else if (skew && attr.name == "AngleY") y = number*radians;
                else if ((scale || rotate || skew) && attr.name == "CenterX") center_x = number;
                else if ((scale || rotate || skew) && attr.name == "CenterY") center_y = number;
                else throw Failure{attr.offset,UI_FLECK_ATTRIBUTE,"Unknown transform attribute"};
            }
            if (rotate) matrix = {std::cos(angle),std::sin(angle),-std::sin(angle),std::cos(angle),0,0};
            if (skew) { matrix.m12 = std::tan(y); matrix.m21 = std::tan(x); }
            matrix = affine::around(matrix,center_x,center_y,1);
            if (!take("/>")) { expect(">"); trivia(); close_tag(tag); }
        }
        for (double v : {matrix.m11,matrix.m12,matrix.m21,matrix.m22,matrix.offset_x,matrix.offset_y})
            if (!std::isfinite(v)) fail(UI_FLECK_VALUE,"Transform exceeds finite matrix range");
        return matrix;
    }

    std::map<std::string,std::string> literals_;

    std::string static_literal(const Attribute& attribute) const
    {
        if (!attribute.value.starts_with("{StaticResource ")) return attribute.value;
        if (attribute.value.back() != '}') throw Failure{attribute.offset, UI_FLECK_VALUE, "Invalid StaticResource"};
        auto found = literals_.find(attribute.value.substr(16, attribute.value.size()-17));
        if (found == literals_.end()) throw Failure{attribute.offset, UI_FLECK_VALUE, "Unknown static value resource"};
        return found->second;
    }

    std::map<std::string,std::string>* declared_literals_ = nullptr;

    void resources_property(std::string_view root_tag, std::map<std::string,std::string>& declared, Element& owner)
    {
        trivia();
        const std::string resources_tag = std::string(root_tag) + ".Resources";
        if (input_.substr(offset_).starts_with(std::string("<") + resources_tag)) {
            auto* previous_owner = std::exchange(resource_owner, &owner);
            auto* previous_literals = declared_literals_;
            declared_literals_ = &declared;
            open_tag();
            if (std::string(name()) != resources_tag || !attributes().empty()) fail(UI_FLECK_ATTRIBUTE, "Resources does not accept attributes");
            if (!take("/>")) {
                expect(">"); trivia();
                if (take("<ResourceDictionary")) {
                    resource_dictionary(1);
                    trivia();
                } else resources_object();
                close_tag(resources_tag);
            }
            declared_literals_ = previous_literals;
            resource_owner = previous_owner;
            trivia();
        }
    }

    void resolve_styles(const std::set<std::string>& keys)
    {
        for (const auto& key : keys) {
            auto entry = styles_.find(key);
            if (entry == styles_.end()) continue;
            auto& style = entry->second;
            const Style* current = &style;
            std::set<const Style*> seen;
            while (!current->based_on.empty()) {
                if (!seen.insert(current).second) fail(UI_FLECK_VALUE, "Style BasedOn cycle");
                auto base = styles_.find(current->based_on);
                if (base == styles_.end() || base->second.target_type != style.target_type)
                    fail(UI_FLECK_VALUE, "BasedOn requires a style of the same TargetType");
                current = &base->second;
                if (current == &style) fail(UI_FLECK_VALUE, "Style BasedOn cycle");
                if (current->triggers.size()+style.triggers.size() > resource_limits::expanded_items) fail(UI_FLECK_LIMIT,"Too many inherited triggers");
                style.triggers.insert(style.triggers.begin(),current->triggers.begin(),current->triggers.end());
                if (style.control_template.second.empty()) style.control_template = current->control_template;
                for (const auto& [property, value] : current->setters) style.setters.try_emplace(property, value);
            }
            style.based_on.clear();
        }
    }

    // Merge declarations precede local entries. Each dictionary has its own
    // duplicate-key check; later dictionaries and local entries may shadow keys.
    void dictionary_document(unsigned depth)
    {
        const auto attrs = attributes();
        for (const auto& attr : attrs) {
            if (attr.name == "xmlns" && attr.value == "urn:sunfleck:v1") namespaces_[""] = attr.value;
            else if (attr.name.starts_with("xmlns:")) namespaces_[std::string(attr.name.substr(6))] = attr.value;
            else throw Failure{attr.offset,UI_FLECK_ATTRIBUTE,"Unexpected dictionary root attribute"};
        }
        if (!namespaces_.contains("")) fail(UI_FLECK_ATTRIBUTE,"ResourceDictionary requires xmlns");
        dictionary_contents(depth);
        trivia();
        if (offset_ != input_.size()) fail(UI_FLECK_SYNTAX,"Unexpected content after ResourceDictionary");
    }

    void import_dictionary(const Attribute& reference, unsigned depth)
    {
        if (reference.value.empty() || !dictionaries) fail(UI_FLECK_VALUE,"Unknown dictionary Source");
        std::string path = reference.value;
        const auto& embedded = standard_resources::sources();
        const auto& available = embedded.contains(path) ? embedded : *dictionaries;
        auto found = available.end();
        auto slash = source.find_last_of("/\\");
        if (slash != source.npos) found = available.find(std::string(source.substr(0,slash+1)) + path);
        if (found == available.end()) found = available.find(path);
        if (found == available.end() && source.empty()) {
            // A memory-backed page has no base URI. Accept a unique registered path suffix.
            const auto suffix = "/" + path;
            for (auto it = available.begin(); it != available.end(); ++it)
                if (it->first.ends_with(suffix)) {
                    if (found != available.end()) fail(UI_FLECK_VALUE,"Ambiguous dictionary Source");
                    found = it;
                }
        }
        if (found == available.end()) throw Failure{reference.offset,UI_FLECK_VALUE,"Unknown dictionary Source"};
        for (const Parser* p = this; p; p = p->importer)
            if (p->source == found->first) throw Failure{reference.offset,UI_FLECK_VALUE,"ResourceDictionary Source cycle"};
        if (found->second.size() > 1024*1024 || *imported_bytes + found->second.size() > 16*1024*1024)
            fail(UI_FLECK_LIMIT,"Imported dictionary size limit exceeded");
        *imported_bytes += found->second.size();
        Parser child(found->second);
        child.source = found->first; child.importer = this; child.dictionaries = dictionaries;
        child.resource_owner = resource_owner; child.collect_bindings = collect_bindings;
        child.imported_bytes = imported_bytes; child.declared_literals_ = declared_literals_;
        try {
            if (child.document_root() != "ResourceDictionary") child.fail(UI_FLECK_ELEMENT,"Source requires a ResourceDictionary");
            child.styles_.swap(styles_); child.literals_.swap(literals_);
            child.dictionary_document(depth);
            child.styles_.swap(styles_); child.literals_.swap(literals_);
        } catch (const Failure& error) {
            ui_fleck_diagnostic diagnostic{};
            report(found->second,error.offset,error.code,error.message,diagnostic);
            auto location = found->first + ":" + std::to_string(diagnostic.line) + ":" + std::to_string(diagnostic.column) + ": " + diagnostic.message;
            std::snprintf(diagnostic.message,sizeof(diagnostic.message),"%s",location.c_str());
            throw diagnostic;
        }
    }

    void resource_dictionary(unsigned depth)
    {
        const auto attrs = attributes();
        if (!attrs.empty()) {
            if (attrs.size()!=1 || attrs.front().name!="Source") fail(UI_FLECK_ATTRIBUTE,"Expected dictionary Source");
            expect("/>");
            if (depth > 64) fail(UI_FLECK_LIMIT,"Merged dictionary depth exceeded");
            import_dictionary(attrs.front(),depth);
            return;
        }
        dictionary_contents(depth);
    }

    void dictionary_contents(unsigned depth)
    {
        if (depth > 64) fail(UI_FLECK_LIMIT, "Merged dictionary depth exceeded");
        whitespace();
        if (take("/>")) return;
        expect(">"); trivia();
        constexpr std::string_view merged = "ResourceDictionary.MergedDictionaries";
        if (take("<ResourceDictionary.MergedDictionaries")) {
            whitespace();
            if (!take("/>")) {
                expect(">"); trivia();
                while (!input_.substr(offset_).starts_with("</")) {
                    open_tag();
                    if (name() != "ResourceDictionary") fail(UI_FLECK_ELEMENT, "Expected a merged ResourceDictionary");
                    resource_dictionary(depth + 1);
                    trivia();
                }
                close_tag(merged);
            }
        }
        resources_object();
        close_tag("ResourceDictionary");
    }

    void read_setter(ui_node_kind kind, std::map<std::string,std::string>& setters, Style* style)
    {
        Attribute property{}, value{};
        bool has_property = false, has_value = false;
        for (const auto& a : attributes()) {
            if (a.name == "Property") { property = a; property.value = properties::canonical_name(kind,a.value); has_property = true; }
            else if (a.name == "Value") { value = a; has_value = true; }
            else fail(UI_FLECK_ATTRIBUTE, "Unknown Setter attribute");
        }
        if (!has_property || !has_value || property.value.empty()) fail(UI_FLECK_VALUE, "Setter requires Property and Value");
        ui_property target;
        BindingValue parsed;
        value.value = static_literal(value);
        if (property.value == "Template") {
            if (!style || (!style->custom && !supports_template(kind)) || !style->control_template.second.empty())
                throw Failure{property.offset,UI_FLECK_ATTRIBUTE,"Invalid or duplicate Template setter"};
            style->control_template = qualify(value.value);
            expect("/>"); trivia();
            return;
        }
        const bool dynamic = value.value.starts_with("{DynamicResource ");
        if (style && style->custom && !dynamic && !dynamic_style_target(kind,property.value,"component",target)) {
            // Component metadata is supplied by the application's type registry.
            // Resolve the property and parse its typed value during expansion.
            if (!valid_binding_name(property.value) || !setters.emplace(property.value,value.value).second)
                throw Failure{property.offset,UI_FLECK_ATTRIBUTE,"Invalid or duplicate component setter"};
            expect("/>"); trivia();
            return;
        }
        if (dynamic ? (!value.value.ends_with('}') || !dynamic_style_target(kind, property.value,
                       std::string_view(value.value).substr(17,value.value.size()-18),target))
                    : !style_value(kind, property.value, value.value, target, parsed))
            throw Failure{value.offset, UI_FLECK_VALUE, "Invalid Style Setter property or value"};
        if (!style && (!dynamic_style_target(kind,property.value,"trigger",target) || (target == UI_PROPERTY_VALUE && devtools::indexed(kind))))
            throw Failure{property.offset, UI_FLECK_ATTRIBUTE, "Trigger Setter requires an appearance property"};
        if (!setters.emplace(property.value,value.value).second)
            throw Failure{property.offset, UI_FLECK_ATTRIBUTE, "Duplicate Style Setter"};
        expect("/>"); trivia();
    }

    void read_condition(ui_node_kind kind, Style::Trigger& trigger)
    {
        std::string condition, literal;
        for (const auto& a : attributes()) {
            if (a.name == "Property") condition = properties::canonical_name(kind,a.value);
            else if (a.name == "Value") literal = a.value;
            else throw Failure{a.offset,UI_FLECK_ATTRIBUTE,"Unknown trigger condition attribute"};
        }
        ui_property property;
        BindingValue expected;
        if (!style_value(kind,condition,literal,property,expected) ||
            !visual_state::trigger_source(property) || expected.value.integer < 0 ||
            uint64_t(expected.value.integer) > UINT32_MAX)
            fail(UI_FLECK_VALUE,"Invalid trigger condition property or value");
        if (!trigger.conditions.emplace(condition,std::to_string(expected.value.integer)).second)
            fail(UI_FLECK_ATTRIBUTE,"Duplicate MultiTrigger condition");
    }

    void read_data_condition(Style::Trigger& trigger)
    {
        std::string path;
        std::optional<std::string> literal;
        for (const auto& a : attributes()) {
            if (a.name == "Binding") {
                auto binding = parse_binding(a,UI_PROPERTY_TEXT);
                if (binding.source != Binding::Context || !binding.format.empty() ||
                    binding.trigger != UI_UPDATE_PROPERTY_CHANGED ||
                    (binding.mode != UI_BIND_ONE_WAY && binding.mode != UI_BIND_DEFAULT))
                    throw Failure{a.offset,UI_FLECK_VALUE,"Data triggers expect a one-way DataContext binding"};
                path = std::move(binding.path);
            } else if (a.name == "Value") literal = static_literal(a);
            else throw Failure{a.offset,UI_FLECK_ATTRIBUTE,"Unknown data condition attribute"};
        }
        if (path.empty() || !literal) fail(UI_FLECK_VALUE,"Data conditions require Binding and Value");
        if (!trigger.data.emplace(path,*literal).second) fail(UI_FLECK_ATTRIBUTE,"Duplicate data condition");
    }

    void read_trigger(ui_node_kind kind, Style& style, std::string_view tag)
    {
        Style::Trigger trigger;
        const bool multi_data = tag == "MultiDataTrigger";
        if (tag == "DataTrigger") read_data_condition(trigger);
        else if (tag == "Trigger") read_condition(kind,trigger);
        else if ((!multi_data && tag != "MultiTrigger") || !attributes().empty()) fail(UI_FLECK_ELEMENT,"Expected a style trigger");
        if (style.triggers.size() >= resource_limits::expanded_items) fail(UI_FLECK_LIMIT,"Too many triggers");
        expect(">"); trivia();
        if (tag == "MultiTrigger" || multi_data) {
            const auto conditions_tag = std::string(tag) + ".Conditions";
            open_tag();
            if (name() != conditions_tag) fail(UI_FLECK_ELEMENT,"Expected trigger conditions");
            whitespace(); expect(">"); trivia();
            while (!input_.substr(offset_).starts_with("</")) {
                open_tag();
                if (name() != "Condition") fail(UI_FLECK_ELEMENT,"Expected Condition");
                if (multi_data) read_data_condition(trigger);
                else read_condition(kind,trigger);
                expect("/>"); trivia();
            }
            if (trigger.conditions.empty() && trigger.data.empty()) fail(UI_FLECK_VALUE,"Missing trigger conditions");
            close_tag(conditions_tag); trivia();
        }
        while (!input_.substr(offset_).starts_with("</")) {
            open_tag();
            if (name() != "Setter") fail(UI_FLECK_ELEMENT,"Expected Trigger Setter");
            read_setter(kind,trigger.setters,nullptr);
        }
        close_tag(tag); trivia();
        style.triggers.push_back(std::move(trigger));
    }

    bool reading_type_template_ = false;
    void resources_object()
    {
        std::set<std::string> keys;
        while (true) {
            trivia();
            if (input_.substr(offset_).starts_with("</")) break;
            open_tag();
            const auto tag = name();
            if (tag == "Resource") {
                std::string key;
                std::optional<std::string> value;
                for (const auto& attribute : attributes()) {
                    if (attribute.name == "Key") key = attribute.value;
                    else if (attribute.name == "Value") value = static_literal(attribute);
                    else throw Failure{attribute.offset, UI_FLECK_ATTRIBUTE, "Unknown Resource attribute"};
                }
                if (!valid_binding_name(key) || !value || !keys.insert(key).second)
                    fail(UI_FLECK_VALUE, "Resource requires a unique Key and a Value");
                styles_.erase(key);
                (*declared_literals_)[key] = *value;
                literals_[key] = std::move(*value);
                expect("/>");
                continue;
            }
            if (tag == "DataTemplate") {
                auto attrs = attributes();
                TemplateDeclaration declaration(*this,attrs);
                if (attrs.size() != 1 || attrs[0].name != "DataType" || !binding_path(attrs[0].value))
                    fail(UI_FLECK_ATTRIBUTE, "Implicit DataTemplate requires a valid DataType");
                const auto key = ".ItemType." + attrs[0].value;
                if (!keys.insert(key).second) fail(UI_FLECK_VALUE, "Duplicate DataTemplate type");
                if (reading_type_template_) fail(UI_FLECK_LIMIT, "Nested implicit template definitions");
                reading_type_template_ = true;
                expect(">"); trivia();
                auto xml = template_xml(*resource_owner,1,declaration.model,nullptr,false,"Resource",attrs[0].value);
                reading_type_template_ = false;
                trivia(); close_tag(tag);
                (*declared_literals_)[key] = std::move(xml);
                continue;
            }
            if (tag != "Style") fail(UI_FLECK_ELEMENT, "Expected Resource, DataTemplate or Style");
            if (styles_.size() >= resource_limits::expanded_items) fail(UI_FLECK_LIMIT, "Too many styles");
            Style style;
            for (const auto& a : attributes()) {
                if (a.name == "Key" || a.name == "x:Key") style.key = a.value;
                else if (a.name == "TargetType") {
                    auto target = qualify(a.value);
                    style.custom = target.first != "urn:sunfleck:v1";
                    if (style.custom && !valid_binding_name(target.second)) fail(UI_FLECK_VALUE,"Invalid component type");
                    style.target_type = style_target(target);
                }
                else if (a.name == "BasedOn") {
                    style.based_on = a.value.starts_with("{StaticResource ") && a.value.ends_with('}')
                        ? a.value.substr(16, a.value.size() - 17) : a.value;
                } else fail(UI_FLECK_ATTRIBUTE, "Unknown Style attribute");
            }
            int kind = UI_STACK_PANEL;
            if (style.custom) kind = UI_PANEL;
            else while (kind <= UI_TREE_VIEW_ITEM && style.target_type != devtools::control_name(ui_node_kind(kind))) ++kind;
            if (!ui_node_kind_is_valid(kind)) fail(UI_FLECK_VALUE, "Style requires a valid TargetType");
            const auto key = style.key.empty() ? "." + style.target_type : style.key;
            if (!style.key.empty() && !valid_binding_name(style.key)) fail(UI_FLECK_VALUE, "Invalid Style Key");
            if (!keys.insert(key).second) fail(UI_FLECK_VALUE, "Duplicate Style");
            styles_.erase(key);
            literals_.erase(key);
            declared_literals_->erase(key);
            if (take("/>")) { styles_.emplace(key, std::move(style)); continue; }
            expect(">"); trivia();
            while (!input_.substr(offset_).starts_with("</")) {
                open_tag();
                const auto setter_tag = name();
                if (setter_tag == "Trigger" || setter_tag == "MultiTrigger" || setter_tag == "DataTrigger" ||
                    setter_tag == "MultiDataTrigger") { read_trigger(ui_node_kind(kind),style,setter_tag); continue; }
                if (setter_tag == "Style.Triggers") {
                    whitespace(); expect(">"); trivia();
                    while (!input_.substr(offset_).starts_with("</")) {
                        open_tag(); read_trigger(ui_node_kind(kind),style,name());
                    }
                    close_tag(setter_tag); trivia(); continue;
                }
                if (setter_tag != "Setter") fail(UI_FLECK_ELEMENT, "Expected Setter or Trigger");
                read_setter(ui_node_kind(kind),style.setters,&style);
            }
            close_tag(tag); styles_.emplace(key, std::move(style));
        }
        resolve_styles(keys);
    }

    std::string template_xml(Element& owner, unsigned depth, const std::string& model = {}, std::string* simple_label = nullptr, bool editing = false,
                             std::string kind = "ItemTemplate", std::string data_type = {}) {
        const size_t begin = offset_;
        auto root = element(depth+1);
        if (editing && !prepare_cell_editor(root))
            throw Failure{begin,UI_FLECK_ELEMENT,cell_editor_error};
        // Retain the parsed tree for code generation, including the optimized TreeView label.
        const auto retain = [&]() {
            if (collect_bindings) {
                if (importer) root.source_uri = source;
                owner.binding_scope().templates.push_back({model,std::move(root),kind,data_type});
            }
        };
        if (simple_label && root.kind == UI_TEXT_BLOCK && root.location.attributes.size() == 1 &&
            root.children.empty() && root.bindings.size() == 1 && root.properties.empty()) {
            const auto& label = root.bindings.front();
            if (label.property == UI_PROPERTY_TEXT && label.source == Binding::Context &&
                label.format.empty() && label.mode != UI_BIND_TWO_WAY && label.mode != UI_BIND_ONE_WAY_TO_SOURCE) {
                *simple_label = label.path;
                retain();
                return {};
            }
        }
        retain();
        std::string xml = "<Window";
        for (const auto& [prefix,uri] : namespaces_) {
            xml += prefix.empty() ? " xmlns='" : " xmlns:"+prefix+"='";
            for (char c : uri) {
                if (c == '&') xml += "&amp;";
                else if (c == 39) xml += "&apos;";
                else if (c == '<') xml += "&lt;";
                else xml += c;
            }
            xml += "'";
        }
        xml += ">";
        xml.append(input_.substr(begin,offset_-begin));
        xml += "</Window>";
        return xml;
    }

    void cell_templates(Element& node, const std::string& suffix, unsigned depth)
    {
        bool fallback = false, selector = false, edit_fallback = false, edit_selector = false;
        while (!input_.substr(offset_).starts_with("</")) {
            open_tag();
            const auto property = name();
            const auto attrs = attributes();
            const bool editing = property.starts_with("DataGridTemplateColumn.CellEditingTemplate");
            bool& has_template = editing ? edit_fallback : fallback;
            bool& has_selector = editing ? edit_selector : selector;
            if ((property == "DataGridTemplateColumn.CellTemplate" ||
                 property == "DataGridTemplateColumn.CellEditingTemplate") && attrs.empty() && !has_template) {
                has_template = true;
                expect(">"); trivia(); open_tag();
                if (name() != "DataTemplate") fail(UI_FLECK_ELEMENT,"Expected DataTemplate");
                auto options = attributes();
                TemplateDeclaration declaration(*this,options);
                if (!options.empty()) fail(UI_FLECK_ATTRIBUTE,"Unknown DataTemplate attribute");
                expect(">"); trivia();
                node.properties[(editing ? ".ColumnEditTemplate" : ".ColumnTemplate")+suffix] = template_xml(node,depth,declaration.model,nullptr,editing,std::string(property));
                trivia(); close_tag("DataTemplate"); trivia();
            } else if ((property == "DataGridTemplateColumn.CellTemplateSelector" ||
                        property == "DataGridTemplateColumn.CellEditingTemplateSelector") && !has_selector) {
                has_selector = true;
                if (attrs.size() != 1 || attrs.front().name != "Path" || !binding_path(attrs.front().value))
                    fail(UI_FLECK_ATTRIBUTE,"CellTemplateSelector requires a valid Path");
                path(node,attrs.front(),attrs.front().value);
                node.properties[(editing ? ".ColumnEditSelector" : ".ColumnSelector")+suffix] = attrs.front().value;
                expect(">"); trivia();
                if (input_.substr(offset_).starts_with("</")) fail(UI_FLECK_ELEMENT,"Expected keyed DataTemplate");
                while (!input_.substr(offset_).starts_with("</")) {
                    open_tag();
                    if (name() != "DataTemplate") fail(UI_FLECK_ELEMENT,"Expected DataTemplate");
                    auto key = attributes();
                    TemplateDeclaration declaration(*this,key);
                    if (key.size() != 1 || key.front().name != "Key" || key.front().value.empty())
                        fail(UI_FLECK_ATTRIBUTE,"Expected nonempty cell template Key");
                    expect(">"); trivia();
                    if (!node.properties.emplace((editing ? ".EditKey" : ".CellKey")+suffix+"."+key.front().value,template_xml(node,depth,declaration.model,nullptr,editing,std::string(property))).second)
                        fail(UI_FLECK_ATTRIBUTE,"Duplicate cell template Key");
                    trivia(); close_tag("DataTemplate"); trivia();
                }
            } else fail(UI_FLECK_ELEMENT,"Invalid or duplicate template column property");
            close_tag(property); trivia();
        }
        if (!fallback && !selector) fail(UI_FLECK_ELEMENT,"Expected CellTemplate or CellTemplateSelector");
    }

    void row_template(Element& node, std::string_view full, unsigned depth)
    {
        if (node.properties.contains(".RowPresenter") || node.properties.contains(".ItemTemplate"))
            fail(UI_FLECK_ATTRIBUTE, "Duplicate DataGrid row template");
        whitespace(); expect(">"); trivia();
        open_tag();
        if (name() != "Grid" || !attributes().empty()) fail(UI_FLECK_ELEMENT, "RowTemplate requires a single-cell Grid");
        expect(">"); trivia();
        unsigned layer = 0;
        while (!input_.substr(offset_).starts_with("</")) {
            if (input_.substr(offset_).starts_with("<DataGridCellsPresenter")) {
                open_tag();
                if (name() != "DataGridCellsPresenter" || !attributes().empty() ||
                    !node.properties.emplace(".RowPresenter",std::to_string(layer)).second)
                    fail(UI_FLECK_ELEMENT, "Expected exactly one empty DataGridCellsPresenter");
                expect("/>");
            } else {
                node.properties.emplace(".RowLayer."+std::to_string(layer++),template_xml(node,depth+1,{},nullptr,false,"RowTemplate"));
            }
            trivia();
        }
        if (!node.properties.contains(".RowPresenter"))
            fail(UI_FLECK_ELEMENT, "RowTemplate requires DataGridCellsPresenter");
        close_tag("Grid"); trivia(); close_tag(full);
    }

    void emit_triggers(Element& node,const Style& style,const std::string& scope)
    {
        unsigned order = 0;
        for (const auto& trigger : style.triggers) {
            const auto index = std::to_string(order++);
            auto prefix = scope+".Trigger." + index + ".";
            if (!trigger.data.empty()) {
                // Keep the first condition in the original DataTrigger format.
                unsigned condition = 0;
                for (const auto& [path,literal] : trigger.data) {
                    if (node.properties.size()+2 > resource_limits::expanded_items)
                        fail(UI_FLECK_LIMIT,"Too many data conditions");
                    const auto suffix = condition ? index+"."+std::to_string(condition) : index;
                    node.properties.emplace(scope+".DataPath."+suffix,path);
                    node.properties.emplace(scope+".DataValue."+suffix,literal);
                    ++condition;
                }
                prefix += "Data.";
            }
            for (const auto& [condition,expected] : trigger.conditions) prefix += condition+"."+expected+".";
            for (const auto& [property,value] : trigger.setters) {
                if (prefix.size()+property.size()>256 || node.properties.size()>=resource_limits::expanded_items)
                    fail(UI_FLECK_LIMIT,"Style trigger exceeds resource limits");
                node.properties.emplace(prefix+property,value);
            }
        }
    }

    void container_style(Element& node, const std::string& match, const std::string& reference)
    {
        const auto key = reference.starts_with("{StaticResource ") && reference.ends_with('}')
            ? reference.substr(16,reference.size()-17) : reference;
        const auto style = styles_.find(key);
        const auto target = item_container_kind(node.kind);
        const bool implicit = key == "." + std::string(devtools::control_name(target));
        if ((!implicit && !valid_binding_name(key)) || style == styles_.end() ||
            (!style->second.control_template.second.empty() &&
             (implementation_kind(target) == target || style->second.target_type != devtools::control_name(target))) ||
            (style->second.target_type != devtools::control_name(target) &&
             style->second.target_type != devtools::control_name(implementation_kind(target))))
            fail(UI_FLECK_VALUE,"Missing or incompatible item container style");
        // Compiled property names have a 256-byte limit. Reserve space for setter names.
        if (match.size()>128 || node.properties.size()+style->second.setters.size()+1>resource_limits::expanded_items)
            fail(UI_FLECK_LIMIT,"Container style selector exceeds resource limits");
        const auto prefix = ".Container/"+match+"/";
        if (!node.properties.emplace(prefix+"Key",implicit ? key.substr(1) : key).second)
            fail(UI_FLECK_ATTRIBUTE,"Duplicate container style case");
        if (!style->second.control_template.second.empty()) {
            node.properties.emplace(prefix+".TemplateName",style->second.control_template.second);
            node.properties.emplace(prefix+".TemplateNamespace",style->second.control_template.first);
        }
        for (const auto& [name,value] : style->second.setters) {
            ui_property property;
            if (!dynamic_style_target(target,name,"container",property))
                fail(UI_FLECK_VALUE,"Container styles require appearance setters");
            if (value.starts_with("{DynamicResource "))
                node.properties.emplace(prefix+".DynamicStyle."+name,value.substr(17,value.size()-18));
            else node.properties.emplace(prefix+name,value);
        }
        emit_triggers(node,style->second,prefix);
    }

    void container_selector(Element& node, std::string_view full)
    {
        if (!supports_container_style(node.kind) || node.properties.contains(".ContainerPath"))
            fail(UI_FLECK_ATTRIBUTE,"Invalid or duplicate ItemContainerStyleSelector");
        const auto attrs = attributes();
        if (!attrs.empty() && (attrs.size()!=1 || attrs.front().name!="Path" || !binding_path(attrs.front().value)))
            fail(UI_FLECK_ATTRIBUTE,"Expected a selector Path");
        if (!attrs.empty()) path(node,attrs.front(),attrs.front().value);
        node.properties.emplace(".ContainerPath",attrs.empty() ? "" : attrs.front().value);
        expect(">"); trivia();
        if (input_.substr(offset_).starts_with("</")) fail(UI_FLECK_ELEMENT,"Expected StyleCase");
        while (!input_.substr(offset_).starts_with("</")) {
            open_tag();
            if (name()!="StyleCase") fail(UI_FLECK_ELEMENT,"Expected StyleCase");
            std::string match, reference;
            for (const auto& attr : attributes()) {
                if (attr.name=="Value") match=attr.value;
                else if (attr.name=="Style") reference=attr.value;
                else fail(UI_FLECK_ATTRIBUTE,"Unexpected StyleCase attribute");
            }
            if (match.empty() || match.find('/')!=match.npos || reference.empty())
                fail(UI_FLECK_VALUE,"Expected nonempty Value without slash and Style");
            container_style(node,match,reference);
            expect("/>"); trivia();
        }
        close_tag(full);
    }

    // Keep attribute and style parsing temporaries off the recursive element stack.
    struct ElementHeader { bool empty, container, custom; };
    ElementHeader element_header(Element& node, std::string_view tag, auto& outer_styles, auto& outer_literals, bool& has_resources, std::set<ui_property>& targets)
    {
        auto attrs = attributes();
        for (const auto& a : attrs) {
            if (a.name.starts_with("xmlns:")) { namespaces_[std::string(a.name.substr(6))] = a.value; }
            else if (a.name == "xmlns") { namespaces_[""] = a.value; }
        }
        auto qualified = qualify(tag);
        const bool custom = qualified.first != "urn:sunfleck:v1";
        const bool numeric = !custom && qualified.second == "NumericBox";
        if (numeric) {
            qualified.second = "TextBox";
            node.properties[".NumericBox"] = "true";
        }
        if (!custom && qualified.second == "ItemsPresenter") {
            if (!items_control_template_ || found_items_presenter_ || !attrs.empty() || !take("/>"))
                fail(UI_FLECK_ELEMENT,"Expected one empty ItemsPresenter in a collection template");
            found_items_presenter_ = true;
            node.kind = UI_ITEMS_CONTROL;
            node.properties.emplace(".ItemsPresenter","1");
            return {true,false,false};
        }
        int found = UI_STACK_PANEL;
        while (found <= UI_TREE_VIEW_ITEM && qualified.second != devtools::control_name(static_cast<ui_node_kind>(found))) { ++found; }
        if (!ui_node_kind_is_declarable(found) && !custom) {
            throw Failure{node.offset, UI_FLECK_ELEMENT, "Unknown Fleck element"};
        }
        if (custom) {
            node.type_namespace = qualified.first; node.type_name = qualified.second;
        }
        node.kind = custom ? UI_PANEL : static_cast<ui_node_kind>(found);
        const bool container = is_container(node.kind) || inline_container(node.kind);
        const bool text = devtools::text_target(node.kind);
        const bool empty_element = take("/>");
        if (!empty_element) {
            expect(">"); trivia();
            has_resources = input_.substr(offset_).starts_with("<" + std::string(tag) + ".Resources");
            if (has_resources) {
                outer_styles = styles_;
                outer_literals = literals_;
                std::map<std::string,std::string> declared;
                resources_property(tag,declared,node);
                for (const auto& [key,value] : declared) node.properties.emplace(key.starts_with(".ItemType.") ? key : ".Resource."+key,value);
            }
        }
        std::string style_key;
        bool has_command_mode = false;
        for (auto a : attrs) {
            if (a.name == "xmlns" || a.name.starts_with("xmlns:")) { continue; }
            node.location.attributes.push_back({std::string(a.name), source_index_.span(a.offset, a.length), source_index_.span(a.value_offset, a.value_length)});
            if (numeric && numeric_box::attribute(a.name)) {
                node.properties[".Numeric." + std::string(a.name)] = a.value;
                continue;
            }
            if (numeric && a.name == "Value") a.name = "Text";
            a.name = properties::canonical_name(node.kind, a.name);
            if ((custom || fleck::supports_template(node.kind)) && a.name == "Template") {
                auto qualified = qualify(a.value);
                node.template_namespace = qualified.first; node.template_name = qualified.second; continue;
            }
            if (a.name == "ItemModel" && !custom && devtools::attribute_allowed(node.kind,"ItemsSource")) {
                auto type = model_name(a.value,a.value_offset);
                if (collect_bindings) node.binding_scope().item_model = std::move(type);
                continue;
            }
            if (a.name == "ItemContainerStyle" && supports_container_style(node.kind)) {
                container_style(node,"",a.value);
                continue;
            }
            if (a.name == "Style") {
                style_key = a.value.starts_with("{StaticResource ") && a.value.ends_with('}')
                    ? a.value.substr(16, a.value.size() - 17) : a.value;
                if (!valid_binding_name(style_key)) throw Failure{a.offset, UI_FLECK_VALUE, "Invalid style key"};
                continue;
            }
            if (a.value.starts_with("{DynamicResource ")) {
                ui_property property;
                const auto key = a.value.substr(17,a.value.size()-18);
                if (!a.value.ends_with('}') || !dynamic_style_target(node.kind,a.name,key,property))
                    throw Failure{a.offset,UI_FLECK_VALUE,"Invalid DynamicResource key or property"};
                if (!targets.insert(properties::canonical(property)).second)
                    throw Failure{a.offset, UI_FLECK_ATTRIBUTE, "Duplicate target property"};
                node.properties.emplace(".DynamicLocal." + std::string(a.name),key);
                continue;
            }
            a.value = static_literal(a);
            if (custom && !visual_layout::canvas_coordinate(a.name) && a.name != "Panel.ZIndex" && !grid_layout::attribute(a.name) && a.name != "Id" && a.name != "Anchor" && a.name != "IsEnabled" && a.name != "Visibility" && a.name != "LayoutTransform" && a.name != "RenderTransform" && a.name != "RenderTransformOrigin" && a.name != "Opacity" && a.name != "IsFocusScope" && a.name != "IsTabStop" && a.name != "TabIndex" && a.name != "ClipToBounds" && a.name != "IsHitTestVisible" && a.name != "FontFamily" && a.name != "FontSize" && a.name != "FontWeight" && a.name != "FontStyle" && a.name != "FontStretch" && a.name != "Foreground" && a.name != "TextAlignment" && a.name != "TextWrapping" && a.name != "TextTrimming" && a.name != "LineHeight" && a.name != "TextDecorations" && a.name != "FlowDirection" && a.name != "Height" && !visual_layout::property(visual_layout::find(a.name)) && a.name != "Weight" && a.name != "Dock") {
                if (a.value.starts_with("{") && !a.value.starts_with("{}")) {
                    auto binding = parse_binding(a, UI_PROPERTY_TEXT);
                    binding.target = a.name;
                    node.bindings.push_back(std::move(binding));
                } else { node.properties[std::string(a.name)] = a.value.starts_with("{}") ? a.value.substr(2) : a.value; }
                continue;
            }
            if (!devtools::attribute_allowed(node.kind, a.name)) { throw Failure{a.offset, UI_FLECK_ATTRIBUTE, "Unknown attribute for this element"}; }
            if (a.name == "Text" || a.name == "Content" || a.name == "Value" || a.name == "IsEnabled" || a.name == "Command") {
                const auto target = a.name == "Text" || a.name == "Content" ? UI_PROPERTY_TEXT : a.name == "Value" ? UI_PROPERTY_VALUE : a.name == "IsEnabled" ? UI_PROPERTY_IS_ENABLED : UI_PROPERTY_COMMAND;
                if (!targets.insert(target).second) { throw Failure{a.offset, UI_FLECK_ATTRIBUTE, "Duplicate target property"}; }
            }
            if (a.name=="IsSynchronizedWithCurrentItem") {
                if (a.value!="true" && a.value!="false" && a.value!="True" && a.value!="False")
                    fail(UI_FLECK_VALUE,"Expected true or false");
                node.properties[".CurrencySync"]=a.value=="true" || a.value=="True" ? "true" : "false";
                continue;
            }
            if (a.name == "SelectedValuePath") {
                if (!binding_path(a.value)) fail(UI_FLECK_VALUE,"SelectedValuePath requires an item path");
                node.properties[".SelectedValuePath"]=a.value;
                continue;
            }
            if (a.name == "RowDepthPath" && node.kind == UI_DATA_GRID) {
                if (!binding_path(a.value)) fail(UI_FLECK_VALUE,"RowDepthPath requires a row property name");
                path(node,a,a.value);
                node.properties[".RowDepthPath"] = a.value;
                continue;
            }
            if (a.name == "FrozenColumnCount" && node.kind == UI_DATA_GRID) {
                node.properties.emplace(".FrozenColumnCount",std::to_string(number(a,0,INT32_MAX)));
                continue;
            }
            if (a.name == "SelectionMode") {
                if (a.value != "Single" && a.value != "Multiple")
                    throw Failure{a.offset,UI_FLECK_VALUE,"SelectionMode requires Single or Multiple"};
                node.properties.emplace(".SelectionMode",a.value);
                continue;
            }
            if (a.name == "SelectionUnit") {
                if (a.value != "Row" && a.value != "Cell")
                    throw Failure{a.offset,UI_FLECK_VALUE,"SelectionUnit requires Row or Cell"};
                node.properties.emplace(".SelectionUnit",a.value);
                continue;
            }
            if (a.name == "Command" && a.value.starts_with("{RoutedCommand ") && a.value.ends_with('}')) {
                auto key = a.value.substr(15,a.value.size()-16);
                if (!valid_binding_name(key)) throw Failure{a.offset,UI_FLECK_VALUE,"Invalid routed command name"};
                node.properties.emplace(".RoutedCommand",std::move(key));
                continue;
            }
            const bool literal = a.value.starts_with("{}");
            if (literal) { a.value.erase(0, 2); }
            if (!literal && a.value.starts_with("{")) {
                ui_property property;
                if (a.name == "Text") { property = UI_PROPERTY_TEXT; }
                else if (a.name == "Content") { property = UI_PROPERTY_CONTENT; }
                else if (a.name == "IsEnabled") { property = UI_PROPERTY_IS_ENABLED; }
                else if (a.name == "Value") { property = UI_PROPERTY_VALUE; }
                else if (a.name == "Height") { property = UI_PROPERTY_HEIGHT; }
                else if (visual_layout::property(visual_layout::find(a.name))) { property = visual_layout::find(a.name); }
                else if (a.name == "Command") { property = UI_PROPERTY_COMMAND; }
                else if (a.name == "ItemsSource") { property = UI_PROPERTY_ITEMS_SOURCE; }
                else if (a.name == "CommandParameter") { property = UI_PROPERTY_COMMAND_PARAMETER; }
                else if (a.name == "SelectedItem" || a.name == "SelectedValue") {
                    if (!targets.insert(UI_PROPERTY_SELECTED_ITEM).second)
                        fail(UI_FLECK_ATTRIBUTE,"Use either SelectedValue or SelectedItem");
                    if (a.name=="SelectedValue") node.properties.try_emplace(".SelectedValuePath",".");
                    else node.properties.emplace(".BindByItem","true");
                    property = UI_PROPERTY_SELECTED_ITEM;
                }
                else if (a.name == "SelectedItems") { property = UI_PROPERTY_SELECTED_ITEMS; }
                else if (a.name == "Source") { property = UI_PROPERTY_SOURCE; }
                else if (a.name == "DataContext") { property = UI_PROPERTY_DATA_CONTEXT; }
                else if (properties::find(a.name, property) && (command_options::property(node.kind, property) || properties::text_box_property(property) || properties::expander_property(property) || property == UI_PROPERTY_LAYOUT_TRANSFORM || property == UI_PROPERTY_RENDER_TRANSFORM || property == UI_PROPERTY_RENDER_TRANSFORM_ORIGIN || property == UI_PROPERTY_OPACITY || properties::metric(property) || border::property(property) || visual_state::property(property) || text_format::property(property))) { }
                else { throw Failure{a.offset, UI_FLECK_ATTRIBUTE, "Property does not support Binding"}; }
                auto binding = parse_binding(a, property, &node);
                ui_node probe{};
                probe.set_kind(node.kind);
                const ui_binding_options options{sizeof(options), 1, binding.property, binding.path.c_str(), binding.mode, binding.trigger, binding.format.c_str()};
                const char* message = nullptr;
                if (binding_validate(probe, options, &message) != UI_OK) { throw Failure{a.offset, UI_FLECK_VALUE, message}; }
                node.bindings.push_back(std::move(binding));
            } else if (a.name == "CommandParameter") {
                node.properties["CommandParameter"] = a.value;
            } else if (ui_property property; properties::find(a.name, property) && (properties::text_box_property(property) || properties::expander_property(property))) {
                BindingValue value;
                if (!style_value(node.kind, a.name, a.value, property, value))
                    throw Failure{a.offset, UI_FLECK_VALUE, "Invalid property value"};
                node.properties[std::string(a.name)] = a.value;
            } else if (ui_property command; properties::find(a.name, command) && command_options::property(node.kind, command)) {
                BindingValue parsed;
                if (!style_value(node.kind, a.name, a.value, command, parsed))
                    throw Failure{a.offset, UI_FLECK_VALUE, command == UI_PROPERTY_ICON || command == UI_PROPERTY_SOURCE
                        ? "Unknown Fluent icon name. Use app: for registered images." : "Invalid command property value"};
                node.properties[std::string(a.name)] = a.value;
            } else if (a.name == "Source") {
                if (a.value.size() > 1024) throw Failure{a.offset, UI_FLECK_VALUE, "Image source key exceeds 1024 bytes"};
                node.properties["Source"] = a.value;
            } else if (ui_property font; properties::find(a.name,font) && text_format::property(font)) {
                ui_binding_value value{};
                if (!text_format::parse(font,a.value,value)) throw Failure{a.offset,UI_FLECK_VALUE,"Invalid font property"};
                node.properties[std::string(a.name)] = a.value;
            } else if (ui_property state; properties::find(a.name,state) && visual_state::property(state)) {
                ui_binding_value value{};
                if (!visual_state::parse(state,a.value,value)) throw Failure{a.offset,UI_FLECK_VALUE,"Invalid visual state"};
                node.properties[std::string(a.name)] = a.value;
            } else if (ui_property appearance; properties::find(a.name, appearance) && border::property(appearance)) {
                BindingValue parsed;
                if (binding_parse_value(a.value, border::kind(appearance), parsed) != UI_OK ||
                    !border::valid(appearance, parsed.value)) throw Failure{a.offset, UI_FLECK_VALUE, "Invalid Border property"};
                node.properties[std::string(a.name)] = a.value;
            } else if (control_options::supports(node.kind, a.name)) {
                if (!control_options::parse(a.name, a.value)) throw Failure{a.offset,UI_FLECK_VALUE,"Invalid control property"};
                node.properties[std::string(a.name)] = a.value;
            } else if (drawing::shape_kind(node.kind) && (a.name=="Fill" || a.name=="Stroke" || a.name=="StrokeThickness" || a.name=="Data")) {
                BindingValue color;
                double width;
                bool valid=a.name=="Data" ? node.kind==UI_PATH && drawing::parse_path(a.value).has_value() :
                    a.name=="StrokeThickness" ? numeric_literal::real_literal(a.value,width) && width>=0 && width<=4096 :
                    binding_parse_value(a.value,UI_VALUE_COLOR,color)==UI_OK;
                if (!valid) throw Failure{a.offset,UI_FLECK_VALUE,"Invalid shape property"};
                node.properties[std::string(a.name)]=a.value;
            } else if (a.name == "LayoutTransform" || a.name == "RenderTransform" || a.name == "RenderTransformOrigin") {
                BindingValue value;
                if (binding_parse_value(a.value,a.name != "RenderTransformOrigin" ? UI_VALUE_MATRIX : UI_VALUE_POINT,value) != UI_OK)
                    throw Failure{a.offset,UI_FLECK_VALUE,"Invalid transform geometry"};
                node.properties[std::string(a.name)] = a.value;
            } else if (a.name == "Stretch") {
                ui_stretch value;
                if (!visual_layout::parse_stretch(a.value,value)) throw Failure{a.offset,UI_FLECK_VALUE,"Invalid Stretch"};
                node.properties["Stretch"] = a.value;
            } else if (a.name == "DragText" || a.name == "AllowDrop") {
                if (a.name=="AllowDrop" && a.value!="true" && a.value!="false")
                    throw Failure{a.offset,UI_FLECK_VALUE,"AllowDrop requires true or false"};
                node.properties[std::string(a.name)]=a.value;
            } else if (a.name == "Opacity") {
                ui_binding_value parsed{};
                if (ui_value_parse(UI_VALUE_DOUBLE,a.value.c_str(),&parsed,nullptr,0) != UI_OK || parsed.number < 0 || parsed.number > 1)
                    throw Failure{a.offset,UI_FLECK_VALUE,"Opacity must be between zero and one"};
                node.properties["Opacity"] = a.value;
            } else if (visual_layout::scroll_policy_name(a.name)) {
                ui_scroll_policy policy;
                if (node.kind != UI_SCROLL_VIEW || !visual_layout::parse_scroll_policy(a.value,policy)) throw Failure{a.offset,UI_FLECK_VALUE,"Invalid scroll policy"};
                node.properties[std::string(a.name)] = a.value;
            } else if (visual_layout::canvas_coordinate(a.name)) {
                double value;
                if (!visual_layout::parse_coordinate(a.value,value)) throw Failure{a.offset,UI_FLECK_VALUE,"Invalid Canvas coordinate"};
                node.properties[std::string(a.name)] = a.value;
            } else if (a.name == "Panel.ZIndex") {
                int32_t value;
                if (!grid_layout::parse_z_index(a.value,value)) throw Failure{a.offset,UI_FLECK_VALUE,"Panel.ZIndex requires a signed 32-bit integer"};
                node.properties["Panel.ZIndex"] = a.value;
            } else if (grid_layout::attribute(a.name)) {
                grid_layout::Settings parsed;
                if (!grid_layout::assign(parsed,node.kind == UI_GRID,a.name,a.value))
                    throw Failure{a.offset,UI_FLECK_VALUE,"Invalid grid track or cell"};
                node.properties[std::string(a.name)] = a.value;
            } else if (a.name == "DataContext") {
                if (a.value != "null") throw Failure{a.offset, UI_FLECK_VALUE, "DataContext requires a model binding or null"};
                node.properties["DataContext"] = "null";
            } else if (a.name == "IsEnabled") {
                if (a.value != "true" && a.value != "false") { throw Failure{a.offset, UI_FLECK_VALUE, "IsEnabled requires true or false"}; }
                node.enabled = a.value == "true";
            } else if ((node.kind == UI_DOCK_DOCUMENT || node.kind == UI_DOCK_TOOL) && a.name == "Title") {
                if (a.value.size() > 4096) { throw Failure{a.offset, UI_FLECK_LIMIT, "Dock title is too long"}; }
                node.text = a.value;
            } else if ((node.kind == UI_DOCK_DOCUMENT || node.kind == UI_DOCK_TOOL) && a.name == "Icon") {
                if (a.value.size() > 64) { throw Failure{a.offset, UI_FLECK_LIMIT, "Dock icon is too long"}; }
                node.dock_icon = a.value;
            } else if ((node.kind == UI_DOCK_DOCUMENT || node.kind == UI_DOCK_TOOL) &&
                       (a.name == "CanClose" || a.name == "CanFloat" || a.name == "CanAutoHide")) {
                if (a.value != "true" && a.value != "false") { throw Failure{a.offset, UI_FLECK_VALUE, "Expected true or false"}; }
                const unsigned flag = a.name == "CanClose" ? UI_DOCK_CAN_CLOSE : a.name == "CanFloat" ? UI_DOCK_CAN_FLOAT : UI_DOCK_CAN_AUTO_HIDE;
                if (a.value == "true") { node.dock_capabilities |= flag; } else { node.dock_capabilities &= ~flag; }
            } else if (visual_layout::property(visual_layout::find(a.name))) {
                if (!visual_layout::literal(node.layout, visual_layout::find(a.name), a.value)) {
                    throw Failure{a.offset, UI_FLECK_VALUE, "Invalid layout property value"};
                }
                if (node.kind == UI_DOCK_DOCUMENT || node.kind == UI_DOCK_TOOL) {
                    if (a.name == "MinWidth" || a.name == "MinHeight") node.properties[std::string(a.name)] = a.value;
                }
            } else if (a.name == "Orientation" && node.kind != UI_DOCK_SPLIT) {
                if (a.value != "Horizontal" && a.value != "Vertical") throw Failure{a.offset,UI_FLECK_VALUE,"Invalid orientation"};
                node.properties["Orientation"] = a.value;
            } else if (node.kind == UI_DOCK_SPLIT && a.name == "Orientation") {
                if (a.value != "Horizontal" && a.value != "Vertical") { throw Failure{a.offset, UI_FLECK_VALUE, "Invalid Dock split orientation"}; }
                node.dock = a.value == "Vertical" ? UI_DOCK_TOP : UI_DOCK_LEFT;
            } else if (node.kind == UI_DOCK_SPLIT && a.name == "Ratio") {
                node.value = number(a, 1, 99); node.has_value = true;
            } else if ((container && (a.name == "Spacing" || a.name == "Padding")) ||
                       ((node.kind == UI_TOGGLE_BUTTON || node.kind == UI_CHECK_BOX) && a.name == "Padding")) {
                const bool spacing=a.name=="Spacing";
                ui_binding_value value{};
                if (spacing && a.value=="Theme") { value.kind=UI_VALUE_DOUBLE; value.number=-1; }
                else if (ui_value_parse(UI_VALUE_DOUBLE,a.value.c_str(),&value,nullptr,0)!=UI_OK || value.number<0)
                    throw Failure{a.offset,UI_FLECK_VALUE,"Expected a finite metric in 0..10000000 (Spacing also accepts Theme)"};
                if (!visual_layout::valid_metric(spacing?UI_PROPERTY_SPACING:UI_PROPERTY_PADDING,value.number))
                    throw Failure{a.offset,UI_FLECK_VALUE,"Layout metric is outside 0..10000000"};
                (spacing?node.spacing:node.padding)=value.number;
            } else if ((text && a.name == "Text") ||
                       (has_content(node.kind) && a.name == "Content")) {
                node.text = a.value;
            } else if (a.name == "Id" || a.name == "Anchor") {
                if (a.value.empty() || a.value.size() > 64 || !letter(a.value.front()) ||
                    !std::all_of(a.value.begin(), a.value.end(), name_char)) {
                    throw Failure{a.offset, UI_FLECK_VALUE, "Invalid node identifier"};
                }
                (a.name == "Id" ? node.id : node.anchor) = a.value;
            } else if (a.name == "CommandMode") {
                if (a.value != "Async" && a.value != "Sync") {
                    throw Failure{a.offset, UI_FLECK_VALUE, "CommandMode must be Sync or Async"};
                }
                node.async_command = a.value == "Async";
                has_command_mode = true;
            } else if (a.name == "Value" && node.kind == UI_SLIDER) {
                BindingValue parsed;
                if (binding_parse_value(a.value, UI_VALUE_DOUBLE, parsed) != UI_OK)
                    throw Failure{a.offset, UI_FLECK_VALUE, "Expected a finite Slider value"};
                // FLKB's original Value slot is uint32. The existing property
                // bag retains the exact literal outside that representation.
                const double value = parsed.value.number;
                if (value >= 0 && value <= UINT32_MAX && value == std::floor(value)) node.value = uint32_t(value);
                else node.properties[".SliderValue"] = a.value;
                node.has_value = true;
            } else if (a.name == "Value") {
                const auto text_value = value_literal(node.kind, a.value);
                const auto end = text_value.data() + text_value.size();
                const auto parsed = std::from_chars(text_value.data(), end, node.value);
                if (parsed.ec != std::errc{} || parsed.ptr != end) {
                    throw Failure{a.offset, UI_FLECK_VALUE, "Expected an unsigned integer"};
                }
                if ((devtools::boolean_target(node.kind) || implementation_kind(node.kind) == UI_TREE_ITEM) && node.value > devtools::value_maximum(node.kind))
                    throw Failure{a.offset, UI_FLECK_VALUE, "Invalid toggle state"};
                node.has_value = true;
            } else if (a.name == "Height") {
                ui_binding_value height{};
                if (ui_value_parse(UI_VALUE_LENGTH,a.value.c_str(),&height,nullptr,0)!=UI_OK || !visual_layout::decode(UI_PROPERTY_HEIGHT,height,node.height))
                    throw Failure{a.offset,UI_FLECK_VALUE,"Height requires a nonnegative finite length or Auto"};

            } else if (a.name == "Weight") {
                node.weight = number(a, 0, 1024);
            } else if (a.name == "Dock") {
                constexpr std::string_view edges[] = {"Left", "Top", "Right", "Bottom"};
                const auto edge = std::find(std::begin(edges), std::end(edges), a.value);
                if (edge == std::end(edges)) {
                    throw Failure{a.offset, UI_FLECK_VALUE, "Invalid dock edge"};
                }
                node.dock = static_cast<ui_dock_edge>(edge - std::begin(edges));
            } else {
                throw Failure{a.offset, UI_FLECK_ATTRIBUTE, "Unknown attribute for this element"};
            }
        }
        if (numeric) {
            ui_numeric_options options{};
            ui_decimal initial{};
            if (!numeric_box::configure(node.properties, options) ||
                (!node.text.empty() && ui_decimal_parse(node.text.c_str(), &initial) != UI_OK))
                throw Failure{node.offset, UI_FLECK_VALUE, "Invalid NumericBox options or decimal literal"};
        }
        // An implicit style also applies when the item is realized after parsing.
        if ((node.kind == UI_COMBO_BOX || node.kind == UI_LIST_VIEW || node.kind == UI_TREE_VIEW) &&
            !node.properties.contains(".Container//Key")) {
            const auto key = "." + std::string(devtools::control_name(item_container_kind(node.kind)));
            if (styles_.contains(key)) container_style(node,"",key);
        }
        const auto target_type = style_target(qualified);
        auto selected = styles_.find(style_key.empty() ? "." + target_type : style_key);
        if (!style_key.empty() && (selected == styles_.end() || selected->second.target_type != target_type))
            throw Failure{node.offset, UI_FLECK_VALUE, "Unknown Style or incompatible TargetType"};
        if (!style_key.empty()) node.properties[".StyleKey"] = style_key;
        if (selected != styles_.end()) {
            if (node.template_name.empty() && !selected->second.control_template.second.empty()) {
                node.template_namespace = selected->second.control_template.first;
                node.template_name = selected->second.control_template.second;
            }
            emit_triggers(node,selected->second,"");
            for (const auto& [property, value] : selected->second.setters) {
                if (value.starts_with("{DynamicResource ")) {
                    auto key = value.substr(17,value.size()-18);
                    node.properties.emplace(".DynamicStyle." + property, key);
                } else {
                    ui_property target;
                    const bool component = custom && !dynamic_style_target(node.kind,property,"component",target);
                    node.properties.emplace((component ? ".ComponentStyle." : ".Style.") + property, value);
                }
            }
        }
        // Resolve dependencies before Value, regardless of the order of XML attributes.
        if (node.properties.erase(".BindByItem")) node.properties.erase(".SelectedValuePath");
        if (is_selector(node.kind) || node.kind == UI_DATA_GRID || devtools::range_control(node.kind)) {
            const auto priority = [](const Binding& binding) {
                switch (binding.property) {
                case UI_PROPERTY_ITEMS_SOURCE: case UI_PROPERTY_MAXIMUM: return 0;
                case UI_PROPERTY_MINIMUM: return 1;
                case UI_PROPERTY_VALUE: case UI_PROPERTY_SELECTED_ITEM: return 3;
                default: return 2;
                }
            };
            std::stable_sort(node.bindings.begin(),node.bindings.end(),[&](const auto& a, const auto& b) {
                return priority(a) < priority(b);
            });
        }
        if (devtools::range_control(node.kind)) {
            const auto limit = [&](const char* name, double fallback) {
                auto it = node.properties.find(name);
                if (it == node.properties.end()) return fallback;
                BindingValue parsed;
                if (binding_parse_value(it->second, UI_VALUE_DOUBLE, parsed) != UI_OK)
                    throw Failure{node.offset, UI_FLECK_VALUE, "Expected a finite range value"};
                return parsed.value.number;
            };
            const auto lo = limit("Minimum",0), hi = limit("Maximum",100);
            const auto value = limit(".SliderValue", node.value);
            if (lo > hi || (node.has_value && (value < lo || value > hi)))
                throw Failure{node.offset,UI_FLECK_VALUE,"Expected Minimum <= Value <= Maximum"};
        }
        const bool new_command = std::any_of(node.bindings.begin(), node.bindings.end(), [](const auto& b) { return b.property == UI_PROPERTY_COMMAND; });
        if (!visual_layout::valid(node.layout)) { throw Failure{node.offset, UI_FLECK_VALUE, "Minimum size cannot exceed maximum size"}; }
        if (node.kind == UI_DATA_GRID) {
            const auto has = [&](ui_property key) {
                return std::any_of(node.bindings.begin(),node.bindings.end(),[&](const auto& b) { return b.property == key; });
            };
            const auto mode = node.properties.find(".SelectionMode");
            if (has(UI_PROPERTY_SELECTED_ITEM) && (has(UI_PROPERTY_SELECTED_ITEMS) ||
                (mode != node.properties.end() && mode->second == "Multiple"))) {
                throw Failure{node.offset,UI_FLECK_ATTRIBUTE,
                    "SelectedItem requires single selection. Use SelectedItems for multiple selection."};
            }
        }
        if (has_command_mode && !new_command && !node.properties.contains(".RoutedCommand")) { fail(UI_FLECK_ATTRIBUTE, "CommandMode requires a Command Binding"); }
        return {empty_element, container, custom};
    }

    Element element(unsigned depth)
    {
        if (depth > 64) {
            fail(UI_FLECK_LIMIT, "Fleck element depth exceeded");
        }
        Element node;
        node.offset = offset_;
        open_tag();
        const auto tag = name();
        auto saved_namespaces = namespaces_;
        decltype(styles_) outer_styles;
        decltype(literals_) outer_literals;
        bool has_resources = false;
        std::set<ui_property> targets;
        const auto [empty_element, container, custom] =
            element_header(node, tag, outer_styles, outer_literals, has_resources, targets);
        if (empty_element) {
            node.location.element = source_index_.span(node.offset, offset_ - node.offset);
            namespaces_ = std::move(saved_namespaces);
            return node;
        }
        bool has_state_groups = false, has_selector = false, has_selection_selector = false;
        while (!input_.substr(offset_).starts_with("</")) {
            const std::string owner = std::string(tag)+".";
            if (input_.substr(offset_+1).starts_with(owner)) {
                const auto start=offset_;
                open_tag(); const auto full=name();
                const auto key=full.substr(owner.size());
                // Keep property parsers and their temporary objects off the recursive child path.
                // In MSVC Debug their combined frame can exhaust a 1 MiB stack before depth 64.
                const auto parse_property = [&]() -> bool {
                    if (key=="BindingGroup") {
                        if (node.properties.contains(".BindingGroup")) fail(UI_FLECK_ATTRIBUTE,"Duplicate BindingGroup");
                        whitespace(); expect(">"); trivia(); open_tag();
                        if (name()!="BindingGroup") fail(UI_FLECK_ELEMENT,"Expected BindingGroup");
                        const auto attrs=attributes();
                        if (attrs.size()>1 || (!attrs.empty() && (attrs[0].name!="Name" ||
                            !binding_path(attrs[0].value) || attrs[0].value.find_first_of(".[/")!=std::string::npos)))
                            fail(UI_FLECK_ATTRIBUTE,"Expected a BindingGroup name");
                        node.properties[".BindingGroup"]=attrs.empty() ? "" : attrs[0].value;
                        if (input_.substr(offset_).starts_with("/>")) expect("/>");
                        else { expect(">"); trivia(); close_tag("BindingGroup"); }
                        trivia(); close_tag(full); trivia(); return true;
                    }
                    ui_property bound_property;
                    const auto target_name = properties::canonical_name(node.kind,key);
                    if (properties::find(target_name,bound_property) && devtools::attribute_allowed(node.kind,key)) {
                        const auto before = offset_;
                        whitespace(); expect(">"); trivia();
                        if (input_.substr(offset_).starts_with("<PriorityBinding")) {
                            if (std::any_of(node.bindings.begin(),node.bindings.end(),[&](const auto& b){ return b.property==bound_property; }))
                                fail(UI_FLECK_ATTRIBUTE,"Duplicate bound property");
                            const auto parse_options=[&](bool group,std::string& converter) {
                                std::string expression="{Binding ";
                                bool any=false, path=false;
                                auto location=source_index_.span(offset_,0);
                                for (const auto& option:attributes()) {
                                    if (option.name=="Converter" && !group && binding_path(option.value)) { converter=option.value; continue; }
                                    if (option.name!="FallbackValue" && option.name!="TargetNullValue" && option.name!="StringFormat" &&
                                        (group ? option.name!="BindingGroupName" :
                                            (option.name!="Path" && option.name!="Mode" && option.name!="UpdateSourceTrigger")))
                                        fail(UI_FLECK_ATTRIBUTE,"Unsupported PriorityBinding option");
                                    if (option.name=="Path") {
                                        path=true;
                                        location=source_index_.span(option.value_offset,option.value_length);
                                    }
                                    if (any) expression+=",";
                                    any=true;
                                    expression+=std::string(option.name)+"='";
                                    for (char ch:option.value) { if (ch=='\'' || ch=='\\') expression+='\\'; expression+=ch; }
                                    expression+="'";
                                }
                                if (collect_bindings && !group)
                                    node.binding_scope().priority_paths[bound_property].push_back(location);
                                if (!path) expression+=any ? ",Path=." : "Path=.";
                                expression+="}";
                                auto b=parse_binding({"Binding",expression,start},bound_property);
                                if (!converter.empty() && b.mode==UI_BIND_DEFAULT) b.mode=UI_BIND_ONE_WAY;
                                if (group) b.mode=UI_BIND_ONE_WAY;
                                ui_node probe; probe.set_kind(node.kind);
                                ui_binding_options options{sizeof(options),1,b.property,b.path.c_str(),b.mode,b.trigger,b.format.c_str()};
                                if (binding_validate(probe,options)!=UI_OK) fail(UI_FLECK_VALUE,"Invalid PriorityBinding mode or target");
                                return b;
                            };
                            open_tag(); if (name()!="PriorityBinding") fail(UI_FLECK_ELEMENT,"Expected PriorityBinding");
                            std::string encoded,converter;
                            auto binding=parse_options(true,converter);
                            expect(">"); trivia();
                            while (!input_.substr(offset_).starts_with("</")) {
                                open_tag(); if (name()!="Binding") fail(UI_FLECK_ELEMENT,"Expected Binding input");
                                converter.clear();
                                auto child=parse_options(false,converter);
                                if (!encoded.empty()) encoded+='\x1e';
                                encoded+=char('0'+child.mode);
                                encoded+=char('0'+child.trigger);
                                encoded+=child.path+'\x1d'+converter+'\x1d'+child.format;
                                expect("/>"); trivia();
                            }
                            std::vector<Binding> inputs;
                            if (!parse_priority(encoded,inputs)) fail(UI_FLECK_VALUE,"PriorityBinding requires 1 to 128 bindings");
                            close_tag("PriorityBinding"); trivia(); close_tag(full);
                            binding.path=priority_path(node.kind,bound_property,encoded);
                            node.properties[".Priority."+binding.path]=std::move(encoded);
                            node.bindings.push_back(std::move(binding));
                            node.location.attributes.push_back({std::string(key),source_index_.span(start,offset_-start),source_index_.span(before,offset_-before)});
                            trivia(); return true;
                        }
                        if (input_.substr(offset_).starts_with("<MultiBinding")) {
                            if (std::any_of(node.location.attributes.begin(),node.location.attributes.end(),[&](const auto& attr){
                                    return properties::canonical_name(node.kind,attr.name)==target_name;
                                }))
                                fail(UI_FLECK_ATTRIBUTE,"Duplicate bound property");
                            open_tag(); if (name()!="MultiBinding") fail(UI_FLECK_ELEMENT,"Expected MultiBinding");
                            std::string encoded,expression="{Binding Path=.";
                            for (const auto& attr:attributes()) {
                                if (attr.name=="Converter" && encoded.empty() && binding_path(attr.value)) {
                                    encoded=attr.value;
                                } else if ((attr.name=="Mode" || attr.name=="UpdateSourceTrigger" ||
                                            attr.name=="BindingGroupName") && valid_binding_name(attr.value)) {
                                    expression+=","+std::string(attr.name)+"="+attr.value;
                                } else fail(UI_FLECK_ATTRIBUTE,"Invalid MultiBinding option");
                            }
                            if (encoded.empty()) fail(UI_FLECK_ATTRIBUTE,"MultiBinding requires a converter name");
                            auto binding=parse_binding({"Binding",expression+"}",start},bound_property);
                            if (binding.mode==UI_BIND_DEFAULT) binding.mode=UI_BIND_ONE_WAY;
                            ui_node probe; probe.set_kind(node.kind);
                            const ui_binding_options options{sizeof(options),1,bound_property,binding.path.c_str(),
                                binding.mode,binding.trigger,binding.format.c_str()};
                            if (binding_validate(probe,options)!=UI_OK)
                                fail(UI_FLECK_VALUE,"Invalid MultiBinding mode or target");
                            expect(">"); trivia();
                            unsigned count=0;
                            while (!input_.substr(offset_).starts_with("</")) {
                                open_tag(); if (name()!="Binding") fail(UI_FLECK_ELEMENT,"Expected Binding input");
                                const auto input=attributes();
                                if (input.size()!=1 || input[0].name!="Path" || !binding_path(input[0].value))
                                    fail(UI_FLECK_VALUE,"Expected a model path");
                                ++count;
                                encoded+=" "+input[0].value;
                                expect("/>"); trivia();
                            }
                            if (!count) fail(UI_FLECK_VALUE,"MultiBinding needs at least one input");
                            close_tag("MultiBinding"); trivia(); close_tag(full);
                            binding.path=conversion_path(encoded);
                            node.properties[".Conversion."+binding.path]=std::move(encoded);
                            node.bindings.push_back(std::move(binding));
                            node.location.attributes.push_back({std::string(key),source_index_.span(start,offset_-start),source_index_.span(before,offset_-before)});
                            trivia(); return true;
                        }
                        offset_=before;
                    }
                    if (key == "RowTemplate" && node.kind == UI_DATA_GRID) {
                        row_template(node, full, depth);
                        trivia(); return true;
                    }
                    if (key == "Columns" && node.kind == UI_DATA_GRID) {
                        if (node.properties.contains(".ColumnPath.0") || node.properties.contains(".ColumnTemplate.0") || node.properties.contains(".ColumnSelector.0")) fail(UI_FLECK_ATTRIBUTE,"Duplicate DataGrid.Columns");
                        whitespace(); expect(">"); trivia();
                        unsigned index = 0;
                        while (!input_.substr(offset_).starts_with("</")) {
                            open_tag();
                            const auto column_tag = name();
                            const bool templated = column_tag == "DataGridTemplateColumn";
                            if (!templated && column_tag != "DataGridTextColumn")
                                fail(UI_FLECK_ELEMENT,"Invalid DataGrid column");
                            const auto suffix = "."+std::to_string(index++);
                            for (const auto& attr : attributes()) {
                                if (attr.name == "Binding") {
                                    const auto binding = parse_binding(attr,UI_PROPERTY_TEXT);
                                    if (binding.source!=Binding::Context || !binding.format.empty() || binding.mode==UI_BIND_ONE_WAY_TO_SOURCE)
                                        fail(UI_FLECK_VALUE,"Expected a readable column model path");
                                    path(node,attr,binding.path,true,binding.mode == UI_BIND_TWO_WAY);
                                    node.properties[".ColumnPath"+suffix] = binding.path;
                                    if (binding.mode == UI_BIND_ONE_WAY) node.properties[".ColumnReadOnly"+suffix] = "true";
                                    if (binding.mode == UI_BIND_ONE_TIME) node.properties[".ColumnOneTime"+suffix] = "true";
                                    if (!templated && binding.trigger == UI_UPDATE_EXPLICIT)
                                        node.properties[".ColumnExplicit"+suffix] = "true";
                                } else if ((attr.name == "Width" || attr.name == "Header") && attr.value.starts_with("{DynamicResource ")) {
                                    const auto key = attr.value.substr(17,attr.value.size()-18);
                                    if (!attr.value.ends_with('}') || !valid_binding_name(key))
                                        throw Failure{attr.offset,UI_FLECK_VALUE,"Invalid column resource key"};
                                    node.properties[".Column"+std::string(attr.name)+"Resource"+suffix] = key;
                                } else if ((attr.name == "Width" || attr.name == "Header") && attr.value.starts_with("{Binding")) {
                                    const auto binding = parse_binding(attr, UI_PROPERTY_TEXT);
                                    if (binding.source != Binding::Context || !binding.format.empty() ||
                                        binding.trigger != UI_UPDATE_PROPERTY_CHANGED || binding.mode == UI_BIND_ONE_TIME || binding.mode == UI_BIND_ONE_WAY_TO_SOURCE ||
                                        (attr.name == "Header" && binding.mode == UI_BIND_TWO_WAY))
                                        fail(UI_FLECK_VALUE,"Invalid column Binding mode or source");
                                    path(node,attr,binding.path,false,binding.mode == UI_BIND_TWO_WAY);
                                    node.properties[".Column"+std::string(attr.name)+"Path"+suffix] = binding.path;
                                    if (binding.mode == UI_BIND_TWO_WAY) node.properties[".ColumnWriteWidth"+suffix] = "true";
                                } else if (attr.name == "Width") {
                                    grid_layout::Track size;
                                    if (!grid_column_size(attr.value,size)) fail(UI_FLECK_VALUE,"Invalid column width");
                                    node.properties[".ColumnWidth"+suffix] = attr.value;
                                } else if (attr.name == "Header") node.properties[".ColumnHeader"+suffix] = attr.value;
                                else throw Failure{attr.offset,UI_FLECK_ATTRIBUTE,"Unknown DataGrid column attribute"};
                            }
                            if (templated) {
                                node.properties[".ColumnReadOnly"+suffix] = "true";
                                expect(">"); trivia();
                                cell_templates(node, suffix, depth);
                                close_tag(column_tag); trivia();
                            } else {
                                if (!node.properties.contains(".ColumnPath"+suffix)) fail(UI_FLECK_ATTRIBUTE,"Column Binding is required");
                                expect("/>"); trivia();
                            }
                        }
                        close_tag(full); trivia(); return true;
                    }
                    if (key == "ItemContainerStyleSelector") {
                        container_selector(node,full);
                        trivia(); return true;
                    }
                    if (key == "ItemsPanel") {
                        if ((node.kind != UI_ITEMS_CONTROL && node.kind != UI_LIST_VIEW) ||
                            node.properties.contains(".ItemsPanel"))
                            fail(UI_FLECK_ATTRIBUTE,"Invalid or duplicate ItemsPanel");
                        whitespace(); expect(">"); trivia(); open_tag();
                        const auto panel = name();
                        const auto attrs = attributes();
                        std::string mode;
                        if (panel == "UniformGrid" && node.kind == UI_LIST_VIEW) {
                            if (attrs.size()!=1 || attrs.front().name!="Columns")
                                fail(UI_FLECK_ATTRIBUTE,"UniformGrid requires Columns");
                            mode = std::to_string(number(attrs.front(),1,1024));
                        } else {
                            if (panel!="StackPanel" && !(panel=="WrapPanel" && node.kind==UI_ITEMS_CONTROL))
                                fail(UI_FLECK_ELEMENT,"Unsupported ItemsPanel layout");
                            if (attrs.size()>1 || (!attrs.empty() && attrs.front().name!="Orientation"))
                                fail(UI_FLECK_ATTRIBUTE,"Only Orientation is supported on this panel");
                            const bool wrap = panel=="WrapPanel";
                            const std::string direction = attrs.empty() ? (wrap ? "Horizontal" : "Vertical") : attrs.front().value;
                            if (direction!="Vertical" && (direction!="Horizontal" || node.kind==UI_LIST_VIEW))
                                fail(UI_FLECK_VALUE,"Invalid ItemsPanel orientation");
                            mode = (wrap ? "Wrap" : "Stack") + direction;
                        }
                        expect("/>"); trivia(); close_tag(full);
                        node.properties.emplace(".ItemsPanel",std::move(mode));
                        trivia(); return true;
                    }
                    const bool selection = (tab_host(node.kind) &&
                        (key == "ContentTemplate" || key == "ContentTemplateSelector")) ||
                        (node.kind == UI_COMBO_BOX &&
                        (key == "SelectionBoxItemTemplate" || key == "SelectionBoxItemTemplateSelector"));
                    const std::string prefix = selection ? ".Selection" : ".Item";
                    if (key == "ItemTemplateSelector" || key == "ContentTemplateSelector" || key == "SelectionBoxItemTemplateSelector") {
                        if (!selection && (key == "ContentTemplateSelector" ? !has_content(node.kind) :
                            key != "ItemTemplateSelector" || !supports_item_selector(node.kind)))
                            fail(UI_FLECK_ATTRIBUTE,"Invalid template selector owner");

                        if (std::exchange(selection ? has_selection_selector : has_selector,true))
                            fail(UI_FLECK_ATTRIBUTE, "Duplicate template selector");
                        const auto selector = attributes();
                        if (!selector.empty()) {
                            if (selector.size() != 1 || selector.front().name != "Path" ||
                                !binding_path(selector.front().value))
                                fail(UI_FLECK_ATTRIBUTE, "Expected a valid selector Path");
                            path(node,selector.front(),selector.front().value);
                            node.properties.emplace(prefix+"SelectorPath", selector.front().value);
                        }
                        expect(">"); trivia();
                        unsigned count = 0;
                        while (!input_.substr(offset_).starts_with("</")) {
                            open_tag();
                            if (name() != "DataTemplate") fail(UI_FLECK_ELEMENT,"Expected DataTemplate");
                            auto attrs = attributes();
                            TemplateDeclaration declaration(*this,attrs);
                            if (attrs.size() != 1 || attrs.front().name != "Key" || attrs.front().value.empty())
                                fail(UI_FLECK_ATTRIBUTE,"Selector templates require a nonempty Key");
                            expect(">"); trivia();
                            if (!node.properties.emplace(prefix+"TemplateKey."+attrs.front().value,template_xml(node,depth,declaration.model)).second)
                                fail(UI_FLECK_ATTRIBUTE,"Duplicate template selector key");
                            trivia(); close_tag("DataTemplate"); trivia();
                            ++count;
                        }
                        if (!count) fail(UI_FLECK_ELEMENT,"Expected a keyed DataTemplate");
                        close_tag(full); trivia(); return true;
                    }
                    if (key == "ItemTemplate" || key == "ContentTemplate" || key == "SelectionBoxItemTemplate") {
                        if (!selection && (key == "SelectionBoxItemTemplate" || (key == "ContentTemplate") != has_content(node.kind)))
                            fail(UI_FLECK_ATTRIBUTE,"Invalid data template owner");
                        if (node.kind == UI_DATA_GRID) fail(UI_FLECK_ATTRIBUTE,"Use DataGrid.RowTemplate and DataGridTemplateColumn.CellTemplate");
                        if ((!has_content(node.kind) && !devtools::attribute_allowed(node.kind,"ItemsSource")) || (node.properties.contains(prefix+"Template") || node.properties.contains(".ChildrenPath")))
                            fail(UI_FLECK_ATTRIBUTE,"Invalid or duplicate ItemTemplate");
                        whitespace(); expect(">"); trivia();
                        open_tag();
                        const auto template_type = name();
                        if (template_type == "HierarchicalDataTemplate") {
                            if (node.kind != UI_TREE_VIEW) fail(UI_FLECK_ELEMENT,"HierarchicalDataTemplate requires TreeView");
                            auto members = attributes();
                            TemplateDeclaration declaration(*this,members);
                            if (members.size()!=1 || members.front().name!="ItemsSource") fail(UI_FLECK_ATTRIBUTE,"Expected children ItemsSource binding");
                            const auto children = parse_binding(members.front(),UI_PROPERTY_ITEMS_SOURCE);
                            if (children.source != Binding::Context || !children.format.empty() || children.mode == UI_BIND_TWO_WAY || children.mode == UI_BIND_ONE_WAY_TO_SOURCE)
                                fail(UI_FLECK_VALUE,"Expected one-way child collection binding");
                            node.properties[".ChildrenPath"] = children.path;
                            expect(">"); trivia();
                            std::string label;
                            auto header = template_xml(node,depth,declaration.model,&label);
                            if (collect_bindings) {
                                path(node.scope->templates.back().root,members.front(),children.path,false);
                            }
                            if (label.empty()) node.properties.emplace(".ItemTemplate", std::move(header));
                            else node.properties.emplace(".TreeLabelPath", std::move(label));
                            trivia(); close_tag(template_type); trivia(); close_tag(full); trivia(); return true;
                        }
                        if (template_type != "DataTemplate") fail(UI_FLECK_ELEMENT,"Expected DataTemplate");
                        auto attrs = attributes();
                        TemplateDeclaration declaration(*this,attrs);
                        if (!attrs.empty()) fail(UI_FLECK_ATTRIBUTE,"Unknown DataTemplate attribute");
                        expect(">"); trivia();
                        node.properties.emplace(prefix+"Template",template_xml(node,depth,declaration.model));
                        trivia(); close_tag("DataTemplate"); trivia(); close_tag(full); trivia(); return true;
                    }
                    if (key == "CommandBindings") {
                        whitespace(); expect(">"); trivia();
                        while (!input_.substr(offset_).starts_with("</")) {
                            open_tag();
                            if (name() != "CommandBinding") fail(UI_FLECK_ELEMENT,"Expected CommandBinding");
                            std::string command, path;
                            for (const auto& attr : attributes()) {
                                if (attr.name == "Command" && valid_binding_name(attr.value)) command = attr.value;
                                else if (attr.name == "Executed") {
                                    auto binding = parse_binding(attr,UI_PROPERTY_COMMAND);
                                    if (binding.source != Binding::Context || !binding.format.empty() ||
                                        (binding.mode != UI_BIND_DEFAULT && binding.mode != UI_BIND_ONE_WAY))
                                        throw Failure{attr.offset,UI_FLECK_VALUE,"Expected DataContext command binding"};
                                    path = binding.path;
                                } else throw Failure{attr.offset,UI_FLECK_ATTRIBUTE,"Invalid CommandBinding attribute"};
                            }
                            if (command.empty() || path.empty()) fail(UI_FLECK_ATTRIBUTE,"CommandBinding requires Command and Executed");
                            if (!node.properties.emplace(".CommandBinding."+command,path).second)
                                fail(UI_FLECK_VALUE,"Duplicate command binding");
                            expect("/>"); trivia();
                        }
                        close_tag(full); trivia(); return true;
                    }
                    if (key == "InputBindings") {
                        whitespace(); expect(">"); trivia();
                        while (!input_.substr(offset_).starts_with("</")) {
                            open_tag();
                            const auto tag = name();
                            if (tag == "PointerBinding") {
                                std::string action, phase = "Bubble", command;
                                for (const auto& attr : attributes()) {
                                    if (attr.name == "Action") action = attr.value;
                                    else if (attr.name == "Phase") phase = attr.value;
                                    else if (attr.name == "Command" && valid_binding_name(attr.value)) command = attr.value;
                                    else throw Failure{attr.offset,UI_FLECK_ATTRIBUTE,"Invalid PointerBinding attribute"};
                                }
                                if (command.empty() || !pointer_binding(action,phase)) fail(UI_FLECK_VALUE,"Invalid pointer action, phase or command");
                                if (!node.properties.emplace(".PointerBinding."+action+"."+phase,command).second)
                                    fail(UI_FLECK_VALUE,"Duplicate pointer binding");
                                expect("/>"); trivia(); continue;
                            }
                            if (tag != "KeyBinding") fail(UI_FLECK_ELEMENT,"Expected KeyBinding or PointerBinding");
                            unsigned code = 0, modifiers = 0;
                            ui_event_phase phase = UI_EVENT_BUBBLE;
                            std::string command;
                            for (const auto& attr : attributes()) {
                                if (attr.name == "Gesture" && key_gesture(attr.value,code,modifiers)) continue;
                                if (attr.name == "Phase" && attr.value == "Preview") phase = UI_EVENT_PREVIEW;
                                else if (attr.name == "Phase" && attr.value == "Direct") phase = UI_EVENT_DIRECT;
                                else if (attr.name == "Phase" && attr.value == "Bubble") phase = UI_EVENT_BUBBLE;
                                else if (attr.name == "Command" && valid_binding_name(attr.value)) command = attr.value;
                                else throw Failure{attr.offset,UI_FLECK_VALUE,"Invalid KeyBinding Gesture, Phase or Command"};
                            }
                            if (!code || command.empty()) fail(UI_FLECK_ATTRIBUTE,"KeyBinding requires Gesture and Command");
                            auto property = ".KeyBinding."+std::to_string(gesture_code(code,modifiers,phase));
                            if (!node.properties.emplace(std::move(property),std::move(command)).second)
                                fail(UI_FLECK_VALUE,"Duplicate key gesture");
                            expect("/>"); trivia();
                        }
                        close_tag(full); trivia(); return true;
                    }
                    if (key == "VisualStateGroups") {
                        if (has_state_groups) fail(UI_FLECK_ATTRIBUTE,"Duplicate VisualStateGroups");
                        has_state_groups = true;
                        visual_state_groups(node); close_tag(full); trivia(); return true;
                    }
                    if (key == "Storyboard") {
                        if (node.properties.contains(".Storyboard")) fail(UI_FLECK_ATTRIBUTE,"Duplicate Storyboard");
                        whitespace(); expect(">"); trivia();
                        const auto begin = offset_;
                        std::vector<animation::Track> tracks;
                        storyboard_object(node.kind,tracks);
                        node.properties[".Storyboard"] = input_.substr(begin,offset_-begin);
                        trivia(); close_tag(full); trivia(); return true;
                    }
                    const bool effect=key=="Effect", mask=key=="OpacityMask";
                    if (effect || mask || (drawing::shape_kind(node.kind) && (key=="Fill" || key=="Stroke")) || (node.kind==UI_BORDER && (key=="Background" || key=="BorderBrush"))) {
                        if (std::any_of(node.location.attributes.begin(),node.location.attributes.end(),[&](const auto& a){ return a.name==key; }))
                            fail(UI_FLECK_ATTRIBUTE,"Duplicate drawing property");
                        whitespace(); expect(">"); trivia();
                        const auto value_start=offset_;
                        drawing::Brush brush; ui_effect_desc filter{};
                        drawing_object(effect ? nullptr : &brush,effect ? &filter : nullptr);
                        const auto value_end=offset_;
                        trivia(); close_tag(full);
                        node.properties["."+std::string(key)]=input_.substr(value_start,value_end-value_start);
                        node.location.attributes.push_back({std::string(key),source_index_.span(start,offset_-start),
                                                            source_index_.span(value_start,value_end-value_start)});
                        trivia(); return true;
                    }
                    return false;
                };
                if (parse_property()) continue;
                if (key == "Content" && node.kind == UI_EXPANDER) {
                    if (!node.children.empty() || targets.contains(UI_PROPERTY_TEXT))
                        fail(UI_FLECK_ATTRIBUTE, "Duplicate Expander content");
                    whitespace(); expect(">"); trivia();
                    auto child = element(depth + 1);
                    if (!devtools::accepts_child(node.kind, 0, child.kind))
                        fail(UI_FLECK_ELEMENT, "Invalid Expander content");
                    node.children.push_back(std::move(child));
                    trivia(); close_tag(full); trivia(); continue;
                }
                offset_=start;
            }
            const auto property = input_.substr(offset_+1).starts_with(owner+"LayoutTransform") ? "LayoutTransform" : "RenderTransform";
            const auto property_tag = owner+property;
            if (input_.substr(offset_+1).starts_with(property_tag)) {
                const auto start = offset_;
                open_tag();
                if (name() != property_tag) fail(UI_FLECK_ELEMENT,"Unknown transform property element");
                if (std::any_of(node.location.attributes.begin(),node.location.attributes.end(),
                                [&](const auto& attr) { return attr.name == property; }))
                    fail(UI_FLECK_ATTRIBUTE,"Duplicate transform assignment");
                whitespace(); expect(">"); trivia();
                const auto value_start = offset_;
                const auto matrix = transform_object(depth+1);
                const auto value_end = offset_;
                trivia(); close_tag(property_tag);
                std::ostringstream value;
                value.imbue(std::locale::classic());
                value << std::setprecision(17) << matrix.m11 << ',' << matrix.m12 << ',' << matrix.m21 << ','
                      << matrix.m22 << ',' << matrix.offset_x << ',' << matrix.offset_y;
                node.properties[property] = value.str();
                node.location.attributes.push_back({property,source_index_.span(start,offset_-start),
                                                     source_index_.span(value_start,value_end-value_start)});
                trivia();
                continue;
            }
            if ((!container && !custom) || (custom && !node.children.empty())) {
                fail(UI_FLECK_ELEMENT, "Invalid child: leaf elements accept none and component instances accept one");
            }
            if (node.kind == UI_BORDER && !node.children.empty()) fail(UI_FLECK_ELEMENT, "Border accepts at most one child");
            auto child=element(depth + 1);
            if (!devtools::accepts_child(node.kind,node.children.size(),child.kind)) fail(UI_FLECK_ELEMENT,"Invalid child for this element");
            node.children.push_back(std::move(child));
            trivia();
        }
        close_tag(tag);
        if (conflicting_icon_content(node))
            throw Failure{node.offset, UI_FLECK_ELEMENT, "Button.Icon cannot be combined with a visual child or ContentTemplate"};
        if (has_content(node.kind) && (has_selector || node.properties.contains(".ItemTemplate"))) {
            if (!node.children.empty()) fail(UI_FLECK_ELEMENT,"Templated content cannot have a static child");
            for (auto it=node.bindings.begin(); it!=node.bindings.end(); ++it) {
                if (it->property!=UI_PROPERTY_CONTENT) continue;
                if (it->source!=Binding::Context || !it->format.empty() ||
                    (it->mode!=UI_BIND_DEFAULT && it->mode!=UI_BIND_ONE_WAY))
                    fail(UI_FLECK_VALUE,"Content templates require a one-way context binding");
                node.properties.emplace(".ContentPath",it->path);
                node.bindings.erase(it);
                break;
            }
        }
        if (has_resources) { styles_.swap(outer_styles); literals_.swap(outer_literals); }
        node.location.element = source_index_.span(node.offset, offset_ - node.offset);
        namespaces_ = std::move(saved_namespaces);
        return node;
    }
};
}

bool trigger_setter(ui_node_kind kind, std::string_view key, const std::string& literal, unsigned& order,
                    std::map<ui_property, unsigned>& conditions, ui_property& property, BindingValue& value, std::string& resource_key)
{
    auto field = [&]() {
        auto dot = key.find('.');
        auto part = key.substr(0,dot);
        key = dot == key.npos ? std::string_view{} : key.substr(dot+1);
        return part;
    };
    auto integer = [](std::string_view text,auto& number) {
        auto result = std::from_chars(text.data(),text.data()+text.size(),number);
        return result.ec == std::errc{} && result.ptr == text.data()+text.size();
    };
    if (!integer(field(),order) || order >= resource_limits::expanded_items) return false;
    const bool data = key.starts_with("Data.");
    if (data) key.remove_prefix(5);
    while (key.find('.') != key.npos) {
        ui_property condition;
        unsigned expected;
        if (!properties::find(field(),condition) || !integer(field(),expected)) return false;
        ui_property_descriptor descriptor{sizeof(descriptor),1};
        if (ui_property_describe(kind,condition,&descriptor) != UI_OK) return false;
        if (data || !visual_state::trigger_source(condition)) return false;
        if (condition == UI_PROPERTY_IS_ENABLED && expected > 1) return false;
        if (visual_state::property(condition)) {
            ui_binding_value v{};
            v.kind = descriptor.kind;
            v.integer = expected;
            if (!visual_state::valid(condition,v)) return false;
        }
        if (!conditions.emplace(condition,expected).second) return false;
    }
    if ((conditions.empty() && !data) || !dynamic_style_target(kind,key,"trigger",property) ||
        (property == UI_PROPERTY_VALUE && devtools::indexed(kind)) || conditions.contains(property)) return false;
    if (literal.starts_with("{DynamicResource ") && literal.ends_with('}')) {
        resource_key = literal.substr(17,literal.size()-18);
        return valid_binding_name(resource_key);
    }
    return style_value(kind,key,literal,property,value);
}

bool dynamic_style_target(ui_node_kind kind, std::string_view name, std::string_view key, ui_property& property) {
    ui_property_descriptor descriptor{sizeof(descriptor),1};
    return valid_binding_name(key) && properties::find(name,property) &&
           ui_property_describe(kind,property,&descriptor) == UI_OK &&
           descriptor.kind != UI_VALUE_COMMAND && descriptor.kind != UI_VALUE_MODEL;
}

bool style_value(ui_node_kind kind, std::string_view name, const std::string& literal, ui_property& property, BindingValue& value) {
    ui_property_descriptor descriptor{sizeof(descriptor), 1};
    if (!properties::find(name, property) || ui_property_describe(kind, property, &descriptor) != UI_OK) return false;
    if (command_options::property(kind, property))
        return binding_parse_value(literal, descriptor.kind, value) == UI_OK && command_options::valid(property, value.value);
    if (property == UI_PROPERTY_MAX_LENGTH)
        return binding_parse_value(literal, UI_VALUE_INT, value) == UI_OK &&
            value.value.integer >= 0 && value.value.integer <= INT32_MAX;
    if (property == UI_PROPERTY_SEVERITY) {
        const auto severity = control_options::parse(name,literal);
        if (!severity) return false;
        ui_binding_value parsed{};
        parsed.kind = UI_VALUE_ENUM;
        parsed.integer = static_cast<int64_t>(*severity);
        return binding_copy_value(parsed,value,descriptor.kind) == UI_OK;
    }
    if (property == UI_PROPERTY_EXPAND_DIRECTION) {
        const auto direction = std::find(std::begin(expand_directions), std::end(expand_directions), literal);
        if (direction == std::end(expand_directions)) return false;
        ui_binding_value parsed{};
        parsed.kind = UI_VALUE_ENUM;
        parsed.integer = direction - std::begin(expand_directions);
        return binding_copy_value(parsed, value, descriptor.kind) == UI_OK;
    }
    if (text_format::property(property) || visual_state::property(property)) {
        ui_binding_value parsed{};
        bool valid = text_format::property(property) ? text_format::parse(property,literal,parsed)
                                                      : visual_state::parse(property,literal,parsed);
        return valid && binding_copy_value(parsed,value,descriptor.kind) == UI_OK;
    }
    // A bound parameter may be a model or scalar. A literal always denotes a string.
    if (property == UI_PROPERTY_COMMAND_PARAMETER)
        return binding_parse_value(literal, UI_VALUE_STRING, value) == UI_OK;
    return binding_parse_value(property == UI_PROPERTY_VALUE ? value_literal(kind, literal) : std::string_view(literal),
                               descriptor.kind, value) == UI_OK;
}

bool read_storyboard(std::string_view xml,ui_node_kind kind,std::vector<animation::Track>& tracks) {
    try { Parser(xml).storyboard_fragment(kind,tracks); return true; }
    catch (const Failure&) { return false; }
}

bool read_drawing(std::string_view xml,drawing::Brush* brush,ui_effect_desc* effect) {
    try { Parser(xml).drawing_fragment(brush,effect); return true; }
    catch (const Failure&) { return false; }
}

void report(std::string_view input, std::size_t offset, ui_fleck_error code,
            const char* message, ui_fleck_diagnostic& diagnostic)
{
    diagnostic = {};
    diagnostic.code = code;
    diagnostic.line = 1;
    diagnostic.column = 1;
    for (std::size_t i = 0; i < std::min(offset, input.size()); ++i) {
        if (input[i] == '\r' || (input[i] == '\n' && (i == 0 || input[i - 1] != '\r'))) {
            ++diagnostic.line;
            diagnostic.column = 1;
        } else if (input[i] != '\n' && (static_cast<unsigned char>(input[i]) & 0xc0) != 0x80) {
            ++diagnostic.column;
        }
    }
    std::snprintf(diagnostic.message, sizeof(diagnostic.message), "%s", message);
}

std::optional<PointerBindingKey> pointer_binding(std::string_view action,std::string_view phase)
{
    PointerBindingKey key;
    if (action == "Down") key.first = UI_POINTER_DOWN;
    else if (action == "Up") key.first = UI_POINTER_UP;
    else if (action == "Move") key.first = UI_POINTER_MOVE;
    else if (action == "Cancel") key.first = UI_POINTER_CANCEL;
    else return {};
    if (phase == "Direct") key.second = UI_EVENT_DIRECT;
    else if (phase == "Preview") key.second = UI_EVENT_PREVIEW;
    else if (phase == "Bubble") key.second = UI_EVENT_BUBBLE;
    else return {};
    return key;
}

std::optional<PointerBindingKey> pointer_binding(std::string_view property)
{
    constexpr std::string_view prefix = ".PointerBinding.";
    if (!property.starts_with(prefix)) return {};
    property.remove_prefix(prefix.size());
    auto split = property.find('.');
    if (split == property.npos) return {};
    return pointer_binding(property.substr(0,split),property.substr(split+1));
}

std::optional<unsigned> key_binding_code(std::string_view property)
{
    if (!property.starts_with(".KeyBinding.")) return {};
    property.remove_prefix(12);
    unsigned code = 0;
    auto parsed = std::from_chars(property.data(),property.data()+property.size(),code);
    if (parsed.ec != std::errc{} || parsed.ptr != property.data()+property.size() || (code >> 11) > 2 || !valid_gesture(code & 255, (code >> 8) & 7)) return {};
    return code;
}

bool valid_gesture(unsigned key,unsigned modifiers)
{
    if (modifiers >= 8) return false;
    if (key >= UI_KEY_F1 && key <= UI_KEY_F24) return true;
    return ((key >= 'A' && key <= 'Z') || (key >= '0' && key <= '9')) && (modifiers & (UI_KEY_CTRL | UI_KEY_ALT));
}

bool key_gesture(std::string_view text,unsigned& key,unsigned& modifiers)
{
    modifiers = 0;
    while (text.size() > 1) {
        auto split = text.find('+');
        if (split == text.npos) break;
        auto name = text.substr(0,split);
        unsigned flag = name == "Ctrl" ? UI_KEY_CTRL : name == "Shift" ? UI_KEY_SHIFT : name == "Alt" ? UI_KEY_ALT : 0;
        if (!flag || (modifiers & flag)) return false;
        modifiers |= flag;
        text.remove_prefix(split+1);
    }
    if (text.size() == 1) key = static_cast<unsigned char>(text.front());
    else {
        if (!text.starts_with('F') || text[1] == '0') return false;
        unsigned number = 0;
        const auto end = text.data() + text.size();
        const auto parsed = std::from_chars(text.data()+1,end,number);
        if (parsed.ec != std::errc{} || parsed.ptr != end || number < 1 || number > 24) return false;
        key = UI_KEY_F1 + number - 1;
    }
    return valid_gesture(key, modifiers);
}

bool is_dictionary(std::string_view input)
{
    if (input.size() > 1024*1024) return false;
    try { return Parser(input).document_root() == "ResourceDictionary"; }
    catch (const Failure&) { return false; }
}
bool parse(std::string_view input, Page& page, ui_fleck_diagnostic& diagnostic,
           const DictionarySources& dictionaries, std::string_view source, bool collect_bindings)
{
    try {
        if (input.size() > 1024 * 1024) {
            throw Failure{0, UI_FLECK_LIMIT, "Fleck file exceeds 1 MiB"};
        }
        for (std::size_t i = 0; i < input.size(); ++i) {
            const auto byte = static_cast<unsigned char>(input[i]);
            if (byte < 32 && !space(input[i])) {
                throw Failure{i, UI_FLECK_SYNTAX, "Invalid control character"};
            }
        }
        try {
            (void)utf8_text::decode(input);
        } catch (const std::range_error&) {
            throw Failure{0, UI_FLECK_SYNTAX, "Invalid UTF-8"};
        }
        Parser parser(input);
        size_t imported = 0;
        parser.dictionaries = &dictionaries;
        parser.imported_bytes = &imported;
        parser.source = source;
        parser.collect_bindings = collect_bindings;
        page = parser.document();
        diagnostic = {};
        return true;
    } catch (const ui_fleck_diagnostic& external) {
        diagnostic = external;
        return false;
    } catch (const Failure& error) {
        report(input, error.offset, error.code, error.message, diagnostic);
        return false;
    }
}
}


bool fleck::valid_model_name(std::string_view name)
{
    if (name.size() > max_model_name) return false;
    const std::string_view separator = name.find(':') == name.npos ? "." : "::";
    for (;;) {
        const auto end = name.find(separator);
        const auto part = name.substr(0, end);
        if (part.empty() || !letter(part.front()) || !std::all_of(part.begin(), part.end(), [](char ch) {
            return letter(ch) || (ch >= '0' && ch <= '9');
        })) return false;
        if (end == name.npos) return true;
        name.remove_prefix(end + separator.size());
    }
}

bool fleck::valid_binding_name(std::string_view name)
{
    return !name.empty() && name.size() <= 64 && letter(name.front()) &&
        std::all_of(name.begin(), name.end(), name_char);
}

docking::Theme docking::parse_theme(std::string_view text, ui_fleck_diagnostic& diagnostic)
{
    diagnostic = {};
    try {
        if (text.size() > 1024 * 1024) { throw fleck::Failure{0, UI_FLECK_LIMIT, "Theme exceeds 1 MiB"}; }
        (void)utf8_text::decode(text);
        for (const unsigned char ch : text) { if (ch < 32 && ch != '\t' && ch != '\r' && ch != '\n') { throw fleck::Failure{0, UI_FLECK_SYNTAX, "Invalid theme character"}; } }
        return fleck::Parser(text).theme_document();
    } catch (const fleck::Failure& error) {
        fleck::report(text, error.offset, error.code, error.message, diagnostic);
        throw std::range_error(error.message);
    }
}

