#include <sunfleck/decimal.hpp>
#include <sunfleck/property_model.hpp>
#include "../src/fleck.h"
#include <cstdio>
#include <stdexcept>

using namespace sunfleck;

#define CHECK(expr) do { if (!(expr)) throw std::runtime_error(std::to_string(__LINE__) + ": " #expr); } while (false)
#define OK(expr) CHECK((expr) == UI_OK)

static void verify(ui_component* component, const decimal& expected)
{
    ui_binding_value value{};
    OK(ui_component_get_property(component, "Reading", &value));
    CHECK(value.kind == UI_VALUE_DECIMAL && decimal(ui_value_as_decimal(value)) == expected);
    ui_node* display{};
    OK(ui_component_find_node(component, "display", &display));
    uint32_t length = 0;
    OK(ui_node_get_text(display, nullptr, &length));
    std::string text(length, '\0');
    OK(ui_node_get_text(display, text.data(), &length));
    text.resize(length - 1);
    CHECK(text == expected.toString());
}

static void exercise(bool binary)
{
    App app(UI_SOFTWARE, true);
    auto* native = app.nativeHandle();
    const decimal initial("-0.1234567890123456789012345678901234");
    decimal reading("9007199254740993.12345678901234567");
    unsigned writes = 0;
    PropertyModel model(app);
    model.property("Measurement", [&] { return reading; }, [&](decimal value) {
        reading = value;
        ++writes;
    });
    CHECK(model.describe("Sensor").find("\"type\":\"decimal\"") != std::string::npos);
    constexpr char layout[] = R"(<ControlTemplate xmlns="urn:sunfleck:v1" xmlns:c="urn:test"
        Class="Example.MeterTemplate" Namespace="urn:test" TargetType="c:Meter">
        <TextBlock Id="display" Text="{TemplateBinding Reading}"/>
    </ControlTemplate>)";
    constexpr char xml[] = R"(<Window xmlns="urn:sunfleck:v1" xmlns:c="urn:test">
        <StackPanel>
            <c:Meter Id="initial"/>
            <c:Meter Id="literal" Reading="12345678901234567890123456789012.34"/>
            <c:Meter Id="bound" Reading="{Binding Measurement, Mode=TwoWay}"/>
        </StackPanel>
    </Window>)";
    ui_fleck_diagnostic diagnostic{};
    ui_result status{};
    if (binary) {
        fleck::Page page, resource;
        CHECK(fleck::parse(xml, page, diagnostic));
        CHECK(fleck::parse(layout, resource, diagnostic));
        page.resources.push_back(std::move(resource));
        page.component_manifest = R"({"version":1,"types":[{
            "namespace":"urn:test","name":"Meter","template":"MeterTemplate",
            "properties":[{"name":"Reading","type":"decimal","mode":"TwoWay",
                "default":"-0.1234567890123456789012345678901234"}]}]})";
        const auto bytes = fleck::compile_resource(page);
        status = ui_app_load_fleck_resource_with_model(native, bytes.data(), bytes.size(),
                                                       model.nativeHandle(), nullptr, &diagnostic);
    } else {
        ui_fleck_resource_entry entry{"meter.fleck", layout, sizeof(layout) - 1};
        OK(ui_app_register_fleck_resources(native, &entry, 1, &diagnostic));
        ui_component_property property{};
        property.name = "Reading";
        property.default_mode = UI_BIND_TWO_WAY;
        property.default_value = ui_value_from_decimal(initial.nativeValue());
        ui_component_type type{};
        type.struct_size = sizeof(type);
        type.version = UI_COMPONENT_TYPE_VERSION;
        type.namespace_uri = type.template_namespace = "urn:test";
        type.name = "Meter";
        type.template_name = "MeterTemplate";
        type.properties = &property;
        type.property_count = 1;
        OK(ui_app_register_component_type(native, &type));
        status = ui_app_load_fleck_with_model(native, xml, sizeof(xml) - 1,
                                              model.nativeHandle(), nullptr, &diagnostic);
    }
    if (status != UI_OK) std::fprintf(stderr, "%s\n", diagnostic.message);
    OK(status);
    auto component = [&](const char* id) {
        ui_component* result{};
        OK(ui_node_get_component(app.findFleckNode(id).nativeHandle(), &result));
        return result;
    };
    verify(component("initial"), initial);
    verify(component("literal"), decimal("12345678901234567890123456789012.34"));
    auto* bound = component("bound");
    verify(bound, reading);
    ui_component_property_descriptor metadata{};
    metadata.struct_size = sizeof(metadata);
    metadata.version = 1;
    OK(ui_component_describe_property(bound, "Reading", &metadata));
    CHECK(metadata.kind == UI_VALUE_DECIMAL && metadata.default_value.kind == UI_VALUE_DECIMAL);
    CHECK(decimal(ui_value_as_decimal(metadata.default_value)) == initial);
    CHECK((metadata.flags & UI_PROPERTY_TWO_WAY) && !(metadata.flags & UI_PROPERTY_ANIMATABLE));
    reading = decimal("9007199254740993.12345678901234568");
    model.notify("Measurement");
    verify(bound, reading);
    CHECK(writes == 0);
    const decimal updated("-99999999999999999999999999999999.99");
    auto value = ui_value_from_decimal(updated.nativeValue());
    OK(ui_component_set_property(bound, "Reading", &value));
    CHECK(writes == 1 && reading == updated);
    verify(bound, updated);
    ui_binding_value approximate{};
    approximate.kind = UI_VALUE_DOUBLE;
    approximate.number = 1.25;
    CHECK(ui_component_set_property(bound, "Reading", &approximate) == UI_ERROR_INVALID_ARGUMENT);
    CHECK(writes == 1 && reading == updated);
    verify(bound, updated);
}

int main() try
{
    exercise(false);
    exercise(true);
    return 0;
} catch (const std::exception& error) {
    std::fprintf(stderr, "Decimal component: %s\n", error.what());
    return 1;
}
