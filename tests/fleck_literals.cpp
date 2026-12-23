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
        {"Command","{RoutedCommand Save}"}, {"CommandMode","Sync"}, {"SelectionMode","Multiple"},
        {"RowDepthPath","Depth"}, {"Spacing","Theme"}, {"Margin","1,2,3,4"}, {"Dock","Left"},
        {"HorizontalAlignment","Left"}, {"VerticalAlignment","Top"}, {"Orientation","Vertical"},
        {"MinWidth","40"}, {"MinHeight","40"}, {"Ratio","50"}, {"Icon","file"}, {"Title","Pane"},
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
        for (unsigned i = 0; i <= UI_EXPANDER; ++i) {
            const auto kind = static_cast<ui_node_kind>(i);
            if (!ui_node_kind_is_declarable(i) || kind == UI_ICON || !devtools::attribute_allowed(kind, name)) continue;
            std::string tag = devtools::control_name(kind);
            std::string node = "<" + tag + " " + std::string(name) + "='" + std::string(sample(name)) + "'";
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
        </Window.Resources>
        <StackPanel>
          <Button Id="local" Style="Action" CommandParameter="保存 &amp; 退出"/>
          <Button Id="styled" Style="Action"/>
          <Button Id="empty" CommandParameter=""/>
          <Button Id="number" CommandParameter="007"/>
          <Button Id="escaped" CommandParameter="{}{Binding Name}"/>
          <CheckBox Id="box" Value="true"/>
          <Switch Id="switch" Value="false"/>
          <RadioButton Id="radio" Value="true"/>
          <ToggleButton Id="toggle" Value="false"/>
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
    check(ui_app_open_window(app) == UI_OK && ui_app_poll(app, 0) == UI_OK, "Open test page");
    check(ui_app_activate_button(app) == UI_OK && executions == 1, "Execute with local parameter");
    check(ui_node_clear_property(find("local"), UI_PROPERTY_COMMAND_PARAMETER) == UI_OK, "Clear parameter");
    parameter("local", "default");
    uint32_t enabled = 1;
    check(ui_node_get_enabled(find("local"), &enabled) == UI_OK && !enabled &&
          ui_app_activate_button(app) == UI_OK && executions == 1, "Recheck CanExecute after style fallback");
    for (const auto* id : {"box", "switch", "radio", "toggle"}) {
        ui_binding_value value{};
        const bool expected = std::string_view(id) == "box" || std::string_view(id) == "radio";
        check(ui_node_get_property(find(id), UI_PROPERTY_VALUE, &value) == UI_OK &&
              value.kind == UI_VALUE_INT && value.integer == (expected ? 1 : 0), id);
    }
    ui_app_destroy(app);
}

void reject_invalid() {
    for (const auto* element : {"<TextBlock CommandParameter='no'/>", "<Button Command='Save'/>",
         "<DataGrid ItemsSource='rows'/>", "<DataGrid SelectedItem='row'/>",
         "<DataGrid SelectedItems='rows'/>", "<Button DataContext='row'/>",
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
    reject_invalid();
}
