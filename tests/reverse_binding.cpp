#include <sunfleck/property_model.hpp>
#include "../src/fleck.h"
#include <charconv>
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
    OK(ui_node_set_binding_group(input.nativeHandle(), ""));
    edit(app, input, "45");
    auto nested = UI_OK;
    auto reject = [](void* context, ui_node* root, ui_binding_group_phase phase, ui_model*, const char*) {
        if (phase != UI_GROUP_VALIDATING) return UI_OK;
        *static_cast<ui_result*>(context) = ui_node_update_source(root, UI_PROPERTY_TEXT);
        return UI_ERROR_INVALID_ARGUMENT;
    };
    CHECK(ui_binding_group_validate_without_update(input.nativeHandle(), reject, &nested) == UI_ERROR_INVALID_ARGUMENT);
    int dirty = 0;
    OK(ui_binding_group_is_dirty(input.nativeHandle(), &dirty));
    CHECK(nested == UI_ERROR_INVALID_STATE && dirty && count == 23 && writes == 3 && input.text() == "45");
    OK(ui_binding_group_commit_edit(input.nativeHandle(), nullptr, nullptr));
    CHECK(count == 45 && writes == 4 && label.text() == "45");
    const ui_binding_options invalid{sizeof(invalid), 1, UI_PROPERTY_TEXT, "Count",
                                    UI_BIND_ONE_WAY_TO_SOURCE, UI_UPDATE_EXPLICIT, ""};
    CHECK(ui_node_bind_property(label.nativeHandle(), model.nativeHandle(), &invalid) == UI_ERROR_INVALID_ARGUMENT);
}

struct Pair {
    int first = 7, second = 8, writes = 0, conversions = 0;
    std::string display;
    static ui_result format(void* data, const ui_binding_value* values, uint32_t count, ui_binding_value* result)
    {
        if (count != 2 || values[0].kind != UI_VALUE_INT || values[1].kind != UI_VALUE_INT)
            return UI_ERROR_INVALID_ARGUMENT;
        auto& pair = *static_cast<Pair*>(data);
        pair.display = std::to_string(values[0].integer) + "," + std::to_string(values[1].integer);
        result->kind = UI_VALUE_STRING;
        result->string = pair.display.c_str();
        return UI_OK;
    }
    static ui_result split(void* data, const ui_binding_value* value, uint32_t count, ui_binding_value* outputs)
    {
        if (count != 2 || value->kind != UI_VALUE_STRING) return UI_ERROR_INVALID_ARGUMENT;
        ++static_cast<Pair*>(data)->conversions;
        const std::string_view text(value->string);
        const auto comma = text.find(',');
        if (comma == text.npos) return UI_ERROR_INVALID_ARGUMENT;
        size_t index = 0;
        for (const auto part : {text.substr(0, comma), text.substr(comma + 1)}) {
            auto& output = outputs[index++];
            output.kind = UI_VALUE_INT;
            const auto end = part.data() + part.size();
            const auto result = std::from_chars(part.data(), end, output.integer);
            if (result.ec != std::errc{} || result.ptr != end) return UI_ERROR_INVALID_ARGUMENT;
        }
        return UI_OK;
    }
};

static void multi(bool compiled)
{
    App app(UI_SOFTWARE, true);
    Pair pair;
    PropertyModel model(app);
    model.property("First", [&] { return pair.first; }, [&](int value) {
        ++pair.writes;
        pair.first = value;
        pair.second = 88; // Also mutates the sibling when restoring the original first value.
        if (value == 22) throw std::runtime_error("reject after changing sibling");
    });
    model.property("Second", [&] { return pair.second; }, [&](int value) {
        ++pair.writes;
        pair.second = value;
        if (value == 99) throw std::runtime_error("reject after mutation");
    });
    model.addConverter("Pair", UI_VALUE_STRING, Pair::format, &pair);
    model.setMultiConvertBack("Pair", Pair::split, &pair);
    load(app, model, R"(<Window xmlns="urn:sunfleck:v1"><StackPanel>
        <TextBox Id="input"><TextBox.Text>
          <MultiBinding Converter="Pair" Mode="TwoWay" UpdateSourceTrigger="Explicit">
            <Binding Path="First"/><Binding Path="Second"/>
          </MultiBinding>
        </TextBox.Text></TextBox>
        <TextBox Id="other"/>
    </StackPanel></Window>)", compiled);
    auto input = app.findFleckNode("input");
    auto other = app.findFleckNode("other");
    const char* paths[] = {"First", "Second"};
    model.addMultiBinding("Combined", "Pair", paths);
    model.bind(other, UI_PROPERTY_TEXT, "Combined", UI_BIND_TWO_WAY, UI_UPDATE_PROPERTY_CHANGED);
    CHECK(input.text() == "7,8" && other.text() == "7,8");
    for (const std::string draft : {"11,12x", "11,2147483648"}) {
        edit(app, input, draft);
        CHECK(ui_node_update_source(input.nativeHandle(), UI_PROPERTY_TEXT) == UI_ERROR_INVALID_ARGUMENT);
        model.notify("First");
        CHECK(pair.first == 7 && pair.second == 8 && pair.writes == 0 && input.text() == draft);
    }
    for (const std::string draft : {"11,99", "22,12"}) {
        edit(app, input, draft);
        CHECK(ui_node_update_source(input.nativeHandle(), UI_PROPERTY_TEXT) == UI_ERROR_INVALID_STATE);
        CHECK(model.takeError() && pair.first == 7 && pair.second == 8);
        CHECK(input.text() == draft && other.text() == "7,8");
    }
    // The second proposal initially matches the model, but the first setter changes it.
    edit(app, input, "23,8");
    input.updateSource(UI_PROPERTY_TEXT);
    CHECK(pair.first == 23 && pair.second == 8 && other.text() == "23,8");
    edit(app, input, "11,12");
    input.updateSource(UI_PROPERTY_TEXT);
    CHECK(pair.first == 11 && pair.second == 12 && other.text() == "11,12");
    edit(app, other, "13,");
    app.poll(0);
    CHECK(pair.first == 11 && pair.second == 12 && other.text() == "13,");
    edit(app, other, "13,14");
    CHECK(pair.first == 13 && pair.second == 14 && input.text() == "13,14");
    OK(ui_node_set_binding_group(input.nativeHandle(), ""));
    edit(app, input, "21,22");
    const int before = pair.conversions;
    OK(ui_binding_group_validate_without_update(input.nativeHandle(), nullptr, nullptr));
    CHECK(pair.conversions == before + 1 && pair.first == 13 && pair.second == 14);
    OK(ui_binding_group_commit_edit(input.nativeHandle(), nullptr, nullptr));
    CHECK(pair.conversions == before + 2 && pair.first == 21 && pair.second == 22 && other.text() == "21,22");
    const auto writes = pair.writes;
    OK(ui_binding_group_begin_edit(input.nativeHandle()));
    edit(app, input, "021,022");
    OK(ui_binding_group_update_sources(input.nativeHandle(), nullptr, nullptr));
    OK(ui_binding_group_cancel_edit(input.nativeHandle()));
    CHECK(pair.writes == writes && input.text() == "21,22");
    model.addConverter("Display", UI_VALUE_STRING, Pair::format, &pair);
    model.addMultiBinding("ReadOnly", "Display", paths);
    const ui_binding_options invalid{sizeof(invalid), 1, UI_PROPERTY_TEXT, "ReadOnly",
                                    UI_BIND_TWO_WAY, UI_UPDATE_EXPLICIT, ""};
    CHECK(ui_node_bind_property(input.nativeHandle(), model.nativeHandle(), &invalid) == UI_ERROR_INVALID_ARGUMENT);
}

int main() try
{
    for (bool compiled : {false, true}) {
        source_only(compiled);
        multi(compiled);
    }
    return 0;
} catch (const std::exception& error) {
    std::fprintf(stderr, "Reverse binding: %s\n", error.what());
    return 1;
}
