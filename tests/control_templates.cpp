#include <sunfleck/property_model.hpp>
#include "../src/fleck.h"
#include <cstdio>
#include <stdexcept>

using namespace sunfleck;
#define CHECK(expr) do { if (!(expr)) throw std::runtime_error(std::to_string(__LINE__) + ": " #expr); } while (false)
#define OK(expr) CHECK((expr) == UI_OK)

static void load(App& app, std::string_view xml, bool compiled, ui_model* model = nullptr)
{
    ui_fleck_diagnostic error{};
    if (compiled) {
        fleck::Page page;
        CHECK(fleck::parse(xml,page,error));
        const auto bytes = fleck::compile_resource(page);
        if (model) OK(ui_app_load_fleck_resource_with_model(app.nativeHandle(),bytes.data(),bytes.size(),model,nullptr,&error));
        else OK(ui_app_load_fleck_resource(app.nativeHandle(),bytes.data(),bytes.size(),&error));
    } else if (model) {
        OK(ui_app_load_fleck_with_model(app.nativeHandle(),xml.data(),xml.size(),model,nullptr,&error));
    } else {
        app.loadFleck(xml);
    }
}

static void component_styles(bool compiled)
{
    App app(UI_SOFTWARE,true);
    constexpr std::string_view face = R"(<ControlTemplate xmlns="urn:sunfleck:v1" xmlns:c="urn:test"
        Class="BadgeFace" Namespace="urn:test" TargetType="c:Badge">
        <TextBlock Id="level" Text="{TemplateBinding Level}"/>
    </ControlTemplate>)";
    ui_fleck_resource_entry resource{"badge.fleck",face.data(),face.size()};
    OK(ui_app_register_fleck_resources(app.nativeHandle(),&resource,1,nullptr));
    ui_component_property level{};
    level.name = "Level";
    level.default_value.kind = UI_VALUE_INT;
    level.default_mode = UI_BIND_ONE_WAY;
    ui_component_type type{};
    type.struct_size = sizeof(type);
    type.version = UI_COMPONENT_TYPE_VERSION;
    type.namespace_uri = "urn:test";
    type.name = "Badge";
    type.template_namespace = "urn:test";
    type.template_name = "BadgeFace";
    type.properties = &level;
    type.property_count = 1;
    OK(ui_app_register_component_type(app.nativeHandle(),&type));
    load(app,R"(<Window xmlns="urn:sunfleck:v1" xmlns:c="urn:test" xmlns:t="urn:test">
        <Window.Resources>
            <Style TargetType="c:Badge"><Setter Property="Level" Value="2"/></Style>
            <Style Key="base" TargetType="c:Badge"><Setter Property="Opacity" Value="0.5"/></Style>
            <Style Key="large" TargetType="t:Badge" BasedOn="base">
                <Setter Property="Level" Value="8"/>
                <Setter Property="Template" Value="t:BadgeFace"/>
            </Style>
        </Window.Resources>
        <StackPanel><t:Badge Id="implicit"/><c:Badge Id="explicit" Style="large" Level="10"/></StackPanel>
    </Window>)",compiled);
    auto node = app.findFleckNode("explicit");
    CHECK(node.propertyValue(UI_PROPERTY_OPACITY).number == .5);
    ui_component* badge = nullptr;
    ui_binding_value value{};
    OK(ui_node_get_component(app.findFleckNode("implicit").nativeHandle(),&badge));
    OK(ui_component_get_property(badge,"Level",&value));
    CHECK(value.integer == 2);
    OK(ui_node_get_component(node.nativeHandle(),&badge));
    OK(ui_component_get_property(badge,"Level",&value));
    CHECK(value.integer == 10);
    OK(ui_component_clear_property_layer(badge,"Level",UI_PRECEDENCE_LOCAL));
    OK(ui_component_get_property(badge,"Level",&value));
    CHECK(value.integer == 8);
    ui_property_source source{};
    OK(ui_component_get_property_source(badge,"Level",&source));
    CHECK(source == UI_PROPERTY_SOURCE_STYLE);
}

static void data_triggers(bool compiled)
{
    App app(UI_SOFTWARE,true);
    PropertyModel model(app);
    bool busy = true;
    int count = 0;
    model.property("Busy",[&] { return busy; });
    model.property("Count",[&] { return count; });
    load(app,R"(<Window xmlns="urn:sunfleck:v1">
        <Window.Resources>
            <Style TargetType="Button">
                <Setter Property="Opacity" Value="0.75"/>
                <Style.Triggers>
                    <MultiDataTrigger>
                        <MultiDataTrigger.Conditions>
                            <Condition Binding="{Binding Busy}" Value="true"/>
                            <Condition Binding="{Binding Count}" Value="2"/>
                        </MultiDataTrigger.Conditions>
                        <Setter Property="Opacity" Value="0.25"/>
                    </MultiDataTrigger>
                </Style.Triggers>
            </Style>
        </Window.Resources>
        <Grid Id="scope"><Button Id="save"/></Grid>
    </Window>)",compiled,model.nativeHandle());
    auto save = app.findFleckNode("save"), scope = app.findFleckNode("scope");
    const auto opacity = [&] { return save.propertyValue(UI_PROPERTY_OPACITY).number; };
    CHECK(opacity() == .75);
    count = 2;
    model.notify("Count");
    CHECK(opacity() == .25);
    busy = false;
    model.notify("Busy");
    CHECK(opacity() == .75);
    scope.setDataContext(nullptr);
    busy = true;
    model.notify("Busy");
    CHECK(opacity() == .75);
    scope.clearDataContext();
    CHECK(opacity() == .25);
    count = 3;
    model.notify("Count");
    CHECK(opacity() == .75);
}

int main() try {
    for (auto condition : {"", "<Condition Binding='{Binding Busy, Mode=TwoWay}' Value='true'/>",
                           "<Condition Binding='{Binding Busy}' Value='true'/><Condition Binding='{Binding Busy}' Value='false'/>"}) {
        auto xml = std::string("<Window xmlns='urn:sunfleck:v1'><Window.Resources><Style TargetType='Button'>"
            "<MultiDataTrigger><MultiDataTrigger.Conditions>") + condition + "</MultiDataTrigger.Conditions>"
            "<Setter Property='Opacity' Value='0.5'/></MultiDataTrigger></Style></Window.Resources><Button/></Window>";
        fleck::Page page;
        ui_fleck_diagnostic diagnostic{};
        CHECK(!fleck::parse(xml,page,diagnostic));
    }
    for (bool compiled : {false,true}) {
        data_triggers(compiled);
        component_styles(compiled);
    }
    return 0;
} catch (const std::exception& error) {
    std::fprintf(stderr,"Control templates: %s\n",error.what());
    return 1;
}
