// Generated from fleckc --schema. Do not edit.
#pragma once
#include <sunfleck/components.hpp>

namespace sunfleck::elements {
template<class T> struct ElementProperty {
    using value_type = T;
    const char *name, *schema_type;
    bool bindable, two_way;
    ui_property target;
    ui_binding_mode mode;
};

class Element : public sunfleck::FrameworkElement {
public:
    explicit Element(Node node) : FrameworkElement(node, nullptr) {}
    template<class T> void bind(const ElementProperty<T>& property, PropertyModel& model,
        const char *path, ui_binding_mode mode = UI_BIND_DEFAULT) {
        if (!property.bindable) { throw Error(UI_ERROR_INVALID_ARGUMENT); }
        model.bind(node(), property.target, path, mode == UI_BIND_DEFAULT ? property.mode : mode);
    }
    template<class T> BindingExpression bind(const ElementProperty<T>& property, const Binding& binding) {
        if (!property.bindable) { throw Error(UI_ERROR_INVALID_ARGUMENT); }
        return binding.attach(node(), property.target, property.mode);
    }
    template<class T> BindingExpression bind(const ElementProperty<T>& property, const PriorityBinding& binding) {
        if (!property.bindable) { throw Error(UI_ERROR_INVALID_ARGUMENT); }
        return binding.attach(node(), property.target);
    }
};

class VisualElement : public Element {
public:
    using Element::Element;
    inline static constexpr ElementProperty<std::string> StyleProperty{"Style", "string", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<ui_model *> DataContextProperty{"DataContext", "model", true, false, UI_PROPERTY_DATA_CONTEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<std::string> IdProperty{"Id", "string", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<bool> IsEnabledProperty{"IsEnabled", "bool", true, false, UI_PROPERTY_IS_ENABLED, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<ui_visibility> VisibilityProperty{"Visibility", "visibility", true, false, UI_PROPERTY_VISIBILITY, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<ui_matrix> LayoutTransformProperty{"LayoutTransform", "matrix", true, false, UI_PROPERTY_LAYOUT_TRANSFORM, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<ui_matrix> RenderTransformProperty{"RenderTransform", "matrix", true, false, UI_PROPERTY_RENDER_TRANSFORM, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<ui_point> RenderTransformOriginProperty{"RenderTransformOrigin", "point", true, false, UI_PROPERTY_RENDER_TRANSFORM_ORIGIN, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<double> OpacityProperty{"Opacity", "number", true, false, UI_PROPERTY_OPACITY, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<bool> IsFocusScopeProperty{"IsFocusScope", "bool", true, false, UI_PROPERTY_IS_FOCUS_SCOPE, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<int> TabIndexProperty{"TabIndex", "integer", true, false, UI_PROPERTY_TAB_INDEX, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<bool> IsTabStopProperty{"IsTabStop", "bool", true, false, UI_PROPERTY_IS_TAB_STOP, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<bool> ClipToBoundsProperty{"ClipToBounds", "bool", true, false, UI_PROPERTY_CLIP_TO_BOUNDS, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<bool> IsHitTestVisibleProperty{"IsHitTestVisible", "bool", true, false, UI_PROPERTY_IS_HIT_TEST_VISIBLE, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<std::string> FontFamilyProperty{"FontFamily", "string", true, false, UI_PROPERTY_FONT_FAMILY, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<double> FontSizeProperty{"FontSize", "number", true, false, UI_PROPERTY_FONT_SIZE, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<ui_font_weight> FontWeightProperty{"FontWeight", "fontWeight", true, false, UI_PROPERTY_FONT_WEIGHT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<ui_font_style> FontStyleProperty{"FontStyle", "fontStyle", true, false, UI_PROPERTY_FONT_STYLE, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<ui_font_stretch> FontStretchProperty{"FontStretch", "fontStretch", true, false, UI_PROPERTY_FONT_STRETCH, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<ui_color> ForegroundProperty{"Foreground", "color", true, false, UI_PROPERTY_FOREGROUND, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<ui_text_alignment> TextAlignmentProperty{"TextAlignment", "textAlignment", true, false, UI_PROPERTY_TEXT_ALIGNMENT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<ui_text_wrapping> TextWrappingProperty{"TextWrapping", "textWrapping", true, false, UI_PROPERTY_TEXT_WRAPPING, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<ui_text_trimming> TextTrimmingProperty{"TextTrimming", "textTrimming", true, false, UI_PROPERTY_TEXT_TRIMMING, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<double> LineHeightProperty{"LineHeight", "number", true, false, UI_PROPERTY_LINE_HEIGHT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<ui_text_decorations> TextDecorationsProperty{"TextDecorations", "textDecorations", true, false, UI_PROPERTY_TEXT_DECORATIONS, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<ui_flow_direction> FlowDirectionProperty{"FlowDirection", "flowDirection", true, false, UI_PROPERTY_FLOW_DIRECTION, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<ui_length> HeightProperty{"Height", "length", true, false, UI_PROPERTY_HEIGHT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<ui_length> WidthProperty{"Width", "length", true, false, UI_PROPERTY_WIDTH, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<ui_length> MinWidthProperty{"MinWidth", "length", true, false, UI_PROPERTY_MIN_WIDTH, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<ui_length> MaxWidthProperty{"MaxWidth", "length", true, false, UI_PROPERTY_MAX_WIDTH, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<ui_length> MinHeightProperty{"MinHeight", "length", true, false, UI_PROPERTY_MIN_HEIGHT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<ui_length> MaxHeightProperty{"MaxHeight", "length", true, false, UI_PROPERTY_MAX_HEIGHT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<ui_thickness> MarginProperty{"Margin", "thickness", true, false, UI_PROPERTY_MARGIN, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<std::string> HorizontalAlignmentProperty{"HorizontalAlignment", "string", true, false, UI_PROPERTY_HORIZONTAL_ALIGNMENT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<std::string> VerticalAlignmentProperty{"VerticalAlignment", "string", true, false, UI_PROPERTY_VERTICAL_ALIGNMENT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<int> WeightProperty{"Weight", "integer", true, false, UI_PROPERTY_WEIGHT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<std::string> DockProperty{"Dock", "string", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<int> GridRowProperty{"Grid.Row", "integer", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<int> GridColumnProperty{"Grid.Column", "integer", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<int> GridRowSpanProperty{"Grid.RowSpan", "integer", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<int> GridColumnSpanProperty{"Grid.ColumnSpan", "integer", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<int> PanelZIndexProperty{"Panel.ZIndex", "integer", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<double> CanvasLeftProperty{"Canvas.Left", "number", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<double> CanvasTopProperty{"Canvas.Top", "number", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
};

class LayoutElement : public VisualElement {
public:
    using VisualElement::VisualElement;
    inline static constexpr ElementProperty<double> SpacingProperty{"Spacing", "number", true, false, UI_PROPERTY_SPACING, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<double> PaddingProperty{"Padding", "number", true, false, UI_PROPERTY_PADDING, UI_BIND_ONE_WAY};
};

class ButtonBase : public VisualElement {
public:
    using VisualElement::VisualElement;
    inline static constexpr ElementProperty<std::string> TextProperty{"Text", "string", true, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<ui_command *> CommandProperty{"Command", "command", true, false, UI_PROPERTY_COMMAND, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<ui_binding_value> CommandParameterProperty{"CommandParameter", "object", true, false, UI_PROPERTY_COMMAND_PARAMETER, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<std::string> CommandModeProperty{"CommandMode", "string", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<std::string> TemplateProperty{"Template", "string", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<double> PaddingProperty{"Padding", "number", true, false, UI_PROPERTY_PADDING, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<std::string> IconProperty{"Icon", "string", true, false, UI_PROPERTY_ICON, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<std::string> AppearanceProperty{"Appearance", "string", true, false, UI_PROPERTY_APPEARANCE, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<std::string> AccessibleNameProperty{"AccessibleName", "string", true, false, UI_PROPERTY_ACCESSIBLE_NAME, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<std::string> ToolTipProperty{"ToolTip", "string", true, false, UI_PROPERTY_TOOL_TIP, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<std::string> OverflowProperty{"Overflow", "string", true, false, UI_PROPERTY_OVERFLOW, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<ui_corner_radius> CornerRadiusProperty{"CornerRadius", "cornerRadius", true, false, UI_PROPERTY_CORNER_RADIUS, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<ui_corner_mode> CornerModeProperty{"CornerMode", "cornerMode", true, false, UI_PROPERTY_CORNER_MODE, UI_BIND_ONE_WAY};
};

class CheckableBase : public VisualElement {
public:
    using VisualElement::VisualElement;
    inline static constexpr ElementProperty<std::string> TextProperty{"Text", "string", true, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<ui_command *> CommandProperty{"Command", "command", true, false, UI_PROPERTY_COMMAND, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<ui_binding_value> CommandParameterProperty{"CommandParameter", "object", true, false, UI_PROPERTY_COMMAND_PARAMETER, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<std::string> CommandModeProperty{"CommandMode", "string", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<std::string> TemplateProperty{"Template", "string", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<int> ValueProperty{"Value", "integer", true, true, UI_PROPERTY_VALUE, UI_BIND_TWO_WAY};
    inline static constexpr ElementProperty<bool> IsCheckedProperty{"IsChecked", "bool", true, true, UI_PROPERTY_VALUE, UI_BIND_TWO_WAY};
};

class RangeBase : public VisualElement {
public:
    using VisualElement::VisualElement;
    inline static constexpr ElementProperty<int> MinimumProperty{"Minimum", "integer", true, false, UI_PROPERTY_MINIMUM, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<int> MaximumProperty{"Maximum", "integer", true, false, UI_PROPERTY_MAXIMUM, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<std::string> TemplateProperty{"Template", "string", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
};

class TextBoxBase : public VisualElement {
public:
    using VisualElement::VisualElement;
    inline static constexpr ElementProperty<std::string> TextProperty{"Text", "string", true, true, UI_PROPERTY_TEXT, UI_BIND_TWO_WAY};
    inline static constexpr ElementProperty<bool> AllowDropProperty{"AllowDrop", "bool", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<ui_command *> CommandProperty{"Command", "command", true, false, UI_PROPERTY_COMMAND, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<ui_binding_value> CommandParameterProperty{"CommandParameter", "object", true, false, UI_PROPERTY_COMMAND_PARAMETER, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<std::string> CommandModeProperty{"CommandMode", "string", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<std::string> TemplateProperty{"Template", "string", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<ui_corner_radius> CornerRadiusProperty{"CornerRadius", "cornerRadius", true, false, UI_PROPERTY_CORNER_RADIUS, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<ui_corner_mode> CornerModeProperty{"CornerMode", "cornerMode", true, false, UI_PROPERTY_CORNER_MODE, UI_BIND_ONE_WAY};
};

class ItemsControlBase : public LayoutElement {
public:
    using LayoutElement::LayoutElement;
    inline static constexpr ElementProperty<ui_model *> ItemsSourceProperty{"ItemsSource", "model", true, false, UI_PROPERTY_ITEMS_SOURCE, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<std::string> ItemModelProperty{"ItemModel", "string", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<std::string> ItemContainerStyleProperty{"ItemContainerStyle", "string", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
};

class Selector : public ItemsControlBase {
public:
    using ItemsControlBase::ItemsControlBase;
    inline static constexpr ElementProperty<int> ValueProperty{"Value", "integer", true, true, UI_PROPERTY_VALUE, UI_BIND_TWO_WAY};
    inline static constexpr ElementProperty<int> SelectedIndexProperty{"SelectedIndex", "integer", true, true, UI_PROPERTY_VALUE, UI_BIND_TWO_WAY};
    inline static constexpr ElementProperty<ui_model *> SelectedItemProperty{"SelectedItem", "model", true, true, UI_PROPERTY_SELECTED_ITEM, UI_BIND_TWO_WAY};
    inline static constexpr ElementProperty<ui_binding_value> SelectedValueProperty{"SelectedValue", "object", true, true, UI_PROPERTY_SELECTED_ITEM, UI_BIND_TWO_WAY};
    inline static constexpr ElementProperty<std::string> SelectedValuePathProperty{"SelectedValuePath", "string", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<bool> IsSynchronizedWithCurrentItemProperty{"IsSynchronizedWithCurrentItem", "bool", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<ui_command *> CommandProperty{"Command", "command", true, false, UI_PROPERTY_COMMAND, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<ui_binding_value> CommandParameterProperty{"CommandParameter", "object", true, false, UI_PROPERTY_COMMAND_PARAMETER, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<std::string> CommandModeProperty{"CommandMode", "string", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
};

class StackPanel : public LayoutElement {
public:
    using LayoutElement::LayoutElement;
    explicit StackPanel(App& app) : LayoutElement(app.createNode(static_cast<ui_node_kind>(0))) {}
    inline static constexpr ElementProperty<std::string> OrientationProperty{"Orientation", "string", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<ui_corner_mode> ChildCornerModeProperty{"ChildCornerMode", "cornerMode", true, false, UI_PROPERTY_CHILD_CORNER_MODE, UI_BIND_ONE_WAY};
};

class Flex : public LayoutElement {
public:
    using LayoutElement::LayoutElement;
    explicit Flex(App& app) : LayoutElement(app.createNode(static_cast<ui_node_kind>(1))) {}
    inline static constexpr ElementProperty<ui_corner_mode> ChildCornerModeProperty{"ChildCornerMode", "cornerMode", true, false, UI_PROPERTY_CHILD_CORNER_MODE, UI_BIND_ONE_WAY};
};

class Grid : public LayoutElement {
public:
    using LayoutElement::LayoutElement;
    explicit Grid(App& app) : LayoutElement(app.createNode(static_cast<ui_node_kind>(2))) {}
    inline static constexpr ElementProperty<ui_corner_mode> ChildCornerModeProperty{"ChildCornerMode", "cornerMode", true, false, UI_PROPERTY_CHILD_CORNER_MODE, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<std::string> RowDefinitionsProperty{"RowDefinitions", "string", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<std::string> ColumnDefinitionsProperty{"ColumnDefinitions", "string", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
};

class ScrollView : public LayoutElement {
public:
    using LayoutElement::LayoutElement;
    explicit ScrollView(App& app) : LayoutElement(app.createNode(static_cast<ui_node_kind>(3))) {}
    inline static constexpr ElementProperty<ui_corner_mode> ChildCornerModeProperty{"ChildCornerMode", "cornerMode", true, false, UI_PROPERTY_CHILD_CORNER_MODE, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<std::string> HorizontalScrollBarVisibilityProperty{"HorizontalScrollBarVisibility", "string", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<std::string> VerticalScrollBarVisibilityProperty{"VerticalScrollBarVisibility", "string", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
};

class Panel : public LayoutElement {
public:
    using LayoutElement::LayoutElement;
    explicit Panel(App& app) : LayoutElement(app.createNode(static_cast<ui_node_kind>(4))) {}
    inline static constexpr ElementProperty<ui_corner_mode> ChildCornerModeProperty{"ChildCornerMode", "cornerMode", true, false, UI_PROPERTY_CHILD_CORNER_MODE, UI_BIND_ONE_WAY};
};

class Button : public ButtonBase {
public:
    using ButtonBase::ButtonBase;
    explicit Button(App& app) : ButtonBase(app.createNode(static_cast<ui_node_kind>(6))) {}
    inline static constexpr ElementProperty<std::string> DragTextProperty{"DragText", "string", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<std::string> ContentProperty{"Content", "string", true, false, UI_PROPERTY_CONTENT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<int> ValueProperty{"Value", "integer", false, false, UI_PROPERTY_VALUE, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<double> SpacingProperty{"Spacing", "number", true, false, UI_PROPERTY_SPACING, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<ui_corner_mode> ChildCornerModeProperty{"ChildCornerMode", "cornerMode", true, false, UI_PROPERTY_CHILD_CORNER_MODE, UI_BIND_ONE_WAY};
};

class TextBlock : public VisualElement {
public:
    using VisualElement::VisualElement;
    explicit TextBlock(App& app) : VisualElement(app.createNode(static_cast<ui_node_kind>(7))) {}
    inline static constexpr ElementProperty<std::string> TextProperty{"Text", "string", true, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<bool> IsTextSelectionEnabledProperty{"IsTextSelectionEnabled", "bool", false, false, UI_PROPERTY_IS_TEXT_SELECTION_ENABLED, UI_BIND_ONE_WAY};
};

class Image : public VisualElement {
public:
    using VisualElement::VisualElement;
    explicit Image(App& app) : VisualElement(app.createNode(static_cast<ui_node_kind>(8))) {}
    inline static constexpr ElementProperty<std::string> SourceProperty{"Source", "string", true, false, UI_PROPERTY_SOURCE, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<std::string> StretchProperty{"Stretch", "string", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
};

class RadioButton : public CheckableBase {
public:
    using CheckableBase::CheckableBase;
    explicit RadioButton(App& app) : CheckableBase(app.createNode(static_cast<ui_node_kind>(10))) {}
    bool isChecked() const { return node().value() == 1; }
    void setChecked(bool checked) const { node().setValue(checked ? 1u : 0u); }
};

class Switch : public CheckableBase {
public:
    using CheckableBase::CheckableBase;
    explicit Switch(App& app) : CheckableBase(app.createNode(static_cast<ui_node_kind>(11))) {}
    bool isChecked() const { return node().value() == 1; }
    void setChecked(bool checked) const { node().setValue(checked ? 1u : 0u); }
};

class Slider : public RangeBase {
public:
    using RangeBase::RangeBase;
    explicit Slider(App& app) : RangeBase(app.createNode(static_cast<ui_node_kind>(12))) {}
    inline static constexpr ElementProperty<ui_command *> CommandProperty{"Command", "command", true, false, UI_PROPERTY_COMMAND, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<ui_binding_value> CommandParameterProperty{"CommandParameter", "object", true, false, UI_PROPERTY_COMMAND_PARAMETER, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<std::string> CommandModeProperty{"CommandMode", "string", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<double> ValueProperty{"Value", "number", true, true, UI_PROPERTY_VALUE, UI_BIND_TWO_WAY};
    inline static constexpr ElementProperty<double> MinimumProperty{"Minimum", "number", true, false, UI_PROPERTY_MINIMUM, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<double> MaximumProperty{"Maximum", "number", true, false, UI_PROPERTY_MAXIMUM, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<double> SmallChangeProperty{"SmallChange", "number", true, false, UI_PROPERTY_SMALL_CHANGE, UI_BIND_ONE_WAY};
};

class Separator : public VisualElement {
public:
    using VisualElement::VisualElement;
    explicit Separator(App& app) : VisualElement(app.createNode(static_cast<ui_node_kind>(13))) {}
    inline static constexpr ElementProperty<std::string> OrientationProperty{"Orientation", "string", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
};

class ProgressBar : public RangeBase {
public:
    using RangeBase::RangeBase;
    explicit ProgressBar(App& app) : RangeBase(app.createNode(static_cast<ui_node_kind>(14))) {}
    inline static constexpr ElementProperty<int> ValueProperty{"Value", "integer", true, false, UI_PROPERTY_VALUE, UI_BIND_ONE_WAY};
};

class Popup : public LayoutElement {
public:
    using LayoutElement::LayoutElement;
    explicit Popup(App& app) : LayoutElement(app.createNode(static_cast<ui_node_kind>(15))) {}
    inline static constexpr ElementProperty<std::string> AnchorProperty{"Anchor", "string", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<int> ValueProperty{"Value", "integer", false, false, UI_PROPERTY_VALUE, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<ui_corner_radius> CornerRadiusProperty{"CornerRadius", "cornerRadius", true, false, UI_PROPERTY_CORNER_RADIUS, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<ui_corner_mode> CornerModeProperty{"CornerMode", "cornerMode", true, false, UI_PROPERTY_CORNER_MODE, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<ui_corner_mode> ChildCornerModeProperty{"ChildCornerMode", "cornerMode", true, false, UI_PROPERTY_CHILD_CORNER_MODE, UI_BIND_ONE_WAY};
};

class ComboBox : public Selector {
public:
    using Selector::Selector;
    explicit ComboBox(App& app) : Selector(app.createNode(static_cast<ui_node_kind>(16))) {}
    inline static constexpr ElementProperty<std::string> TextProperty{"Text", "string", true, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<std::string> TemplateProperty{"Template", "string", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<ui_corner_radius> CornerRadiusProperty{"CornerRadius", "cornerRadius", true, false, UI_PROPERTY_CORNER_RADIUS, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<ui_corner_mode> CornerModeProperty{"CornerMode", "cornerMode", true, false, UI_PROPERTY_CORNER_MODE, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<ui_corner_mode> ChildCornerModeProperty{"ChildCornerMode", "cornerMode", true, false, UI_PROPERTY_CHILD_CORNER_MODE, UI_BIND_ONE_WAY};
};

class TextBox : public TextBoxBase {
public:
    using TextBoxBase::TextBoxBase;
    explicit TextBox(App& app) : TextBoxBase(app.createNode(static_cast<ui_node_kind>(17))) {}
    inline static constexpr ElementProperty<bool> AcceptsReturnProperty{"AcceptsReturn", "bool", true, false, UI_PROPERTY_ACCEPTS_RETURN, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<std::string> PlaceholderTextProperty{"PlaceholderText", "string", true, false, UI_PROPERTY_PLACEHOLDER_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<bool> IsClearButtonEnabledProperty{"IsClearButtonEnabled", "bool", true, false, UI_PROPERTY_IS_CLEAR_BUTTON_ENABLED, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<bool> IsReadOnlyProperty{"IsReadOnly", "bool", true, false, UI_PROPERTY_IS_READ_ONLY, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<int> MaxLengthProperty{"MaxLength", "integer", true, false, UI_PROPERTY_MAX_LENGTH, UI_BIND_ONE_WAY};
};

class ItemsControl : public ItemsControlBase {
public:
    using ItemsControlBase::ItemsControlBase;
    explicit ItemsControl(App& app) : ItemsControlBase(app.createNode(static_cast<ui_node_kind>(18))) {}
    inline static constexpr ElementProperty<std::string> TemplateProperty{"Template", "string", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<ui_corner_mode> ChildCornerModeProperty{"ChildCornerMode", "cornerMode", true, false, UI_PROPERTY_CHILD_CORNER_MODE, UI_BIND_ONE_WAY};
};

class ListView : public Selector {
public:
    using Selector::Selector;
    explicit ListView(App& app) : Selector(app.createNode(static_cast<ui_node_kind>(19))) {}
    inline static constexpr ElementProperty<ui_corner_mode> ChildCornerModeProperty{"ChildCornerMode", "cornerMode", true, false, UI_PROPERTY_CHILD_CORNER_MODE, UI_BIND_ONE_WAY};
};

class ListItem : public VisualElement {
public:
    using VisualElement::VisualElement;
    explicit ListItem(App& app) : VisualElement(app.createNode(static_cast<ui_node_kind>(20))) {}
    inline static constexpr ElementProperty<std::string> TextProperty{"Text", "string", true, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<ui_command *> CommandProperty{"Command", "command", true, false, UI_PROPERTY_COMMAND, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<ui_binding_value> CommandParameterProperty{"CommandParameter", "object", true, false, UI_PROPERTY_COMMAND_PARAMETER, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<std::string> CommandModeProperty{"CommandMode", "string", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<std::string> TemplateProperty{"Template", "string", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<ui_corner_radius> CornerRadiusProperty{"CornerRadius", "cornerRadius", true, false, UI_PROPERTY_CORNER_RADIUS, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<ui_corner_mode> CornerModeProperty{"CornerMode", "cornerMode", true, false, UI_PROPERTY_CORNER_MODE, UI_BIND_ONE_WAY};
};

class TabView : public Selector {
public:
    using Selector::Selector;
    explicit TabView(App& app) : Selector(app.createNode(static_cast<ui_node_kind>(21))) {}
    inline static constexpr ElementProperty<bool> IsEqualWidthProperty{"IsEqualWidth", "bool", true, false, UI_PROPERTY_IS_EQUAL_WIDTH, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<ui_corner_mode> ChildCornerModeProperty{"ChildCornerMode", "cornerMode", true, false, UI_PROPERTY_CHILD_CORNER_MODE, UI_BIND_ONE_WAY};
};

class TabItem : public LayoutElement {
public:
    using LayoutElement::LayoutElement;
    explicit TabItem(App& app) : LayoutElement(app.createNode(static_cast<ui_node_kind>(22))) {}
    inline static constexpr ElementProperty<std::string> TextProperty{"Text", "string", true, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<ui_command *> CommandProperty{"Command", "command", true, false, UI_PROPERTY_COMMAND, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<ui_binding_value> CommandParameterProperty{"CommandParameter", "object", true, false, UI_PROPERTY_COMMAND_PARAMETER, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<std::string> CommandModeProperty{"CommandMode", "string", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<ui_corner_radius> CornerRadiusProperty{"CornerRadius", "cornerRadius", true, false, UI_PROPERTY_CORNER_RADIUS, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<ui_corner_mode> CornerModeProperty{"CornerMode", "cornerMode", true, false, UI_PROPERTY_CORNER_MODE, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<ui_corner_mode> ChildCornerModeProperty{"ChildCornerMode", "cornerMode", true, false, UI_PROPERTY_CHILD_CORNER_MODE, UI_BIND_ONE_WAY};
};

class WrapPanel : public LayoutElement {
public:
    using LayoutElement::LayoutElement;
    explicit WrapPanel(App& app) : LayoutElement(app.createNode(static_cast<ui_node_kind>(24))) {}
    inline static constexpr ElementProperty<std::string> OrientationProperty{"Orientation", "string", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<ui_corner_mode> ChildCornerModeProperty{"ChildCornerMode", "cornerMode", true, false, UI_PROPERTY_CHILD_CORNER_MODE, UI_BIND_ONE_WAY};
};

class DockPanel : public LayoutElement {
public:
    using LayoutElement::LayoutElement;
    explicit DockPanel(App& app) : LayoutElement(app.createNode(static_cast<ui_node_kind>(25))) {}
    inline static constexpr ElementProperty<ui_corner_mode> ChildCornerModeProperty{"ChildCornerMode", "cornerMode", true, false, UI_PROPERTY_CHILD_CORNER_MODE, UI_BIND_ONE_WAY};
};

class SplitView : public LayoutElement {
public:
    using LayoutElement::LayoutElement;
    explicit SplitView(App& app) : LayoutElement(app.createNode(static_cast<ui_node_kind>(26))) {}
    inline static constexpr ElementProperty<ui_command *> CommandProperty{"Command", "command", true, false, UI_PROPERTY_COMMAND, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<ui_binding_value> CommandParameterProperty{"CommandParameter", "object", true, false, UI_PROPERTY_COMMAND_PARAMETER, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<std::string> CommandModeProperty{"CommandMode", "string", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<int> ValueProperty{"Value", "integer", true, true, UI_PROPERTY_VALUE, UI_BIND_TWO_WAY};
    inline static constexpr ElementProperty<ui_corner_mode> ChildCornerModeProperty{"ChildCornerMode", "cornerMode", true, false, UI_PROPERTY_CHILD_CORNER_MODE, UI_BIND_ONE_WAY};
};

class Label : public VisualElement {
public:
    using VisualElement::VisualElement;
    explicit Label(App& app) : VisualElement(app.createNode(static_cast<ui_node_kind>(27))) {}
    inline static constexpr ElementProperty<std::string> AnchorProperty{"Anchor", "string", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<std::string> TextProperty{"Text", "string", true, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
};

class Icon : public VisualElement {
public:
    using VisualElement::VisualElement;
    explicit Icon(App& app) : VisualElement(app.createNode(static_cast<ui_node_kind>(28))) {}
    inline static constexpr ElementProperty<std::string> AccessibleNameProperty{"AccessibleName", "string", true, false, UI_PROPERTY_ACCESSIBLE_NAME, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<std::string> SourceProperty{"Source", "string", true, false, UI_PROPERTY_SOURCE, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<std::string> StretchProperty{"Stretch", "string", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
};

class ToggleButton : public ButtonBase {
public:
    using ButtonBase::ButtonBase;
    explicit ToggleButton(App& app) : ButtonBase(app.createNode(static_cast<ui_node_kind>(31))) {}
    bool isChecked() const { return node().value() == 1; }
    void setChecked(bool checked) const { node().setValue(checked ? 1u : 0u); }
    bool isIndeterminate() const { return node().value() == 2; }
    void setIndeterminate() const { node().setValue(2); }
    inline static constexpr ElementProperty<int> ValueProperty{"Value", "integer", true, true, UI_PROPERTY_VALUE, UI_BIND_TWO_WAY};
    inline static constexpr ElementProperty<bool> IsCheckedProperty{"IsChecked", "bool", true, true, UI_PROPERTY_VALUE, UI_BIND_TWO_WAY};
};

class CheckBox : public ToggleButton {
public:
    using ToggleButton::ToggleButton;
    explicit CheckBox(App& app) : ToggleButton(app.createNode(static_cast<ui_node_kind>(9))) {}
    inline static constexpr ElementProperty<bool> IsThreeStateProperty{"IsThreeState", "bool", true, false, UI_PROPERTY_IS_THREE_STATE, UI_BIND_ONE_WAY};
};

class Hyperlink : public VisualElement {
public:
    using VisualElement::VisualElement;
    explicit Hyperlink(App& app) : VisualElement(app.createNode(static_cast<ui_node_kind>(32))) {}
    inline static constexpr ElementProperty<std::string> TextProperty{"Text", "string", true, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<ui_command *> CommandProperty{"Command", "command", true, false, UI_PROPERTY_COMMAND, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<ui_binding_value> CommandParameterProperty{"CommandParameter", "object", true, false, UI_PROPERTY_COMMAND_PARAMETER, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<std::string> CommandModeProperty{"CommandMode", "string", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<int> ValueProperty{"Value", "integer", false, false, UI_PROPERTY_VALUE, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<std::string> TemplateProperty{"Template", "string", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
};

class SpinBox : public RangeBase {
public:
    using RangeBase::RangeBase;
    explicit SpinBox(App& app) : RangeBase(app.createNode(static_cast<ui_node_kind>(33))) {}
    inline static constexpr ElementProperty<ui_command *> CommandProperty{"Command", "command", true, false, UI_PROPERTY_COMMAND, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<ui_binding_value> CommandParameterProperty{"CommandParameter", "object", true, false, UI_PROPERTY_COMMAND_PARAMETER, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<std::string> CommandModeProperty{"CommandMode", "string", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<int> ValueProperty{"Value", "integer", true, true, UI_PROPERTY_VALUE, UI_BIND_TWO_WAY};
    inline static constexpr ElementProperty<int> SmallChangeProperty{"SmallChange", "integer", true, false, UI_PROPERTY_SMALL_CHANGE, UI_BIND_ONE_WAY};
};

class PasswordBox : public TextBoxBase {
public:
    using TextBoxBase::TextBoxBase;
    explicit PasswordBox(App& app) : TextBoxBase(app.createNode(static_cast<ui_node_kind>(34))) {}
};

class TreeView : public ItemsControlBase {
public:
    using ItemsControlBase::ItemsControlBase;
    explicit TreeView(App& app) : ItemsControlBase(app.createNode(static_cast<ui_node_kind>(37))) {}
    inline static constexpr ElementProperty<std::string> TemplateProperty{"Template", "string", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<ui_corner_mode> ChildCornerModeProperty{"ChildCornerMode", "cornerMode", true, false, UI_PROPERTY_CHILD_CORNER_MODE, UI_BIND_ONE_WAY};
};

class DataGrid : public ItemsControlBase {
public:
    using ItemsControlBase::ItemsControlBase;
    explicit DataGrid(App& app) : ItemsControlBase(app.createNode(static_cast<ui_node_kind>(38))) {}
    inline static constexpr ElementProperty<std::string> TemplateProperty{"Template", "string", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<std::string> SelectionModeProperty{"SelectionMode", "string", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<std::string> SelectionUnitProperty{"SelectionUnit", "string", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<ui_model *> SelectedItemProperty{"SelectedItem", "model", true, true, UI_PROPERTY_SELECTED_ITEM, UI_BIND_TWO_WAY};
    inline static constexpr ElementProperty<ui_model *> SelectedItemsProperty{"SelectedItems", "model", true, true, UI_PROPERTY_SELECTED_ITEMS, UI_BIND_TWO_WAY};
    inline static constexpr ElementProperty<ui_binding_value> SelectedValueProperty{"SelectedValue", "object", true, true, UI_PROPERTY_SELECTED_ITEM, UI_BIND_TWO_WAY};
    inline static constexpr ElementProperty<std::string> SelectedValuePathProperty{"SelectedValuePath", "string", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<bool> IsSynchronizedWithCurrentItemProperty{"IsSynchronizedWithCurrentItem", "bool", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<std::string> RowDepthPathProperty{"RowDepthPath", "string", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<ui_corner_mode> ChildCornerModeProperty{"ChildCornerMode", "cornerMode", true, false, UI_PROPERTY_CHILD_CORNER_MODE, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<int> FrozenColumnCountProperty{"FrozenColumnCount", "integer", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
};

class MenuBar : public ItemsControlBase {
public:
    using ItemsControlBase::ItemsControlBase;
    explicit MenuBar(App& app) : ItemsControlBase(app.createNode(static_cast<ui_node_kind>(39))) {}
    inline static constexpr ElementProperty<ui_corner_mode> ChildCornerModeProperty{"ChildCornerMode", "cornerMode", true, false, UI_PROPERTY_CHILD_CORNER_MODE, UI_BIND_ONE_WAY};
};

class ToolBar : public ItemsControlBase {
public:
    using ItemsControlBase::ItemsControlBase;
    explicit ToolBar(App& app) : ItemsControlBase(app.createNode(static_cast<ui_node_kind>(40))) {}
    inline static constexpr ElementProperty<ui_corner_mode> ChildCornerModeProperty{"ChildCornerMode", "cornerMode", true, false, UI_PROPERTY_CHILD_CORNER_MODE, UI_BIND_ONE_WAY};
};

class NavigationView : public Selector {
public:
    using Selector::Selector;
    explicit NavigationView(App& app) : Selector(app.createNode(static_cast<ui_node_kind>(41))) {}
    inline static constexpr ElementProperty<ui_corner_mode> ChildCornerModeProperty{"ChildCornerMode", "cornerMode", true, false, UI_PROPERTY_CHILD_CORNER_MODE, UI_BIND_ONE_WAY};
};

class Dialog : public LayoutElement {
public:
    using LayoutElement::LayoutElement;
    explicit Dialog(App& app) : LayoutElement(app.createNode(static_cast<ui_node_kind>(42))) {}
    inline static constexpr ElementProperty<std::string> AnchorProperty{"Anchor", "string", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<int> ValueProperty{"Value", "integer", false, false, UI_PROPERTY_VALUE, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<ui_corner_radius> CornerRadiusProperty{"CornerRadius", "cornerRadius", true, false, UI_PROPERTY_CORNER_RADIUS, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<ui_corner_mode> CornerModeProperty{"CornerMode", "cornerMode", true, false, UI_PROPERTY_CORNER_MODE, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<ui_corner_mode> ChildCornerModeProperty{"ChildCornerMode", "cornerMode", true, false, UI_PROPERTY_CHILD_CORNER_MODE, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<double> OverlayOpacityProperty{"OverlayOpacity", "number", false, false, UI_PROPERTY_OVERLAY_OPACITY, UI_BIND_ONE_WAY};
};

class Tooltip : public LayoutElement {
public:
    using LayoutElement::LayoutElement;
    explicit Tooltip(App& app) : LayoutElement(app.createNode(static_cast<ui_node_kind>(43))) {}
    inline static constexpr ElementProperty<std::string> AnchorProperty{"Anchor", "string", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<int> ValueProperty{"Value", "integer", false, false, UI_PROPERTY_VALUE, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<ui_corner_radius> CornerRadiusProperty{"CornerRadius", "cornerRadius", true, false, UI_PROPERTY_CORNER_RADIUS, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<ui_corner_mode> CornerModeProperty{"CornerMode", "cornerMode", true, false, UI_PROPERTY_CORNER_MODE, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<ui_corner_mode> ChildCornerModeProperty{"ChildCornerMode", "cornerMode", true, false, UI_PROPERTY_CHILD_CORNER_MODE, UI_BIND_ONE_WAY};
};

class ContextMenu : public LayoutElement {
public:
    using LayoutElement::LayoutElement;
    explicit ContextMenu(App& app) : LayoutElement(app.createNode(static_cast<ui_node_kind>(44))) {}
    inline static constexpr ElementProperty<std::string> AnchorProperty{"Anchor", "string", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<int> ValueProperty{"Value", "integer", false, false, UI_PROPERTY_VALUE, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<ui_corner_radius> CornerRadiusProperty{"CornerRadius", "cornerRadius", true, false, UI_PROPERTY_CORNER_RADIUS, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<ui_corner_mode> CornerModeProperty{"CornerMode", "cornerMode", true, false, UI_PROPERTY_CORNER_MODE, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<ui_corner_mode> ChildCornerModeProperty{"ChildCornerMode", "cornerMode", true, false, UI_PROPERTY_CHILD_CORNER_MODE, UI_BIND_ONE_WAY};
};

class Spinner : public VisualElement {
public:
    using VisualElement::VisualElement;
    explicit Spinner(App& app) : VisualElement(app.createNode(static_cast<ui_node_kind>(45))) {}
    inline static constexpr ElementProperty<int> ValueProperty{"Value", "integer", false, false, UI_PROPERTY_VALUE, UI_BIND_ONE_WAY};
};

class InfoBar : public VisualElement {
public:
    using VisualElement::VisualElement;
    explicit InfoBar(App& app) : VisualElement(app.createNode(static_cast<ui_node_kind>(46))) {}
    inline static constexpr ElementProperty<std::string> TextProperty{"Text", "string", true, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<ui_info_severity> SeverityProperty{"Severity", "string", false, false, UI_PROPERTY_SEVERITY, UI_BIND_ONE_WAY};
};

class TreeItem : public LayoutElement {
public:
    using LayoutElement::LayoutElement;
    explicit TreeItem(App& app) : LayoutElement(app.createNode(static_cast<ui_node_kind>(47))) {}
    inline static constexpr ElementProperty<std::string> TextProperty{"Text", "string", true, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<ui_command *> CommandProperty{"Command", "command", true, false, UI_PROPERTY_COMMAND, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<ui_binding_value> CommandParameterProperty{"CommandParameter", "object", true, false, UI_PROPERTY_COMMAND_PARAMETER, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<std::string> CommandModeProperty{"CommandMode", "string", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<int> ValueProperty{"Value", "integer", true, true, UI_PROPERTY_VALUE, UI_BIND_TWO_WAY};
    inline static constexpr ElementProperty<ui_model *> ItemsSourceProperty{"ItemsSource", "model", true, false, UI_PROPERTY_ITEMS_SOURCE, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<std::string> ItemModelProperty{"ItemModel", "string", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<ui_corner_radius> CornerRadiusProperty{"CornerRadius", "cornerRadius", true, false, UI_PROPERTY_CORNER_RADIUS, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<ui_corner_mode> CornerModeProperty{"CornerMode", "cornerMode", true, false, UI_PROPERTY_CORNER_MODE, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<ui_corner_mode> ChildCornerModeProperty{"ChildCornerMode", "cornerMode", true, false, UI_PROPERTY_CHILD_CORNER_MODE, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<bool> IsExpandedProperty{"IsExpanded", "bool", true, true, UI_PROPERTY_VALUE, UI_BIND_TWO_WAY};
};

class DockHost : public LayoutElement {
public:
    using LayoutElement::LayoutElement;
    explicit DockHost(App& app) : LayoutElement(app.createNode(static_cast<ui_node_kind>(48))) {}
    inline static constexpr ElementProperty<ui_corner_mode> ChildCornerModeProperty{"ChildCornerMode", "cornerMode", true, false, UI_PROPERTY_CHILD_CORNER_MODE, UI_BIND_ONE_WAY};
};

class DockSplit : public LayoutElement {
public:
    using LayoutElement::LayoutElement;
    explicit DockSplit(App& app) : LayoutElement(app.createNode(static_cast<ui_node_kind>(49))) {}
    inline static constexpr ElementProperty<int> ValueProperty{"Value", "integer", false, false, UI_PROPERTY_VALUE, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<std::string> OrientationProperty{"Orientation", "string", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<int> RatioProperty{"Ratio", "integer", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<ui_corner_mode> ChildCornerModeProperty{"ChildCornerMode", "cornerMode", true, false, UI_PROPERTY_CHILD_CORNER_MODE, UI_BIND_ONE_WAY};
};

class DockGroup : public LayoutElement {
public:
    using LayoutElement::LayoutElement;
    explicit DockGroup(App& app) : LayoutElement(app.createNode(static_cast<ui_node_kind>(50))) {}
    inline static constexpr ElementProperty<ui_command *> CommandProperty{"Command", "command", true, false, UI_PROPERTY_COMMAND, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<ui_binding_value> CommandParameterProperty{"CommandParameter", "object", true, false, UI_PROPERTY_COMMAND_PARAMETER, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<std::string> CommandModeProperty{"CommandMode", "string", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<int> ValueProperty{"Value", "integer", true, true, UI_PROPERTY_VALUE, UI_BIND_TWO_WAY};
    inline static constexpr ElementProperty<int> SelectedIndexProperty{"SelectedIndex", "integer", true, true, UI_PROPERTY_VALUE, UI_BIND_TWO_WAY};
    inline static constexpr ElementProperty<ui_corner_mode> ChildCornerModeProperty{"ChildCornerMode", "cornerMode", true, false, UI_PROPERTY_CHILD_CORNER_MODE, UI_BIND_ONE_WAY};
};

class DockDocument : public LayoutElement {
public:
    using LayoutElement::LayoutElement;
    explicit DockDocument(App& app) : LayoutElement(app.createNode(static_cast<ui_node_kind>(51))) {}
    inline static constexpr ElementProperty<std::string> TextProperty{"Text", "string", true, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<std::string> TitleProperty{"Title", "string", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<std::string> IconProperty{"Icon", "string", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<bool> CanCloseProperty{"CanClose", "bool", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<bool> CanFloatProperty{"CanFloat", "bool", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<bool> CanAutoHideProperty{"CanAutoHide", "bool", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<ui_corner_mode> ChildCornerModeProperty{"ChildCornerMode", "cornerMode", true, false, UI_PROPERTY_CHILD_CORNER_MODE, UI_BIND_ONE_WAY};
};

class DockTool : public LayoutElement {
public:
    using LayoutElement::LayoutElement;
    explicit DockTool(App& app) : LayoutElement(app.createNode(static_cast<ui_node_kind>(52))) {}
    inline static constexpr ElementProperty<std::string> TextProperty{"Text", "string", true, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<std::string> TitleProperty{"Title", "string", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<std::string> IconProperty{"Icon", "string", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<bool> CanCloseProperty{"CanClose", "bool", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<bool> CanFloatProperty{"CanFloat", "bool", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<bool> CanAutoHideProperty{"CanAutoHide", "bool", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<ui_corner_mode> ChildCornerModeProperty{"ChildCornerMode", "cornerMode", true, false, UI_PROPERTY_CHILD_CORNER_MODE, UI_BIND_ONE_WAY};
};

class DocumentView : public VisualElement {
public:
    using VisualElement::VisualElement;
    explicit DocumentView(App& app) : VisualElement(app.createNode(static_cast<ui_node_kind>(53))) {}
    inline static constexpr ElementProperty<std::string> TextProperty{"Text", "string", true, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<ui_command *> CommandProperty{"Command", "command", true, false, UI_PROPERTY_COMMAND, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<ui_binding_value> CommandParameterProperty{"CommandParameter", "object", true, false, UI_PROPERTY_COMMAND_PARAMETER, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<std::string> CommandModeProperty{"CommandMode", "string", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
};

class Border : public LayoutElement {
public:
    using LayoutElement::LayoutElement;
    explicit Border(App& app) : LayoutElement(app.createNode(static_cast<ui_node_kind>(54))) {}
    inline static constexpr ElementProperty<ui_color> BackgroundProperty{"Background", "color", true, false, UI_PROPERTY_BACKGROUND, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<ui_color> BorderBrushProperty{"BorderBrush", "color", true, false, UI_PROPERTY_BORDER_BRUSH, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<ui_thickness> BorderThicknessProperty{"BorderThickness", "thickness", true, false, UI_PROPERTY_BORDER_THICKNESS, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<ui_corner_radius> CornerRadiusProperty{"CornerRadius", "cornerRadius", true, false, UI_PROPERTY_CORNER_RADIUS, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<ui_corner_mode> CornerModeProperty{"CornerMode", "cornerMode", true, false, UI_PROPERTY_CORNER_MODE, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<ui_corner_mode> ChildCornerModeProperty{"ChildCornerMode", "cornerMode", true, false, UI_PROPERTY_CHILD_CORNER_MODE, UI_BIND_ONE_WAY};
};

class Run : public VisualElement {
public:
    using VisualElement::VisualElement;
    explicit Run(App& app) : VisualElement(app.createNode(static_cast<ui_node_kind>(55))) {}
    inline static constexpr ElementProperty<std::string> TextProperty{"Text", "string", true, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
};

class Span : public VisualElement {
public:
    using VisualElement::VisualElement;
    explicit Span(App& app) : VisualElement(app.createNode(static_cast<ui_node_kind>(56))) {}
    inline static constexpr ElementProperty<std::string> TextProperty{"Text", "string", true, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
};

class Canvas : public LayoutElement {
public:
    using LayoutElement::LayoutElement;
    explicit Canvas(App& app) : LayoutElement(app.createNode(static_cast<ui_node_kind>(57))) {}
    inline static constexpr ElementProperty<ui_corner_mode> ChildCornerModeProperty{"ChildCornerMode", "cornerMode", true, false, UI_PROPERTY_CHILD_CORNER_MODE, UI_BIND_ONE_WAY};
};

class ContentControl : public LayoutElement {
public:
    using LayoutElement::LayoutElement;
    explicit ContentControl(App& app) : LayoutElement(app.createNode(static_cast<ui_node_kind>(58))) {}
    inline static constexpr ElementProperty<std::string> TextProperty{"Text", "string", true, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<std::string> ContentProperty{"Content", "string", true, false, UI_PROPERTY_CONTENT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<std::string> TemplateProperty{"Template", "string", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<ui_corner_mode> ChildCornerModeProperty{"ChildCornerMode", "cornerMode", true, false, UI_PROPERTY_CHILD_CORNER_MODE, UI_BIND_ONE_WAY};
};

class ContentPresenter : public LayoutElement {
public:
    using LayoutElement::LayoutElement;
    explicit ContentPresenter(App& app) : LayoutElement(app.createNode(static_cast<ui_node_kind>(59))) {}
    inline static constexpr ElementProperty<std::string> TextProperty{"Text", "string", true, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<std::string> ContentProperty{"Content", "string", true, false, UI_PROPERTY_CONTENT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<ui_corner_mode> ChildCornerModeProperty{"ChildCornerMode", "cornerMode", true, false, UI_PROPERTY_CHILD_CORNER_MODE, UI_BIND_ONE_WAY};
};

class Viewbox : public LayoutElement {
public:
    using LayoutElement::LayoutElement;
    explicit Viewbox(App& app) : LayoutElement(app.createNode(static_cast<ui_node_kind>(60))) {}
    inline static constexpr ElementProperty<ui_corner_mode> ChildCornerModeProperty{"ChildCornerMode", "cornerMode", true, false, UI_PROPERTY_CHILD_CORNER_MODE, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<std::string> StretchProperty{"Stretch", "string", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
};

class Rectangle : public VisualElement {
public:
    using VisualElement::VisualElement;
    explicit Rectangle(App& app) : VisualElement(app.createNode(static_cast<ui_node_kind>(61))) {}
    inline static constexpr ElementProperty<ui_color> FillProperty{"Fill", "color", false, false, UI_PROPERTY_FILL, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<ui_color> StrokeProperty{"Stroke", "color", false, false, UI_PROPERTY_STROKE, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<double> StrokeThicknessProperty{"StrokeThickness", "number", false, false, UI_PROPERTY_STROKE_THICKNESS, UI_BIND_ONE_WAY};
};

class Ellipse : public VisualElement {
public:
    using VisualElement::VisualElement;
    explicit Ellipse(App& app) : VisualElement(app.createNode(static_cast<ui_node_kind>(62))) {}
    inline static constexpr ElementProperty<ui_color> FillProperty{"Fill", "color", false, false, UI_PROPERTY_FILL, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<ui_color> StrokeProperty{"Stroke", "color", false, false, UI_PROPERTY_STROKE, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<double> StrokeThicknessProperty{"StrokeThickness", "number", false, false, UI_PROPERTY_STROKE_THICKNESS, UI_BIND_ONE_WAY};
};

class Line : public VisualElement {
public:
    using VisualElement::VisualElement;
    explicit Line(App& app) : VisualElement(app.createNode(static_cast<ui_node_kind>(63))) {}
    inline static constexpr ElementProperty<ui_color> StrokeProperty{"Stroke", "color", false, false, UI_PROPERTY_STROKE, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<double> StrokeThicknessProperty{"StrokeThickness", "number", false, false, UI_PROPERTY_STROKE_THICKNESS, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<double> X1Property{"X1", "number", false, false, UI_PROPERTY_X1, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<double> Y1Property{"Y1", "number", false, false, UI_PROPERTY_Y1, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<double> X2Property{"X2", "number", false, false, UI_PROPERTY_X2, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<double> Y2Property{"Y2", "number", false, false, UI_PROPERTY_Y2, UI_BIND_ONE_WAY};
};

class Path : public VisualElement {
public:
    using VisualElement::VisualElement;
    explicit Path(App& app) : VisualElement(app.createNode(static_cast<ui_node_kind>(64))) {}
    inline static constexpr ElementProperty<ui_color> FillProperty{"Fill", "color", false, false, UI_PROPERTY_FILL, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<ui_color> StrokeProperty{"Stroke", "color", false, false, UI_PROPERTY_STROKE, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<double> StrokeThicknessProperty{"StrokeThickness", "number", false, false, UI_PROPERTY_STROKE_THICKNESS, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<std::string> DataProperty{"Data", "string", false, false, UI_PROPERTY_DATA, UI_BIND_ONE_WAY};
};

class Expander : public LayoutElement {
public:
    using LayoutElement::LayoutElement;
    explicit Expander(App& app) : LayoutElement(app.createNode(static_cast<ui_node_kind>(65))) {}
    inline static constexpr ElementProperty<std::string> TextProperty{"Text", "string", true, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<std::string> ContentProperty{"Content", "string", true, false, UI_PROPERTY_CONTENT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<ui_command *> CommandProperty{"Command", "command", true, false, UI_PROPERTY_COMMAND, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<ui_binding_value> CommandParameterProperty{"CommandParameter", "object", true, false, UI_PROPERTY_COMMAND_PARAMETER, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<std::string> CommandModeProperty{"CommandMode", "string", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<std::string> TemplateProperty{"Template", "string", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<ui_corner_mode> ChildCornerModeProperty{"ChildCornerMode", "cornerMode", true, false, UI_PROPERTY_CHILD_CORNER_MODE, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<std::string> HeaderProperty{"Header", "string", true, false, UI_PROPERTY_HEADER, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<bool> IsExpandedProperty{"IsExpanded", "bool", true, true, UI_PROPERTY_IS_EXPANDED, UI_BIND_TWO_WAY};
    inline static constexpr ElementProperty<ui_expand_direction> ExpandDirectionProperty{"ExpandDirection", "expandDirection", true, false, UI_PROPERTY_EXPAND_DIRECTION, UI_BIND_ONE_WAY};
};

class CommandBar : public LayoutElement {
public:
    using LayoutElement::LayoutElement;
    explicit CommandBar(App& app) : LayoutElement(app.createNode(static_cast<ui_node_kind>(67))) {}
    inline static constexpr ElementProperty<std::string> TextProperty{"Text", "string", true, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<std::string> AccessibleNameProperty{"AccessibleName", "string", true, false, UI_PROPERTY_ACCESSIBLE_NAME, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<bool> IsEqualWidthProperty{"IsEqualWidth", "bool", true, false, UI_PROPERTY_IS_EQUAL_WIDTH, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<ui_corner_mode> ChildCornerModeProperty{"ChildCornerMode", "cornerMode", true, false, UI_PROPERTY_CHILD_CORNER_MODE, UI_BIND_ONE_WAY};
};

class ComboBoxItem : public VisualElement {
public:
    using VisualElement::VisualElement;
    explicit ComboBoxItem(App& app) : VisualElement(app.createNode(static_cast<ui_node_kind>(68))) {}
    inline static constexpr ElementProperty<std::string> TextProperty{"Text", "string", true, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<std::string> ContentProperty{"Content", "string", true, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<ui_command *> CommandProperty{"Command", "command", true, false, UI_PROPERTY_COMMAND, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<ui_binding_value> CommandParameterProperty{"CommandParameter", "object", true, false, UI_PROPERTY_COMMAND_PARAMETER, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<std::string> CommandModeProperty{"CommandMode", "string", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<std::string> TemplateProperty{"Template", "string", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<ui_corner_radius> CornerRadiusProperty{"CornerRadius", "cornerRadius", true, false, UI_PROPERTY_CORNER_RADIUS, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<ui_corner_mode> CornerModeProperty{"CornerMode", "cornerMode", true, false, UI_PROPERTY_CORNER_MODE, UI_BIND_ONE_WAY};
};

class ListViewItem : public VisualElement {
public:
    using VisualElement::VisualElement;
    explicit ListViewItem(App& app) : VisualElement(app.createNode(static_cast<ui_node_kind>(69))) {}
    inline static constexpr ElementProperty<std::string> TextProperty{"Text", "string", true, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<std::string> ContentProperty{"Content", "string", true, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<ui_command *> CommandProperty{"Command", "command", true, false, UI_PROPERTY_COMMAND, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<ui_binding_value> CommandParameterProperty{"CommandParameter", "object", true, false, UI_PROPERTY_COMMAND_PARAMETER, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<std::string> CommandModeProperty{"CommandMode", "string", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<std::string> TemplateProperty{"Template", "string", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<ui_corner_radius> CornerRadiusProperty{"CornerRadius", "cornerRadius", true, false, UI_PROPERTY_CORNER_RADIUS, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<ui_corner_mode> CornerModeProperty{"CornerMode", "cornerMode", true, false, UI_PROPERTY_CORNER_MODE, UI_BIND_ONE_WAY};
};

class TreeViewItem : public LayoutElement {
public:
    using LayoutElement::LayoutElement;
    explicit TreeViewItem(App& app) : LayoutElement(app.createNode(static_cast<ui_node_kind>(70))) {}
    inline static constexpr ElementProperty<std::string> TextProperty{"Text", "string", true, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<std::string> ContentProperty{"Content", "string", true, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<ui_command *> CommandProperty{"Command", "command", true, false, UI_PROPERTY_COMMAND, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<ui_binding_value> CommandParameterProperty{"CommandParameter", "object", true, false, UI_PROPERTY_COMMAND_PARAMETER, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<std::string> CommandModeProperty{"CommandMode", "string", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<int> ValueProperty{"Value", "integer", true, true, UI_PROPERTY_VALUE, UI_BIND_TWO_WAY};
    inline static constexpr ElementProperty<ui_model *> ItemsSourceProperty{"ItemsSource", "model", true, false, UI_PROPERTY_ITEMS_SOURCE, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<std::string> ItemModelProperty{"ItemModel", "string", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<ui_corner_radius> CornerRadiusProperty{"CornerRadius", "cornerRadius", true, false, UI_PROPERTY_CORNER_RADIUS, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<ui_corner_mode> CornerModeProperty{"CornerMode", "cornerMode", true, false, UI_PROPERTY_CORNER_MODE, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<ui_corner_mode> ChildCornerModeProperty{"ChildCornerMode", "cornerMode", true, false, UI_PROPERTY_CHILD_CORNER_MODE, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<bool> IsExpandedProperty{"IsExpanded", "bool", true, true, UI_PROPERTY_VALUE, UI_BIND_TWO_WAY};
};

class DocumentWindow : public Element {
public:
    using Element::Element;
    inline static constexpr ElementProperty<std::string> xmlnsProperty{"xmlns", "string", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<std::string> ModelProperty{"Model", "string", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<std::string> TitleProperty{"Title", "string", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<ui_corner_mode> CornerModeProperty{"CornerMode", "cornerMode", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<int> WidthProperty{"Width", "integer", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<int> HeightProperty{"Height", "integer", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
};

class DocumentUserControl : public Element {
public:
    using Element::Element;
    inline static constexpr ElementProperty<std::string> xmlnsProperty{"xmlns", "string", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<std::string> ClassProperty{"Class", "string", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<std::string> NamespaceProperty{"Namespace", "string", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<std::string> ModelProperty{"Model", "string", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<std::string> TargetTypeProperty{"TargetType", "string", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
};

class DocumentControlTemplate : public Element {
public:
    using Element::Element;
    inline static constexpr ElementProperty<std::string> xmlnsProperty{"xmlns", "string", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<std::string> ClassProperty{"Class", "string", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<std::string> NamespaceProperty{"Namespace", "string", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<std::string> ModelProperty{"Model", "string", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<std::string> TargetTypeProperty{"TargetType", "string", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
};

class DocumentTheme : public Element {
public:
    using Element::Element;
    inline static constexpr ElementProperty<std::string> xmlnsProperty{"xmlns", "string", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<int> VersionProperty{"Version", "integer", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<std::string> BaseProperty{"Base", "string", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<bool> DarkProperty{"Dark", "bool", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<bool> CompactProperty{"Compact", "bool", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<std::string> SkinProperty{"Skin", "string", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
};

class DocumentResource : public Element {
public:
    using Element::Element;
    inline static constexpr ElementProperty<std::string> KeyProperty{"Key", "string", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<std::string> ValueProperty{"Value", "string", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
};

class DocumentDockTemplate : public Element {
public:
    using Element::Element;
    inline static constexpr ElementProperty<std::string> PartProperty{"Part", "string", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<std::string> StateProperty{"State", "string", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
};

class ThemeFill : public Element {
public:
    using Element::Element;
    inline static constexpr ElementProperty<std::string> BackgroundProperty{"Background", "string", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<std::string> ForegroundProperty{"Foreground", "string", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<std::string> TextProperty{"Text", "string", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<std::string> RoleProperty{"Role", "string", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<std::string> OrientationProperty{"Orientation", "string", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<int> RadiusProperty{"Radius", "integer", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<int> ThicknessProperty{"Thickness", "integer", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<int> WidthProperty{"Width", "integer", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<int> HeightProperty{"Height", "integer", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<int> PaddingProperty{"Padding", "integer", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
};

class ThemeBorder : public Element {
public:
    using Element::Element;
    inline static constexpr ElementProperty<std::string> BackgroundProperty{"Background", "string", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<std::string> ForegroundProperty{"Foreground", "string", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<std::string> TextProperty{"Text", "string", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<std::string> RoleProperty{"Role", "string", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<std::string> OrientationProperty{"Orientation", "string", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<int> RadiusProperty{"Radius", "integer", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<int> ThicknessProperty{"Thickness", "integer", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<int> WidthProperty{"Width", "integer", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<int> HeightProperty{"Height", "integer", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<int> PaddingProperty{"Padding", "integer", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
};

class ThemeText : public Element {
public:
    using Element::Element;
    inline static constexpr ElementProperty<std::string> BackgroundProperty{"Background", "string", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<std::string> ForegroundProperty{"Foreground", "string", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<std::string> TextProperty{"Text", "string", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<std::string> RoleProperty{"Role", "string", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<std::string> OrientationProperty{"Orientation", "string", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<int> RadiusProperty{"Radius", "integer", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<int> ThicknessProperty{"Thickness", "integer", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<int> WidthProperty{"Width", "integer", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<int> HeightProperty{"Height", "integer", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<int> PaddingProperty{"Padding", "integer", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
};

class ThemeButton : public Element {
public:
    using Element::Element;
    inline static constexpr ElementProperty<std::string> BackgroundProperty{"Background", "string", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<std::string> ForegroundProperty{"Foreground", "string", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<std::string> TextProperty{"Text", "string", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<std::string> RoleProperty{"Role", "string", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<std::string> OrientationProperty{"Orientation", "string", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<int> RadiusProperty{"Radius", "integer", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<int> ThicknessProperty{"Thickness", "integer", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<int> WidthProperty{"Width", "integer", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<int> HeightProperty{"Height", "integer", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<int> PaddingProperty{"Padding", "integer", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
};

class ThemeStack : public Element {
public:
    using Element::Element;
    inline static constexpr ElementProperty<std::string> BackgroundProperty{"Background", "string", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<std::string> ForegroundProperty{"Foreground", "string", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<std::string> TextProperty{"Text", "string", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<std::string> RoleProperty{"Role", "string", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<std::string> OrientationProperty{"Orientation", "string", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<int> RadiusProperty{"Radius", "integer", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<int> ThicknessProperty{"Thickness", "integer", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<int> WidthProperty{"Width", "integer", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<int> HeightProperty{"Height", "integer", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
    inline static constexpr ElementProperty<int> PaddingProperty{"Padding", "integer", false, false, UI_PROPERTY_TEXT, UI_BIND_ONE_WAY};
};

} // namespace sunfleck::elements
