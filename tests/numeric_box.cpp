#include <sunfleck/numeric_box.hpp>
#include <sunfleck/property_model.hpp>
#include "../src/fleck.h"
#include <cstdio>
#include <stdexcept>

using namespace sunfleck;
#define CHECK(test) do { if (!(test)) throw std::runtime_error(#test); } while (false)

void standalone()
{
    App app(UI_SOFTWARE, true);
    NumericBox box(app, {.minimum = -1, .maximum = 1, .step = decimal("0.1"),
                         .nullable = true, .displayDigits = 2, .decimalSeparator = ','});
    CHECK(!box.value());
    for (int i = 0; i < 10; ++i) box.step(1);
    CHECK(!box.value() && box.tryCommit() && box.value() == decimal(1));
    CHECK(box.editor().text() == "1,00");
    CHECK(ui_numeric_box_step(box.editor().nativeHandle(), 1) == UI_ERROR_INVALID_ARGUMENT);
    box.edit("1,01");
    CHECK(!box.tryCommit() && box.editor().text() == "1,01");
    box.cancel();
    CHECK(box.editor().text() == "1,00");
    box.edit("-0,125");
    CHECK(box.tryCommit() && box.editor().text() == "-0,12" && box.value() == decimal("-0.125"));
    box.edit("1.2");
    CHECK(!box.tryCommit());
    box.edit("");
    CHECK(box.tryCommit() && !box.value());
    box.edit("0,00000000000000000000000000000000001");
    CHECK(box.tryCommit() && box.editor().text() == "0,00" && box.value() != decimal(0));
    CHECK(ui_numeric_box_step(box.editor().nativeHandle(), 1) == UI_ERROR_DECIMAL_INEXACT);
    CHECK(ui_numeric_box_step(box.editor().nativeHandle(), 0) == UI_ERROR_INVALID_ARGUMENT);
    ui_numeric_options invalid{};
    CHECK(ui_numeric_box_configure(box.editor().nativeHandle(), &invalid) == UI_ERROR_INVALID_ARGUMENT);
    NumericBox other(app);
    other.edit("");
    CHECK(!other.tryCommit());
    other.edit("0.12345678901234567890123456789012345");
    CHECK(!other.tryCommit());
}

void page(bool binary)
{
    App app(UI_SOFTWARE, true);
    PropertyModel model(app);
    std::optional<decimal> value = decimal("0.125");
    int writes = 0;
    model.property("Amount", [&] { return value; }, [&](std::optional<decimal> n) { value=n; ++writes; });
    const std::string xml = R"(<Window xmlns="urn:sunfleck:v1" Width="400" Height="300">
        <StackPanel>
          <NumericBox Id="number" Minimum="-10" Maximum="10" Step="0.1" Nullable="true"
                      DecimalSeparator="," DisplayDigits="2"
                      Value="{Binding Amount, Mode=TwoWay, UpdateSourceTrigger=Explicit}"/>
          <NumericBox Id="literal" Value="1234567890123456789012345678901234"/>
          <NumericBox Id="live" Nullable="true" DecimalSeparator="," DisplayDigits="3"
                      Value="{Binding Amount, Mode=TwoWay, UpdateSourceTrigger=PropertyChanged}"/>
          <Button Id="next" Content="Next"/>
        </StackPanel></Window>)";
    auto* native = app.nativeHandle();
    ui_fleck_diagnostic diag{};
    if (binary) {
        fleck::Page parsed;
        CHECK(fleck::parse(xml, parsed, diag));
        const auto bytes = fleck::compile_resource(parsed);
        CHECK(ui_app_load_fleck_resource_with_model(native, bytes.data(), bytes.size(), model.nativeHandle(), nullptr, &diag) == UI_OK);
    } else {
        CHECK(ui_app_load_fleck_with_model(native, xml.data(), xml.size(), model.nativeHandle(), nullptr, &diag) == UI_OK);
    }
    auto field = app.findFleckNode("number"), button = app.findFleckNode("next");
    NumericBox box(field);
    CHECK(NumericBox(app.findFleckNode("literal")).value() == decimal("1234567890123456789012345678901234"));
    app.openWindow();
    CHECK(ui_host_focus(native, 1) == UI_OK);
    app.poll(0);
    CHECK(field.text() == "0,12");
    field.focus();
    CHECK(field.text() == "0,125");
    CHECK(app.hostKeyDown(UI_KEY_UP) && field.text() == "0,225" && writes == 0);
    button.focus();
    app.poll(0);
    CHECK(writes == 0 && field.text() == "0,225");
    field.focus();
    CHECK(app.hostKeyDown(UI_KEY_ESCAPE) && field.text() == "0,125" && writes == 0);
    box.edit("11");
    CHECK(!box.tryCommit() && value == decimal("0.125") && field.text() == "11");
    CHECK(field.validation(UI_PROPERTY_TEXT).code == "invalid_source_value");
    box.edit("1,2345");
    CHECK(app.hostKeyDown(UI_KEY_ENTER) && value == decimal("1.2345") && writes == 1);
    button.focus();
    app.poll(0);
    CHECK(field.text() == "1,23" && box.value() == value);
    CHECK(box.tryCommit() && writes == 1 && value == decimal("1.2345"));
    field.focus();
    CHECK(field.text() == "1,2345");
    box.edit("");
    CHECK(box.tryCommit());
    CHECK(!value);
    CHECK(!box.value());
    value = decimal("2.5");
    CHECK(ui_model_notify_property_changed(model.nativeHandle(), "Amount") == UI_OK);
    CHECK(box.value() == value && field.text() == "2,5");

    auto live = app.findFleckNode("live");
    live.focus();
    auto type = [&](std::string text, decimal expected) {
        ui_host_text_state state{sizeof(ui_host_text_state), 1};
        CHECK(ui_host_text_read(native, &state) == UI_OK && state.active);
        auto n = static_cast<uint32_t>(text.size());
        CHECK(ui_host_text_update(native, state.session, state.revision, text.c_str(), n, n, n, 0) == UI_OK);
        CHECK(live.text() == text && value == expected && NumericBox(live).value() == expected);
        CHECK(box.value() == expected);
        CHECK(ui_host_text_read(native, &state) == UI_OK && state.selection_start == n && state.selection_end == n);
    };
    type("1", 1);
    type("1,", 1);
    type("1,2", decimal("1.2"));
    type("1,20", decimal("1.2"));
    button.focus();
    app.poll(0);
    CHECK(live.text() == "1,200");
}
int main() try {
    standalone();
    page(false);
    page(true);
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr, "NumericBox: %s\n", e.what());
    return 1;
}
