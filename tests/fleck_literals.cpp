#include "fleck.h"
#include "fleck_schema.h"
#include "ui_tree.h"
#include <cstdio>
#include <cstdlib>
#include <stdexcept>

namespace {
void check(bool ok, const std::string& message) {
    if (!ok) {
        std::fprintf(stderr, "%s\n", message.c_str());
        std::exit(1);
    }
}

std::string window(std::string body) {
    return "<Window xmlns='urn:sunfleck:v1'>" + body + "</Window>";
}

// Test the actual catalog used by fleckc, including attributes without a ui_property.
std::string_view sample(std::string_view name) {
    static const std::map<std::string_view, std::string_view> values = {
        {"Id","sample"}, {"Anchor","target"}, {"DataContext","null"}, {"ItemModel","Row"},
        {"Style","Example"}, {"Template","t:Face"}, {"ItemContainerStyle","Example"},
        {"ItemsSource","{Binding Rows}"}, {"SelectedItem","{Binding Selected}"}, {"SelectedItems","{Binding Chosen}"},
        {"SelectedValue","{Binding SelectedId}"}, {"SelectedValuePath","Id"},
        {"IsSynchronizedWithCurrentItem","true"},
        {"Command","{RoutedCommand Save}"}, {"CommandMode","Sync"}, {"SelectionMode","Multiple"}, {"SelectionUnit","Cell"},
        {"RowDepthPath","Depth"}, {"Spacing","Theme"}, {"Margin","1,2,3,4"}, {"Dock","Left"},
        {"HorizontalAlignment","Left"}, {"VerticalAlignment","Top"}, {"Orientation","Vertical"},
        {"MinWidth","40"}, {"MinHeight","40"}, {"Ratio","50"}, {"Icon","Save"}, {"Appearance","Primary"}, {"Overflow","Never"}, {"Title","Pane"},
        {"CornerMode","Fixed"}, {"ChildCornerMode","Adaptive"}, {"Visibility","Visible"},
        {"LayoutTransform","1,0,0,1,2,3"}, {"RenderTransform","1,0,0,1,2,3"}, {"RenderTransformOrigin","0.5,0.5"},
        {"Opacity","0.8"}, {"FontFamily","Arial"}, {"FontSize","16"}, {"FontWeight","Bold"},
        {"FontStyle","Italic"}, {"FontStretch","Normal"}, {"TextAlignment","Center"},
        {"TextWrapping","Wrap"}, {"TextTrimming","None"}, {"LineHeight","20"}, {"TextDecorations","Underline"},
        {"FlowDirection","RightToLeft"}, {"RowDefinitions","Auto,*"}, {"ColumnDefinitions","*,Auto"},
        {"HorizontalScrollBarVisibility","Auto"}, {"VerticalScrollBarVisibility","Visible"},
        {"Source","sample.png"}, {"Stretch","Uniform"}, {"Data","M 0 0 L 10 10"},
        {"Severity","Warning"}, {"ExpandDirection","Up"}, {"AllowDrop","true"}, {"AcceptsReturn","true"},
        {"CanClose","true"}, {"CanFloat","false"}, {"CanAutoHide","true"}, {"CommandParameter","save"}
    };
    if (auto it = values.find(name); it != values.end()) return it->second;
    if (name.starts_with("Is") || name == "ClipToBounds") return "true";
    if (name == "Background" || name == "BorderBrush" || name == "Foreground" ||
        name == "Fill" || name == "Stroke") return "#123456";
    return "1";
}

void catalog() {
    unsigned cases = 0, errors = 0;
    for (std::string_view name : fleck::schema::visual_attributes) {
        unsigned targets = 0;
        for (unsigned i = 0; i <= UI_TREE_VIEW_ITEM; ++i) {
            const auto kind = static_cast<ui_node_kind>(i);
            if (!ui_node_kind_is_declarable(i) || !devtools::attribute_allowed(kind, name)) continue;
            std::string tag = devtools::control_name(kind);
            std::string node = "<" + tag + " " + std::string(name) + "='" + std::string(kind == UI_ICON && name == "Source" ? "Add" : sample(name)) + "'";
            if (name == "CommandMode") node += " Command='{RoutedCommand Save}'";
            if (name == "Template") node += " xmlns:t='urn:test'";
            node += "/>";
            if (kind == UI_RUN || kind == UI_SPAN) node = "<TextBlock>" + node + "</TextBlock>";
            if (name == "Style" || name == "ItemContainerStyle") {
                const auto target = name == "Style" ? kind : item_container_kind(kind);
                node = std::string("<Window.Resources><Style Key='Example' TargetType='") +
                    devtools::control_name(target) + "'><Setter Property='Opacity' Value='0.8'/>"
                    "</Style></Window.Resources>" + node;
            }
            ++targets;
            ++cases;
            fleck::Page page;
            ui_fleck_diagnostic diagnostic{};
            try {
                if (!fleck::parse(window(node), page, diagnostic)) throw std::runtime_error(diagnostic.message);
                const auto bytes = fleck::compile_resource(page);
                const auto decoded = fleck::read_components(bytes);
                check(fleck::compile_resource(decoded) == bytes, "Changed after round trip: " + node);
            } catch (const std::exception& e) {
                if (++errors <= 25) std::fprintf(stderr, "%s: %s\n", node.c_str(), e.what());
            }
        }
        check(targets != 0, "No target for " + std::string(name));
    }
    std::printf("Checked %u Fleck attribute/element pairs, %u failures\n", cases, errors);
    check(errors == 0, "Literal round trip failed");
}
void runtime(bool binary) {
    const auto xml = window(R"(
        <Window.Resources>
          <Resource Key="Verb" Value="default"/>
          <Style Key="Action" TargetType="Button">
            <Setter Property="CommandParameter" Value="{StaticResource Verb}"/>
          </Style>
          <Style Key="Checked" TargetType="CheckBox">
            <Setter Property="IsChecked" Value="true"/>
            <Style.Triggers>
              <Trigger Property="IsChecked" Value="true"><Setter Property="Opacity" Value="0.5"/></Trigger>
            </Style.Triggers>
          </Style>
        </Window.Resources>
        <StackPanel>
          <Button Id="local" Style="Action" CommandParameter="保存 &amp; 退出"/>
          <Button Id="styled" Style="Action"/>
          <Button Id="empty" CommandParameter=""/>
          <Button Id="number" CommandParameter="007"/>
          <Button Id="escaped" CommandParameter="{}{Binding Name}"/>
          <CheckBox Id="box" Value="true"/>
          <CheckBox Id="alias" IsChecked="true"/>
          <CheckBox Id="byStyle" Style="Checked"/>
          <CheckBox Id="override" Style="Checked" IsChecked="false"/>
          <CheckBox Id="mixed" IsChecked="null" IsThreeState="true"/>
          <Switch Id="switch" Value="false"/>
          <RadioButton Id="radio" Value="true"/>
          <ToggleButton Id="toggle" IsChecked="false"/>
          <Slider Id="fractional" Minimum="-1.5" Maximum="2.75" Value="-0.375" SmallChange="0.125"/>
        </StackPanel>)");
    ui_app_options options{sizeof(options), UI_API_VERSION, UI_SOFTWARE, UI_HEADLESS};
    ui_app* app = nullptr;
    check(ui_app_create(&options, &app) == UI_OK, "Create headless app");
    ui_fleck_diagnostic diagnostic{};
    if (binary) {
        fleck::Page page;
        check(fleck::parse(xml, page, diagnostic), "Parse test page");
        auto bytes = fleck::compile_resource(page);
        check(ui_app_load_fleck_resource(app, bytes.data(), bytes.size(), &diagnostic) == UI_OK, diagnostic.message);
    } else {
        check(ui_app_load_fleck(app, xml.data(), xml.size(), &diagnostic) == UI_OK, diagnostic.message);
    }
    auto find = [&](const char* id) {
        ui_node* node = nullptr;
        check(ui_app_find_fleck_node(app, id, &node) == UI_OK, id);
        return node;
    };
    auto parameter = [&](const char* id, std::string_view expected) {
        ui_binding_value value{};
        check(ui_node_get_property(find(id), UI_PROPERTY_COMMAND_PARAMETER, &value) == UI_OK &&
              value.kind == UI_VALUE_STRING && value.string && value.string == expected, id);
    };
    parameter("styled", "default");
    parameter("local", "保存 & 退出");
    parameter("empty", "");
    parameter("number", "007");
    parameter("escaped", "{Binding Name}");
    auto* slider = find("fractional");
    for (auto [property, expected] : {std::pair{UI_PROPERTY_MINIMUM, -1.5}, {UI_PROPERTY_MAXIMUM, 2.75},
             {UI_PROPERTY_SMALL_CHANGE, .125}, {UI_PROPERTY_VALUE, -.375}}) {
        ui_binding_value value{};
        check(ui_node_get_property(slider, property, &value) == UI_OK &&
              value.kind == UI_VALUE_DOUBLE && value.number == expected, "Fractional slider literal");
    }
    uint32_t integral = 1;
    check(ui_node_get_value(slider, &integral) == UI_OK && integral == 0, "Legacy unsigned read of negative Slider");
    check(ui_node_set_value(slider, 2) == UI_OK && slider->slider_value == 2, "Legacy Slider setter");
    check(devtools::node_properties_json(*find("number")).find(
        R"("name":"CommandParameter","value":"007")") != std::string::npos, "Inspector literal");
    int executions = 0;
    ui_command* command = nullptr;
    auto execute = [](ui_node*, void* context) { ++*static_cast<int*>(context); };
    auto allowed = [](void*, const ui_binding_value* arg) -> uint32_t {
        return arg && arg->kind == UI_VALUE_STRING && std::string_view(arg->string) == "保存 & 退出";
    };
    check(ui_command_create(app, execute, &executions, &command) == UI_OK &&
          ui_command_set_can_execute(command, allowed, nullptr) == UI_OK &&
          ui_node_bind_command(find("local"), command) == UI_OK, "Bind command");
    int other_executions = 0;
    check(ui_node_set_action(find("styled"), execute, &other_executions) == UI_OK, "Bind second button");
    check(ui_app_open_window(app) == UI_OK && ui_app_poll(app, 0) == UI_OK, "Open test page");
    check(ui_app_activate_button(app) == UI_OK && executions == 1, "Execute with local parameter");
    check(ui_node_clear_property(find("local"), UI_PROPERTY_COMMAND_PARAMETER) == UI_OK, "Clear parameter");
    parameter("local", "default");
    uint32_t enabled = 1;
    check(ui_node_get_enabled(find("local"), &enabled) == UI_OK && !enabled &&
          ui_app_activate_button(app) == UI_OK && executions == 1 && other_executions == 0,
          "Same-frame activation must not fall through to the next button");
    check(ui_app_poll(app, 0) == UI_OK && ui_app_activate_button(app) == UI_OK && other_executions == 1,
          "The next frame selects the first available button");
    ui_property_id alias{}, original{};
    check(ui_node_resolve_property(find("alias"), "IsChecked", &alias) == UI_OK &&
          ui_node_resolve_property(find("alias"), "Value", &original) == UI_OK && alias == original,
          "IsChecked must share the Value property");
    check(find("byStyle")->opacity == 0.5 && find("override")->opacity == 1, "IsChecked style and trigger");
    check(find("mixed")->three_state && find("mixed")->value == 2, "Three-state Fleck round trip");
    check(devtools::node_properties_json(*find("mixed")).find(
        R"("name":"IsChecked","value":null)") != std::string::npos, "Inspector indeterminate value");
    for (const auto* id : {"box", "alias", "byStyle", "override", "switch", "radio", "toggle"}) {
        ui_binding_value value{};
        const bool expected = std::string_view(id) == "box" || std::string_view(id) == "radio" ||
            std::string_view(id) == "alias" || std::string_view(id) == "byStyle";
        check(ui_node_get_property(find(id), UI_PROPERTY_VALUE, &value) == UI_OK &&
              value.kind == UI_VALUE_INT && value.integer == (expected ? 1 : 0), id);
    }
    ui_app_destroy(app);
}

void commands(bool binary) {
    const auto xml = window(R"(
      <Window.Resources>
        <Style Key="Important" TargetType="Button">
          <Setter Property="Appearance" Value="Primary"/>
        </Style>
      </Window.Resources>
      <StackPanel>
        <Icon Id="status" Source="{Binding Symbol}" AccessibleName="Document status"/>
        <CommandBar Id="bar" Text="Extras" AccessibleName="File commands" IsEqualWidth="true">
          <Button Id="save" Icon="{Binding Symbol}" Style="Important" AccessibleName="Store" ToolTip="Save file"/>
          <Separator/>
          <ToggleButton Id="pin" Icon="Pin" Text="Pin it" IsEnabled="false"/>
          <Button Id="remove" Icon="Delete" Appearance="Danger" Content="Remove" Overflow="Always"/>
        </CommandBar>
        <Button Id="composite"><StackPanel Orientation="Horizontal"><Icon Source="Search"/><Label Text="Find"/></StackPanel></Button>
      </StackPanel>)");
    ui_app_options options{sizeof(options), UI_API_VERSION, UI_SOFTWARE, UI_HEADLESS};
    ui_app* app = nullptr;
    ui_model* model = nullptr;
    std::string symbol = "Save";
    const ui_model_property prop{sizeof(prop),1,"Symbol", UI_VALUE_STRING, [](void* p, ui_binding_value* v) {
        v->kind = UI_VALUE_STRING;
        v->string = static_cast<std::string*>(p)->c_str();
        return UI_OK;
    }, nullptr, &symbol};
    check(ui_app_create(&options, &app) == UI_OK && ui_model_create(app, &model) == UI_OK &&
          ui_model_add_property(model, &prop) == UI_OK, "Create command model");
    ui_fleck_diagnostic diagnostic{};
    fleck::Page page;
    check(fleck::parse(xml, page, diagnostic), diagnostic.message);
    auto bytes = fleck::compile_resource(page);
    const auto result = binary
        ? ui_app_load_fleck_resource_with_model(app, bytes.data(), bytes.size(), model, nullptr, &diagnostic)
        : ui_app_load_fleck_with_model(app, xml.data(), xml.size(), model, nullptr, &diagnostic);
    check(result == UI_OK, diagnostic.message);
    const auto find = [&](const char* id) {
        ui_node* node = nullptr;
        check(ui_app_find_fleck_node(app, id, &node) == UI_OK, id);
        return node;
    };
    auto* save = find("save");
    auto* status = find("status");
    auto* bar = find("bar");
    check(bar->equal_width && save->appearance == "Primary" && save->icon_name == "Save" &&
          status->icon_name == "Save" && find("remove")->overflow_mode == "Always", "Command initial properties");
    symbol = "Refresh";
    check(ui_model_notify_property_changed(model,"Symbol") == UI_OK && save->icon_name == symbol &&
          status->icon_name == symbol, "Update named icons");
    symbol = "BadIconName";
    check(ui_model_notify_property_changed(model,"Symbol") != UI_OK && save->icon_name == "Refresh" &&
          status->icon_name == "Refresh", "Reject unknown icons without replacing the displayed icon");
    symbol = "Save";
    check(ui_model_notify_property_changed(model,"Symbol") == UI_OK, "Recover valid icons");
    ui_binding_value value{};
    value.kind = UI_VALUE_STRING;
    value.string = "Danger";
    check(ui_node_set_property(save, UI_PROPERTY_APPEARANCE, &value) == UI_OK && save->appearance == "Danger" &&
          ui_node_clear_property(save, UI_PROPERTY_APPEARANCE) == UI_OK && save->appearance == "Primary", "Restore style");
    value.string = "Save";
    check(ui_node_set_property(find("composite"), UI_PROPERTY_ICON, &value) != UI_OK, "Reject competing visual content");
    check(ui_app_open_window(app) == UI_OK && ui_app_poll(app,0) == UI_OK, "Show commands");
    const auto snapshot = [&] {
        size_t size = 0;
        check(ui_host_snapshot(app,nullptr,&size) == UI_OK, "Command snapshot size");
        std::string json(size, '\0');
        check(ui_host_snapshot(app,json.data(),&size) == UI_OK, "Command snapshot");
        return json;
    };
    auto json = snapshot();
    for (const auto* expected : {R"("role":"toolbar","name":"File commands")", R"("role":"button","name":"Extras")",
             R"("role":"button","name":"Store")", R"("role":"button","name":"Find")",
             R"("role":"img","name":"Document status")", R"("name":"Pin it","value":"Pin it","enabled":false)"})
        check(json.find(expected) != json.npos, expected);
    check(json.find("Remove") == json.npos && ui_host_semantic_action(app,find("pin")->debug_id,1) == UI_ERROR_INVALID_STATE,
          "Closed menu items are hidden and disabled commands cannot run");
    check(ui_host_semantic_action(app,bar->debug_id,1) == UI_OK && ui_app_poll(app,0) == UI_OK &&
          snapshot().find("Remove") != std::string::npos, "Accessible More button exposes original items");
    ui_app_destroy(app);
}

void reject_invalid() {
    for (const auto* element : {"<TextBlock CommandParameter='no'/>", "<Button Command='Save'/>",
         "<DataGrid ItemsSource='rows'/>", "<DataGrid SelectedItem='row'/>",
         "<ComboBox SelectedItem='{Binding City}' SelectedValue='{Binding CityId}'/>",
         "<DataGrid SelectedValuePath='City..Id'/>", "<DataGrid SelectionUnit='1'/>",
         "<DataGrid SelectedItems='rows'/>", "<Button DataContext='row'/>",
         "<Icon Source='UnknownSymbol'/>", "<Button Icon='app:'/>", "<Button Appearance='Choose'/>",
         "<Button Icon='Open'><Label Text='x'/></Button>", "<Button Icon='{Binding Glyph}'><Image/></Button>",
         "<CommandBar><TextBlock/></CommandBar>", "<ToggleButton Overflow='Hidden'/>",
         "<CheckBox IsChecked='true' Value='0'/>", "<ToggleButton Value='1' IsChecked='{Binding Flag}'/>",
         "<CheckBox IsChecked='yes'/>", "<Slider IsChecked='true'/>",
         "<CheckBox IsChecked='3'/>", "<Switch Value='2'/>", "<RadioButton IsThreeState='true'/>",
         "<Switch IsChecked='true' Value='false'/>", "<TreeItem IsExpanded='false' Value='1'/>",
         "<ComboBox SelectedIndex='0' Value='0'/>", "<ProgressBar SmallChange='2'/>",
         "<Slider Minimum='5' Maximum='2'/>", "<SpinBox SmallChange='0'/>",
         "<Slider Value='NaN'/>", "<Slider SmallChange='0'/>", "<Slider SmallChange='-0.1'/>",
         "<Slider Minimum='0.125' Value='0.12'/>", "<SpinBox Value='0.125'/>",
         "<ProgressBar Minimum='20' Value='10'/>", "<Slider Maximum='20' Value='21'/>",
         "<Switch Value='yes'/>", "<Slider Value='true'/>", "<ComboBox Value='false'/>"}) {
        fleck::Page page;
        ui_fleck_diagnostic diagnostic{};
        check(!fleck::parse(window(element), page, diagnostic), element);
    }
    for (const auto* element : {"<TextBlock/>", "<Button CommandParameter='{Binding Name}'/>"}) {
        fleck::Page page;
        ui_fleck_diagnostic diagnostic{};
        check(fleck::parse(window(element), page, diagnostic), element);
        page.root.properties["CommandParameter"] = "conflict";
        const auto bytes = fleck::compile_resource(page);
        try {
            (void)fleck::read_components(bytes);
            check(false, "Accepted invalid parameter on " + std::string(element));
        } catch (const std::range_error&) {
            // A resource cannot bypass the target or duplicate declaration rules.
        }
    }
}
}

int main() {
    catalog();
    runtime(false);
    runtime(true);
    commands(false);
    commands(true);
    reject_invalid();
}
