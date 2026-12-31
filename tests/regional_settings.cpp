#include <sunfleck/date_picker.hpp>
#include <sunfleck/numeric_box.hpp>
#include "../src/fleck.h"
#include <cstdio>
#include <stdexcept>

using namespace sunfleck;
#define CHECK(x) do { if (!(x)) throw std::runtime_error(std::to_string(__LINE__) + ": " #x); } while (false)

static void markup(bool compiled)
{
    App app(UI_SOFTWARE,true);
    app.setCulture("en-US");
    const std::string xml = R"(<Window xmlns="urn:sunfleck:v1" Width="320" Height="240">
        <NumericBox Id="box" Culture="fr-FR" Value="21.5"/></Window>)";
    if (compiled) {
        fleck::Page page;
        ui_fleck_diagnostic diagnostic{};
        CHECK(fleck::parse(xml,page,diagnostic));
        const auto data = fleck::compile_resource(page);
        CHECK(ui_app_load_fleck_resource_with_model(app.nativeHandle(),data.data(),data.size(),nullptr,nullptr,&diagnostic) == UI_OK);
    } else app.loadFleck(xml);
    CHECK(app.findFleckNode("box").text() == "21,5");
}

int main() try
{
    App app(UI_SOFTWARE,true);
    App separate(UI_SOFTWARE,true);
    app.setCulture("de-de");
    CHECK(app.culture() == "de-DE" && separate.culture().empty());
    const auto leap = std::chrono::year(2024)/2/29;
    DatePicker picker(app,{.value=leap});
    CHECK(picker.editor().text() == "29.02.2024" && picker.grid().child(UI_VISUAL_TREE,0).text() == "Mo");
    NumericBox amount(app);
    amount.edit("12,5");
    CHECK(ui_app_set_culture(app.nativeHandle(),"en-US") == UI_ERROR_INVALID_STATE);
    CHECK(amount.editor().text() == "12,5" && picker.root().culture() == "de-DE");
    CHECK(amount.tryCommit());
    picker.edit("29.02.2023");
    CHECK(!picker.tryCommit());
    CHECK(ui_app_set_culture(app.nativeHandle(),"en-US") == UI_ERROR_INVALID_STATE);
    picker.cancel();
    app.setCulture("en-US");
    CHECK(amount.editor().text() == "12.5");
    CHECK(picker.editor().text() == "02/29/2024" && picker.grid().child(UI_VISUAL_TREE,0).text() == "Su");
    picker.edit("12/31/2024");
    CHECK(picker.tryCommit() && picker.value() == std::chrono::year(2024)/12/31);
    picker.root().setCulture("en-GB");
    CHECK(picker.editor().text() == "31/12/2024");
    app.setCulture("ja-JP");
    CHECK(picker.root().culture() == "en-GB");
    picker.root().setCulture(nullptr);
    CHECK(picker.editor().text() == "2024/12/31");
    CHECK(ui_app_set_culture(app.nativeHandle(),"invalid") == UI_ERROR_UNSUPPORTED);
    CHECK(app.culture() == "ja-JP");
    markup(false);
    markup(true);
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr,"Regional settings: %s\n",e.what());
    return 1;
}
