"""Generate the public built-in Fleck type catalog from fleckc --schema.

The native parser's property contract is the source of truth for built-in tags.
Custom properties are declared in application code, never in this generator.
"""
import argparse
import json
import os
from pathlib import Path

parser = argparse.ArgumentParser()
parser.add_argument("schema", type=Path)
parser.add_argument("--output", type=Path, default=Path(__file__).resolve().parents[2] / "bindings/csharp/Elements.cs")
parser.add_argument("--native-output", type=Path, default=Path(__file__).resolve().parents[2] / "include/sunfleck")
parser.add_argument("--catalog-output", type=Path, default=Path(__file__).resolve().parents[2] / "bindings/types")
args = parser.parse_args()
schema = json.loads(args.schema.read_text(encoding="utf-8"))
repository = Path(__file__).resolve().parents[2]
component_files = {'c': repository/'include/sunfleck/component_attributes.h',
                   'cpp': repository/'include/sunfleck/components.hpp',
                   'csharp': repository/'bindings/csharp/Components.cs'}
component_attributes = {}
for language, file in component_files.items():
    source_lines = file.read_text(encoding='utf-8').splitlines()
    component_attributes[language] = []
    for name, declaring in [('DataContext','FrameworkElement'), ('Template','Control')]:
        matches = [i+1 for i,line in enumerate(source_lines) if (name+'Property' in line and '=' in line) or name+'Property{' in line]
        assert len(matches)==1, (file, name, matches)
        component_attributes[language].append(dict(name=name,source=Path(os.path.relpath(file,args.catalog_output)).as_posix(),line=matches[0],
                                                   declaringType=({'c': 'ui_framework_element' if declaring == 'FrameworkElement' else 'ui_control',
                                                                  'cpp': 'sunfleck::'+declaring,
                                                                  'csharp': 'Sunfleck.'+declaring}[language])))

# Share the property declaration across descendants. Only the runtime default
# for command text alignment varies. ToggleButton has Padding but no children.
common_names = ("Style", "DataContext", "Id", "IsEnabled", "Visibility", "LayoutTransform", "RenderTransform", "RenderTransformOrigin", "Opacity", "IsFocusScope", "TabIndex", "IsTabStop", "ClipToBounds", "IsHitTestVisible", "FontFamily", "FontSize", "FontWeight", "FontStyle", "FontStretch", "Foreground", "TextAlignment", "TextWrapping", "TextTrimming", "LineHeight", "TextDecorations", "FlowDirection", "Height", "Width", "MinWidth", "MaxWidth", "MinHeight", "MaxHeight", "Margin", "HorizontalAlignment", "VerticalAlignment", "Weight", "Dock", "Grid.Row", "Grid.Column", "Grid.RowSpan", "Grid.ColumnSpan", "Panel.ZIndex", "Canvas.Left", "Canvas.Top")
layout_names = ("Spacing", "Padding")
shared = {name: next(a for a in schema["elements"][0]["attributes"] if a["name"] == name)
          for name in common_names + layout_names}
for element in schema["elements"]:
    attrs = {a["name"]: a for a in element["attributes"]}
    for name in common_names:
        expected = shared[name]
        if name == "TextAlignment" and element["name"] in ("Button", "ToggleButton"):
            expected = dict(expected, defaultValue="Center")
        assert attrs.get(name) == expected, (element["name"], name)
    if element["name"] in ("ToggleButton","CheckBox"):
        assert attrs.get("Padding") == shared["Padding"] and "Spacing" not in attrs
        continue
    if any(name in attrs for name in layout_names):
        for name in layout_names:
            assert attrs.get(name) == shared[name], (element["name"], name)

# Abstract contracts have no native node kind. Only move a property when every
# concrete descendant exposes the same type and binding contract.
families = [
    ("ButtonBase", "VisualElement", ("Button","ToggleButton","CheckBox"),
     "Text Command CommandParameter CommandMode Template Padding Icon Appearance AccessibleName ToolTip Overflow CornerRadius CornerMode"),
    ("CheckableBase", "VisualElement", ("RadioButton","Switch"), "Text Command CommandParameter CommandMode Template Value IsChecked"),
    ("RangeBase", "VisualElement", ("SpinBox","ProgressBar","Slider"), "Minimum Maximum Template"),
    ("TextBoxBase", "VisualElement", ("TextBox","PasswordBox"),
     "Text AllowDrop Command CommandParameter CommandMode Template CornerRadius CornerMode"),
    ("ItemsControlBase", "LayoutElement", ("ItemsControl","ListView","ComboBox","TabView","TreeView","DataGrid","MenuBar","ToolBar","NavigationView"),
     "ItemsSource ItemModel ItemContainerStyle"),
    ("Selector", "ItemsControlBase", ("ListView","ComboBox","TabView","NavigationView"),
     "Value SelectedIndex SelectedItem SelectedValue SelectedValuePath IsSynchronizedWithCurrentItem Command CommandParameter CommandMode"),
]
by_name = {e["name"]:{a["name"]:a for a in e["attributes"]} for e in schema["elements"]}
bases, inherited, family_attrs = {}, {}, {}
for cls, base, descendants, fields in families:
    family_attrs[cls] = [by_name[descendants[0]][key] for key in fields.split()]
    for name in descendants:
        bases[name] = cls
        for declaration in family_attrs[cls]:
            prop = declaration["name"]
            actual = by_name[name][prop]
            # Keep the original integer RangeBase contract available to older
            # callers. Slider supplies double descriptors for its two bounds.
            if name == "Slider" and prop in ("Minimum", "Maximum") and actual["type"] == "number":
                continue
            assert all(declaration.get(k)==actual.get(k) for k in ("type","binding","twoWay","defaultMode","aliasOf")), (cls,name,prop)
            inherited[name,prop] = cls
bases["CheckBox"] = "ToggleButton"

def parent(group, element):
    if group: return None
    if element["name"] in bases: return bases[element["name"]]
    return "LayoutElement" if any(a["name"] == "Spacing" for a in element["attributes"]) else "VisualElement"

def owner(group, attr, cls):
    if not group and attr in common_names: return "VisualElement"
    if not group and (cls,attr) in inherited: return inherited[cls,attr]
    if not group and cls == "Button" and attr == "Spacing": return cls
    if not group and cls == "CheckBox" and attr in toggle_names: return "ToggleButton"
    if not group and attr in layout_names and cls != "ToggleButton": return "LayoutElement"
    return cls

def native_name(attribute):
    if attribute["name"] == "SelectedValue": return "SelectedItem"
    return attribute.get("aliasOf",attribute["name"])

def mutable(attribute):
    return attribute.get("binding",False) or bool(attribute.get("propertyFlags",0))

lines = ["// Generated by tools/development/generate-element-types.py from fleckc --schema.",
         "// Checked into source so F12 works before building an application.",
         "#nullable enable", "namespace Sunfleck.Elements;", ""]
cs_locations = {}
def cs_property(attribute, declaring):
    attr = attribute["name"]; kind = attribute["type"]
    cs = {"integer":"int", "length":"Length", "point":"Point", "matrix":"Matrix", "number":"double", "bool":"bool", "command":"Command?", "model":"PropertyModel?", "color":"Color", "thickness":"Thickness", "cornerRadius":"CornerRadius", "cornerMode":"CornerMode", "visibility":"Visibility", "expandDirection":"ExpandDirection", "fontWeight":"FontWeight", "fontStyle":"FontStyle", "fontStretch":"FontStretch", "flowDirection":"FlowDirection", "textDecorations":"TextDecorations", "textTrimming":"TextTrimming", "textWrapping":"TextWrapping", "textAlignment":"TextAlignment"}.get(kind,"string")
    bind = attribute.get("binding", False); mode = attribute.get("defaultMode", "OneWay")
    if attr == "IsChecked" and declaring == "ToggleButton": cs = "bool?"
    if attr in ("CommandParameter", "SelectedValue"): cs = "object?"
    if attr == "Severity": cs = "InfoSeverity"
    target = "PropertyTarget." + native_name(attribute) if mutable(attribute) else "null"
    cs_locations[(declaring, attr)] = len(lines) + 1
    slider_bound = declaring == "Slider" and attr in ("Minimum", "Maximum")
    modifier = "new " if slider_bound or (attr == "DataContext" and declaring == "VisualElement") else ""
    lines.append(f'    public {modifier}static readonly ElementProperty<{cs}> {attr.replace(".", "")}Property = new("{attr}", {target}, PropertyBindingMode.{mode});')
    if attr == "IsSynchronizedWithCurrentItem":
        lines.append("    public bool IsSynchronizedWithCurrentItem { get => Node.IsSynchronizedWithCurrentItem; set => Node.IsSynchronizedWithCurrentItem = value; }")
        return
    if bind and attr in ("SelectedValue", "Height", "Width", "MinWidth", "MaxWidth", "MinHeight", "MaxHeight", "Margin", "HorizontalAlignment", "VerticalAlignment"):
        return
    if mutable(attribute) and attr != "Command":
        if attribute.get("legacy"):
            lines.append("    [global::System.ComponentModel.EditorBrowsable(global::System.ComponentModel.EditorBrowsableState.Never)]")
        lines.append(f"    public {'new ' if slider_bound else ''}{cs} {attr} {{ get => GetValue({attr}Property); set => SetValue({attr}Property, value); }}")
    elif bind:
        lines.append("    public void SetCommand(Command? command) => SetValue(CommandProperty, command);")

for cls, base, names in [("VisualElement", "global::Sunfleck.FrameworkElement", common_names),
                         ("LayoutElement", "VisualElement", layout_names)]:
    lines += [f"public abstract class {cls} : {base}", "{", f"    protected {cls}(Node node) : base(node) {{ }}"]
    for name in names: cs_property(shared[name], cls)
    lines += ["}", ""]

for cls, base, _, _ in families:
    lines += [f"public abstract class {cls} : {base}", "{", f"    protected {cls}(Node node) : base(node) {{ }}"]
    for attribute in family_attrs[cls]: cs_property(attribute, cls)
    lines += ["}", ""]
catalog = []
legacy_elements = schema.get("legacyElements", [])
visual_elements = sorted(schema["elements"] + legacy_elements, key=lambda element: element["kind"])
# Emit the base before its derived type for C++ and declaration lookups.
toggle = next(e for e in visual_elements if e["name"] == "ToggleButton")
toggle_names = {a["name"] for a in toggle["attributes"]}
check_box = next(e for e in visual_elements if e["name"] == "CheckBox")
visual_elements.remove(check_box)
visual_elements.insert(visual_elements.index(toggle) + 1, check_box)
legacy_names = {element["name"] for element in legacy_elements}
groups = [("", visual_elements), ("Document", schema["documents"]), ("Theme", schema["templateElements"]["elements"])]
for group, definitions in groups:
    for element in definitions:
        name = element["name"]; class_name = group + name
        base = parent(group, element) or "global::Sunfleck.FrameworkElement"
        class_line = len(lines) + 1
        modifier = "" if class_name == "ToggleButton" else "sealed "
        lines += [f"public {modifier}class {class_name} : {base}", "{"]
        if not group:
            lines += [f"    public {class_name}(Node node) : base(node) {{ }}",
                      f"    public {class_name}(App app) : base(app.CreateNode(NodeKind.{name})) {{ }}"]
        props = []
        for attribute in element["attributes"]:
            attr = attribute["name"]; declaring = owner(group, attr, class_name)
            if declaring == class_name: cs_property(attribute, declaring)
            props.append((attr, attribute["type"], attribute.get("binding",False), attribute.get("twoWay",False),
                          attribute.get("defaultMode","OneWay"), cs_locations[(declaring, attr)]))
        lines += ["}", ""]
        if group or name not in legacy_names:
            catalog.append((group,name,class_name,class_line,props))
lines += ["/// <summary>Code declaration locations for the shared language service. No element instances are constructed.</summary>",
          "public static class BuiltInElementTypes", "{",
          "    public sealed record Property(string Name, string Kind, bool Bindable, bool TwoWay, string Mode, int Line);",
          "    public sealed record Element(string Group, string Name, Type Type, int Line, Property[] Properties);",
          "    public static string SourceFile { get; } = Source();",
          "    private static string Source([System.Runtime.CompilerServices.CallerFilePath] string file = \"\") => file;",
          "    public static IReadOnlyList<Element> All { get; } = new Element[]", "    {"]
for group,name,cls,line,props in catalog:
    lines += [f'        new("{group}", "{name}", typeof({cls}), {line}, new Property[] {{']
    for attr,kind,bind,two,mode,pline in props:
        lines += [f'            new("{attr}", "{kind}", {str(bind).lower()}, {str(two).lower()}, "{mode}", {pline}),']
    lines += ["        }),"]
lines += ["    };", "    public sealed record ComponentAttribute(string Name, string File, int Line);",
          "    public static IReadOnlyList<ComponentAttribute> ComponentAttributes { get; } = new ComponentAttribute[]", "    {"]
for attribute in component_attributes['csharp']:
    lines.append(f'        new("{attribute["name"]}", "Components.cs", {attribute["line"]}),')
lines += ["    };", "}", ""]
args.output.write_bytes("\n".join(lines).encode("utf-8"))

# Public native declarations and navigation maps come from the same schema.
# Non-bindable Fleck attributes remain descriptors, not invented runtime setters.
args.native_output.mkdir(parents=True, exist_ok=True)
args.catalog_output.mkdir(parents=True, exist_ok=True)
c = ['// Generated from fleckc --schema. Do not edit.', '#pragma once',
     '#include <sunfleck/component_attributes.h>', '',
     'typedef struct ui_element_property {',
     '    const char *name, *schema_type;',
     '    ui_value_kind kind;',
     '    uint32_t bindable, two_way;',
     '    ui_property target;',
     '    ui_binding_mode mode;',
     '} ui_element_property;', '',
     'static inline ui_result ui_element_bind(ui_node *node, const ui_element_property *property,',
     '    ui_model *model, const char *path, ui_binding_mode mode) {',
     '    if (!property || !property->bindable) { return UI_ERROR_INVALID_ARGUMENT; }',
     '    ui_binding_options options = {sizeof(options), 1, property->target, path,',
     '        mode == UI_BIND_DEFAULT ? property->mode : mode, UI_UPDATE_PROPERTY_CHANGED, ""};',
     '    return ui_node_bind_property(node, model, &options);', '}', '']
cpp = ['// Generated from fleckc --schema. Do not edit.', '#pragma once',
       '#include <sunfleck/components.hpp>', '', 'namespace sunfleck::elements {',
       'template<class T> struct ElementProperty {',
       '    using value_type = T;',
       '    const char *name, *schema_type;',
       '    bool bindable, two_way;',
       '    ui_property target;',
       '    ui_binding_mode mode;', '};', '',
       'class Element : public sunfleck::FrameworkElement {', 'public:',
       '    explicit Element(Node node) : FrameworkElement(node, nullptr) {}',
       '    template<class T> void bind(const ElementProperty<T>& property, PropertyModel& model,',
       '        const char *path, ui_binding_mode mode = UI_BIND_DEFAULT) {',
       '        if (!property.bindable) { throw Error(UI_ERROR_INVALID_ARGUMENT); }',
       '        model.bind(node(), property.target, path, mode == UI_BIND_DEFAULT ? property.mode : mode);',
       '    }',
       '    template<class T> BindingExpression bind(const ElementProperty<T>& property, const Binding& binding) {',
       '        if (!property.bindable) { throw Error(UI_ERROR_INVALID_ARGUMENT); }',
       '        return binding.attach(node(), property.target, property.mode);',
       '    }',
       '    template<class T> BindingExpression bind(const ElementProperty<T>& property, const PriorityBinding& binding) {',
       '        if (!property.bindable) { throw Error(UI_ERROR_INVALID_ARGUMENT); }',
       '        return binding.attach(node(), property.target);',
       '    }', '};', '']
c_locations = {}; cpp_locations = {}
def native_property(attr, declaring):
    prop = attr['name']; kind = attr['type']; bind = attr.get('binding',False); two = attr.get('twoWay',False)
    mode = {'OneWay':'UI_BIND_ONE_WAY','OneTime':'UI_BIND_ONE_TIME','TwoWay':'UI_BIND_TWO_WAY'}[attr.get('defaultMode','OneWay')]
    target = {'Minimum':'UI_PROPERTY_MINIMUM','Maximum':'UI_PROPERTY_MAXIMUM','SmallChange':'UI_PROPERTY_SMALL_CHANGE',
              'IsReadOnly':'UI_PROPERTY_IS_READ_ONLY','MaxLength':'UI_PROPERTY_MAX_LENGTH',
              'Severity':'UI_PROPERTY_SEVERITY','OverlayOpacity':'UI_PROPERTY_OVERLAY_OPACITY','IsTextSelectionEnabled':'UI_PROPERTY_IS_TEXT_SELECTION_ENABLED',
              'X1':'UI_PROPERTY_X1','X2':'UI_PROPERTY_X2','Y1':'UI_PROPERTY_Y1','Y2':'UI_PROPERTY_Y2','Fill':'UI_PROPERTY_FILL',
              'Data':'UI_PROPERTY_DATA','Stroke':'UI_PROPERTY_STROKE','StrokeThickness':'UI_PROPERTY_STROKE_THICKNESS','Text':'UI_PROPERTY_TEXT','Content':'UI_PROPERTY_CONTENT','IsEnabled':'UI_PROPERTY_IS_ENABLED','Value':'UI_PROPERTY_VALUE','Command':'UI_PROPERTY_COMMAND','Height':'UI_PROPERTY_HEIGHT','Width':'UI_PROPERTY_WIDTH','MinWidth':'UI_PROPERTY_MIN_WIDTH','MaxWidth':'UI_PROPERTY_MAX_WIDTH','MinHeight':'UI_PROPERTY_MIN_HEIGHT','MaxHeight':'UI_PROPERTY_MAX_HEIGHT','Margin':'UI_PROPERTY_MARGIN','HorizontalAlignment':'UI_PROPERTY_HORIZONTAL_ALIGNMENT','VerticalAlignment':'UI_PROPERTY_VERTICAL_ALIGNMENT','Spacing':'UI_PROPERTY_SPACING','Padding':'UI_PROPERTY_PADDING','Weight':'UI_PROPERTY_WEIGHT','Source':'UI_PROPERTY_SOURCE','Icon':'UI_PROPERTY_ICON','Appearance':'UI_PROPERTY_APPEARANCE','AccessibleName':'UI_PROPERTY_ACCESSIBLE_NAME','ToolTip':'UI_PROPERTY_TOOL_TIP','Overflow':'UI_PROPERTY_OVERFLOW','IsThreeState':'UI_PROPERTY_IS_THREE_STATE','IsEqualWidth':'UI_PROPERTY_IS_EQUAL_WIDTH','ItemsSource':'UI_PROPERTY_ITEMS_SOURCE','CommandParameter':'UI_PROPERTY_COMMAND_PARAMETER','SelectedItem':'UI_PROPERTY_SELECTED_ITEM','SelectedItems':'UI_PROPERTY_SELECTED_ITEMS','DataContext':'UI_PROPERTY_DATA_CONTEXT','Background':'UI_PROPERTY_BACKGROUND','BorderBrush':'UI_PROPERTY_BORDER_BRUSH','BorderThickness':'UI_PROPERTY_BORDER_THICKNESS','CornerRadius':'UI_PROPERTY_CORNER_RADIUS','CornerMode':'UI_PROPERTY_CORNER_MODE','ChildCornerMode':'UI_PROPERTY_CHILD_CORNER_MODE','Header':'UI_PROPERTY_HEADER','IsExpanded':'UI_PROPERTY_IS_EXPANDED','ExpandDirection':'UI_PROPERTY_EXPAND_DIRECTION','AcceptsReturn':'UI_PROPERTY_ACCEPTS_RETURN','PlaceholderText':'UI_PROPERTY_PLACEHOLDER_TEXT','IsClearButtonEnabled':'UI_PROPERTY_IS_CLEAR_BUTTON_ENABLED','Visibility':'UI_PROPERTY_VISIBILITY','LayoutTransform':'UI_PROPERTY_LAYOUT_TRANSFORM','RenderTransform':'UI_PROPERTY_RENDER_TRANSFORM','RenderTransformOrigin':'UI_PROPERTY_RENDER_TRANSFORM_ORIGIN','Opacity':'UI_PROPERTY_OPACITY','IsFocusScope':'UI_PROPERTY_IS_FOCUS_SCOPE','TabIndex':'UI_PROPERTY_TAB_INDEX','IsTabStop':'UI_PROPERTY_IS_TAB_STOP','ClipToBounds':'UI_PROPERTY_CLIP_TO_BOUNDS','IsHitTestVisible':'UI_PROPERTY_IS_HIT_TEST_VISIBLE','FontFamily':'UI_PROPERTY_FONT_FAMILY','FontSize':'UI_PROPERTY_FONT_SIZE','FontWeight':'UI_PROPERTY_FONT_WEIGHT','FontStyle':'UI_PROPERTY_FONT_STYLE','FontStretch':'UI_PROPERTY_FONT_STRETCH','Foreground':'UI_PROPERTY_FOREGROUND','TextAlignment':'UI_PROPERTY_TEXT_ALIGNMENT','TextWrapping':'UI_PROPERTY_TEXT_WRAPPING','TextTrimming':'UI_PROPERTY_TEXT_TRIMMING','LineHeight':'UI_PROPERTY_LINE_HEIGHT','TextDecorations':'UI_PROPERTY_TEXT_DECORATIONS','FlowDirection':'UI_PROPERTY_FLOW_DIRECTION'}[native_name(attr)] if mutable(attr) else 'UI_PROPERTY_TEXT'
    value = {'integer':'UI_VALUE_INT','length':'UI_VALUE_LENGTH','matrix':'UI_VALUE_MATRIX','point':'UI_VALUE_POINT','number':'UI_VALUE_DOUBLE','bool':'UI_VALUE_BOOL','command':'UI_VALUE_COMMAND','model':'UI_VALUE_MODEL','color':'UI_VALUE_COLOR','thickness':'UI_VALUE_THICKNESS','cornerRadius':'UI_VALUE_CORNER_RADIUS','cornerMode':'UI_VALUE_ENUM','visibility':'UI_VALUE_ENUM','expandDirection':'UI_VALUE_ENUM','fontWeight':'UI_VALUE_ENUM','fontStyle':'UI_VALUE_ENUM','fontStretch':'UI_VALUE_ENUM','flowDirection':'UI_VALUE_ENUM','textDecorations':'UI_VALUE_ENUM','textTrimming':'UI_VALUE_ENUM','textWrapping':'UI_VALUE_ENUM','textAlignment':'UI_VALUE_ENUM'}.get(kind,'UI_VALUE_STRING')
    native = {'integer':'int','length':'ui_length','matrix':'ui_matrix','point':'ui_point','number':'double','bool':'bool','command':'ui_command *','model':'ui_model *','color':'ui_color','thickness':'ui_thickness','cornerRadius':'ui_corner_radius','cornerMode':'ui_corner_mode','visibility':'ui_visibility','expandDirection':'ui_expand_direction','fontWeight':'ui_font_weight','fontStyle':'ui_font_style','fontStretch':'ui_font_stretch','flowDirection':'ui_flow_direction','textDecorations':'ui_text_decorations','textTrimming':'ui_text_trimming','textWrapping':'ui_text_wrapping','textAlignment':'ui_text_alignment'}.get(kind,'std::string')
    if prop == "Severity": value,native = "UI_VALUE_ENUM","ui_info_severity"
    if prop in ("CommandParameter", "SelectedValue"): value,native = "UI_VALUE_MODEL","ui_binding_value"
    c_locations[(declaring,prop)] = len(c)+1; cpp_locations[(declaring,prop)] = len(cpp)+1
    c.append(f'static const ui_element_property ui_{declaring}_{prop.replace(".", "")}Property = {{"{prop}", "{kind}", {value}, {int(bind)}, {int(two)}, {target}, {mode}}};')
    cpp.append(f'    inline static constexpr ElementProperty<{native}> {prop.replace(".", "")}Property{{"{prop}", "{kind}", {str(bind).lower()}, {str(two).lower()}, {target}, {mode}}};')

for cls, base, names in [("VisualElement", "Element", common_names), ("LayoutElement", "VisualElement", layout_names)]:
    fields = 'ui_framework_element base; ui_node *node;' if cls == 'VisualElement' else 'ui_VisualElement base;'
    c += [f'typedef struct ui_{cls} {{ {fields} }} ui_{cls};']
    cpp += [f'class {cls} : public {base} {{', 'public:', f'    using {base}::{base};']
    for name in names: native_property(shared[name], cls)
    if cls == 'LayoutElement':
        c += [f'#define ui_LayoutElement_{name.replace(".", "")}Property ui_VisualElement_{name.replace(".", "")}Property' for name in common_names]
    c += ['']; cpp += ['};','']
for cls, base, _, _ in families:
    c += [f'typedef struct ui_{cls} {{ ui_{base} base; }} ui_{cls};']
    cpp += [f'class {cls} : public {base} {{','public:',f'    using {base}::{base};']
    for attr in family_attrs[cls]: native_property(attr,cls)
    c += ['']; cpp += ['};','']
maps = {'c': [], 'cpp': [], 'csharp': []}
for group, definitions in groups:
    for element in definitions:
        name = element['name']; cls = group + name; base = parent(group, element)
        c_name = 'ui_' + cls
        c_entry = dict(group=group, name=name, className=c_name, line=len(c)+1, properties=[])
        cpp_entry = dict(group=group, name=name, className='sunfleck::elements::'+cls, line=len(cpp)+1, properties=[])
        # Preserve the C struct layout and field path (base.node).
        c_base = ('LayoutElement' if any(a['name']=='Spacing' for a in element['attributes']) else 'VisualElement') if not group else None
        if not group:
            c_entry['baseType']='ui_'+c_base
            cpp_entry['baseType']='sunfleck::elements::'+base
        fields = f'ui_{c_base} base;' if c_base else 'ui_framework_element base; ui_node *node;'
        c += [f'typedef struct {c_name} {{ {fields} }} {c_name};']
        cpp_base = base or 'Element'
        cpp += [f'class {cls} : public {cpp_base} {{', 'public:', f'    using {cpp_base}::{cpp_base};']
        if not group:
            visual = 'base.base' if c_base == 'LayoutElement' else 'base'
            c += [f'static inline ui_node *{c_name}_node(const {c_name} *element) {{ return element ? element->{visual}.node : NULL; }}',
                  f'static inline ui_result {c_name}_create(ui_app *app, {c_name} *out) {{',
                  '    if (!out) { return UI_ERROR_INVALID_ARGUMENT; }',
                  f'    out->{visual}.base.component = NULL; out->{visual}.node = NULL;',
                  f'    return ui_node_create(app, (ui_node_kind){element["kind"]}, &out->{visual}.node);', '}']
            cpp += [f'    explicit {cls}(App& app) : {cpp_base}(app.createNode(static_cast<ui_node_kind>({element["kind"]}))) {{}}']
            if cls in ('ToggleButton','RadioButton','Switch'):
                cpp += ['    bool isChecked() const { return node().value() == 1; }',
                        '    void setChecked(bool checked) const { node().setValue(checked ? 1u : 0u); }']
            if cls == 'ToggleButton':
                cpp += ['    bool isIndeterminate() const { return node().value() == 2; }',
                        '    void setIndeterminate() const { node().setValue(2); }']
        for attr in element['attributes']:
            prop = attr['name']; declaring = owner(group, prop, cls)
            if declaring == cls: native_property(attr, declaring)
            else: c += [f'#define {c_name}_{prop.replace(".", "")}Property ui_{declaring}_{prop.replace(".", "")}Property']
            c_entry['properties'].append(dict(name=prop,line=c_locations[(declaring,prop)],declaringType='ui_'+declaring))
            cpp_entry['properties'].append(dict(name=prop,line=cpp_locations[(declaring,prop)],declaringType='sunfleck::elements::'+declaring))
        c += ['']; cpp += ['};','']
        if group or name not in legacy_names:
            maps['c'].append(c_entry); maps['cpp'].append(cpp_entry)
cpp += ['} // namespace sunfleck::elements', '']
for group,name,cls,line,props in catalog:
    maps['csharp'].append(dict(group=group,name=name,className='Sunfleck.Elements.'+cls,line=line,
                              properties=[dict(name=a,line=l,declaringType='Sunfleck.Elements.'+owner(group,a,cls)) for a,k,b,t,m,l in props]))
for entry in maps['csharp']:
    if not entry['group']:
        name = entry['name']
        entry['baseType'] = 'Sunfleck.Elements.'+bases.get(name,'LayoutElement' if 'Spacing' in by_name[name] else 'VisualElement')
sources = {'c':args.native_output/'elements.h', 'cpp':args.native_output/'elements.hpp', 'csharp':args.output}
sources['c'].write_text('\n'.join(c),encoding='utf-8')
sources['cpp'].write_text('\n'.join(cpp),encoding='utf-8')
for lang, entries in maps.items():
    manifest = dict(version=1,language=lang,source=Path(os.path.relpath(sources[lang],args.catalog_output)).as_posix(),types=entries,componentAttributes=component_attributes[lang])
    (args.catalog_output/(lang+'.json')).write_text(json.dumps(manifest,indent=2)+'\n',encoding='utf-8')
