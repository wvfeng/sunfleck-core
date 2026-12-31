#include <sunfleck/property_model.hpp>
#include "../src/fleck.h"
#include <cstdio>
#include <stdexcept>

using namespace sunfleck;

#define CHECK(expr) do { if (!(expr)) throw std::runtime_error(std::to_string(__LINE__) + ": " #expr); } while (false)
#define OK(expr) CHECK((expr) == UI_OK)

static void load(App& app, PropertyModel& model, const std::string& xml, bool compiled)
{
    ui_fleck_diagnostic diagnostic{};
    if (compiled) {
        fleck::Page page;
        CHECK(fleck::parse(xml, page, diagnostic));
        const auto bytes = fleck::compile_resource(page);
        OK(ui_app_load_fleck_resource_with_model(app.nativeHandle(), bytes.data(), bytes.size(),
                                                 model.nativeHandle(), nullptr, &diagnostic));
    } else {
        OK(ui_app_load_fleck_with_model(app.nativeHandle(), xml.data(), xml.size(),
                                        model.nativeHandle(), nullptr, &diagnostic));
    }
    app.openWindow();
    OK(ui_host_resize(app.nativeHandle(), 500, 280, 96));
    OK(ui_host_focus(app.nativeHandle(), 1));
    app.poll(0);
}

static void edit(App& app, Node input, const std::string& value)
{
    input.focus();
    app.poll(0);
    ui_host_text_state text{};
    text.struct_size = sizeof(text);
    text.version = 1;
    OK(ui_host_text_read(app.nativeHandle(), &text));
    CHECK(text.active);
    const auto length = static_cast<uint32_t>(value.size());
    OK(ui_host_text_update(app.nativeHandle(), text.session, text.revision, value.c_str(), length, length, length, 0));
}

static void source_only(bool compiled)
{
    App app(UI_SOFTWARE, true);
    int count = 7, writes = 0;
    PropertyModel model(app);
    model.property("Count", [&] { return count; }, [&](int value) { count = value; ++writes; });
    load(app, model, R"(<Window xmlns="urn:sunfleck:v1"><StackPanel>
        <TextBox Id="input" Text="{Binding Count, Mode=OneWayToSource, UpdateSourceTrigger=Explicit}"/>
        <TextBox Id="other" Text="14"/>
        <TextBlock Id="label" Text="{Binding Count}"/>
    </StackPanel></Window>)", compiled);
    auto input = app.findFleckNode("input");
    auto other = app.findFleckNode("other");
    auto label = app.findFleckNode("label");
    CHECK(input.text().empty() && writes == 0 && label.text() == "7");
    model.bind(other, UI_PROPERTY_TEXT, "Count", UI_BIND_ONE_WAY_TO_SOURCE);
    CHECK(other.text() == "14" && count == 7);
    other.updateSource(UI_PROPERTY_TEXT);
    CHECK(count == 14 && writes == 1 && label.text() == "14" && input.text().empty());
    edit(app, input, "3x");
    CHECK(ui_node_update_source(input.nativeHandle(), UI_PROPERTY_TEXT) == UI_ERROR_INVALID_ARGUMENT);
    CHECK(count == 14 && writes == 1 && input.text() == "3x");
    edit(app, input, "31");
    count = 17;
    model.notify("Count");
    CHECK(input.text() == "31" && label.text() == "17" && other.text() == "14");
    input.updateSource(UI_PROPERTY_TEXT);
    CHECK(count == 31 && writes == 2);
    edit(app, other, "23");
    CHECK(count == 23 && writes == 3 && input.text() == "31");
    const ui_binding_options invalid{sizeof(invalid), 1, UI_PROPERTY_TEXT, "Count",
                                    UI_BIND_ONE_WAY_TO_SOURCE, UI_UPDATE_EXPLICIT, ""};
    CHECK(ui_node_bind_property(label.nativeHandle(), model.nativeHandle(), &invalid) == UI_ERROR_INVALID_ARGUMENT);
}

int main() try
{
    for (bool compiled : {false, true}) {
        source_only(compiled);
    }
    return 0;
} catch (const std::exception& error) {
    std::fprintf(stderr, "Reverse binding: %s\n", error.what());
    return 1;
}
