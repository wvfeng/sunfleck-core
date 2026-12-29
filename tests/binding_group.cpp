#include <sunfleck/binding.hpp>
#include <cstdio>
#include <optional>
#include <stdexcept>

using namespace sunfleck;
#define REQUIRE(test) do { if (!(test)) throw std::runtime_error(#test); } while (0)
int main() try
{
    App app(UI_SOFTWARE,true);
    PropertyModel model(app);
    std::optional<double> gain;
    int end=10, memo=1;
    model.property("Gain",[&]{return gain;},[&](std::optional<double> value){ gain=value; });
    model.property("End",[&]{return end;},[&](int value){
        end=value;
        if (end==13) throw std::invalid_argument("Rejected 13");
    });
    model.property("Memo",[&]{return memo;},[&](int value){ memo=value; });
    app.loadFleck(R"(<Window xmlns="urn:sunfleck:v1" Width="400" Height="300">
      <StackPanel Id="form">
        <Slider Id="gain" Minimum="-1" Maximum="5" SmallChange="0.125"/>
        <TextBox Id="end"/><TextBox Id="memo"/>
      </StackPanel>
    </Window>)");
    auto root=app.findFleckNode("form");
    auto slider=app.findFleckNode("gain");
    auto editor=app.findFleckNode("end");
    auto immediate=app.findFleckNode("memo");
    BindingGroup group(root,"Edit");
    slider.setBinding(UI_PROPERTY_VALUE,Binding("Gain").source(model).bindingGroupName("Edit"));
    auto priority=editor.setBinding(UI_PROPERTY_TEXT,PriorityBinding{Binding("End")}.source(model).bindingGroupName("Edit"));
    immediate.setBinding(UI_PROPERTY_TEXT,Binding("Memo").source(model).updateSourceTrigger(UI_UPDATE_PROPERTY_CHANGED));
    group.addValidationRule([&](const BindingGroup& g)->std::string {
        const auto value=g.getValue<std::optional<double>>(model,"Gain");
        return value && *value>g.getValue<int>(model,"End") ? "Reversed range" : "";
    });
    auto* host=app.nativeHandle();
    app.openWindow();
    REQUIRE(ui_host_resize(host,400,300,96)==UI_OK);
    REQUIRE(ui_host_focus(host,1)==UI_OK);
    app.poll(0);
    auto edit=[&](Node node,const std::string& value){
        node.focus(); app.poll(0);
        ui_host_text_state state{}; state.struct_size=sizeof(state);state.version=1;
        REQUIRE(ui_host_text_read(host,&state)==UI_OK && state.active);
        auto length=static_cast<uint32_t>(value.size());
        REQUIRE(ui_host_text_update(host,state.session,state.revision,value.c_str(),length,length,length,0)==UI_OK);
        app.poll(0);
    };
    group.beginEdit();
    slider.focus(); REQUIRE(ui_host_key_event(host,UI_HOST_RIGHT,0)==UI_OK);app.poll(0);
    REQUIRE(!gain && group.isDirty());
    edit(editor,"0");edit(immediate,"5");
    REQUIRE(memo==5 && end==10 && priority.isPending());
    REQUIRE(!group.validateWithoutUpdate() && group.validationError()=="Reversed range");
    edit(editor,"13");
    REQUIRE(group.validateWithoutUpdate() && !group.commitEdit());
    REQUIRE(!gain && end==10 && group.isDirty() && editor.text()=="13");
    edit(editor,"9");
    REQUIRE(group.updateSources() && gain==.125 && end==9 && !group.isDirty());
    group.cancelEdit();
    REQUIRE(!gain && end==10 && editor.text()=="10" && memo==5);
    edit(editor,"6");
    REQUIRE(group.commitEdit() && end==6 && !group.hasValidationError());
    return 0;
} catch (const std::exception& error) {
    std::fprintf(stderr, "BindingGroup: %s\n", error.what());
    return 1;
} catch (...) {
    std::fprintf(stderr, "BindingGroup: unexpected exception\n");
    return 1;
}
