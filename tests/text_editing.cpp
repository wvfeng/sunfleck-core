#include <sunfleck/property_model.hpp>
#include "../src/fleck.h"
#include <cstdio>
#include <stdexcept>

using namespace sunfleck;
#define CHECK(expr) do { if (!(expr)) throw std::runtime_error(std::to_string(__LINE__) + ": " #expr); } while (false)
#define OK(expr) CHECK((expr) == UI_OK)

static void text_literals(bool compiled)
{
    App app(UI_SOFTWARE,true);
    constexpr auto xml = R"(<Window xmlns="urn:sunfleck:v1">
        <TextBox Id="editor" IsReadOnly="true" MaxLength="4" Text="longer"/>
    </Window>)";
    if (compiled) {
        fleck::Page page;
        ui_fleck_diagnostic diagnostic{};
        CHECK(fleck::parse(xml,page,diagnostic));
        const auto bytes = fleck::compile_resource(page);
        OK(ui_app_load_fleck_resource(app.nativeHandle(),bytes.data(),bytes.size(),&diagnostic));
    } else app.loadFleck(xml);
    auto editor = app.findFleckNode("editor");
    CHECK(editor.isReadOnly() && editor.maxLength() == 4 && editor.text() == "longer");
    editor.selectAll();
    CHECK(ui_node_replace_selection(editor.nativeHandle(),"a") == UI_ERROR_INVALID_STATE);
    CHECK(ui_node_set_max_length(editor.nativeHandle(),-1) == UI_ERROR_INVALID_ARGUMENT);
    editor.setIsReadOnly(false);
    editor.replaceSelection("abcdextra");
    CHECK(editor.text() == "abcd" && editor.caretIndex() == 4);
    editor.undo();
    CHECK(editor.text() == "longer" && editor.textSelection().end == 6);
    editor.setText("xyz");
    CHECK(!editor.canUndo() && !editor.canRedo());
    editor.setCaretIndex(1);
    editor.replaceSelection("e\xcc\x81");
    CHECK(editor.text() == "xyz" && !editor.canUndo());
    editor.setMaxLength(0);
    for (int i=0; i<110; ++i) editor.replaceSelection("a");
    for (int i=0; i<100; ++i) editor.undo();
    CHECK(!editor.canUndo() && editor.canRedo() && editor.text().size() == 13);
    editor.clearUndo();
    CHECK(!editor.canRedo());
}

static void bound_editor()
{
    App app(UI_SOFTWARE,true);
    PropertyModel model(app);
    std::string text = "abcd";
    int writes = 0;
    bool locked = false;
    model.property("Text",[&] { return text; },[&](std::string value) { text = value; ++writes; });
    model.property("Locked",[&] { return locked; });
    model.property("Limit",[] { return 5; });
    auto editor = app.createNode(UI_TEXT_BOX);
    CHECK(!editor.isReadOnly() && !editor.maxLength());
    model.bind(editor,UI_PROPERTY_TEXT,"Text",UI_BIND_TWO_WAY,UI_UPDATE_PROPERTY_CHANGED);
    model.bind(editor,UI_PROPERTY_MAX_LENGTH,"Limit");
    model.bind(editor,UI_PROPERTY_IS_READ_ONLY,"Locked");
    app.setRoot(editor);
    app.openWindow();
    auto* host = app.nativeHandle();
    OK(ui_host_resize(host,400,240,96));
    OK(ui_host_focus(host,1));
    app.poll(0);
    editor.focus();
    auto read = [&] {
        ui_host_text_state state{};
        state.struct_size = sizeof(state);
        state.version = 1;
        OK(ui_host_text_read(host,&state));
        CHECK(state.active);
        return state;
    };
    editor.setTextSelection(1,3,true);
    const std::string plant = "\xf0\x9f\x8c\xb1";
    const auto pasted = "a" + plant + "xyz" + "d";
    auto state = read();
    const ui_host_composition_range range{sizeof(range),1,6,6,0,1,6};
    OK(ui_host_text_preview(host,state.session,state.revision,pasted.c_str(),uint32_t(pasted.size()),&range));
    CHECK(!writes && !editor.canUndo() && editor.text() == "abcd");
    CHECK(ui_node_replace_selection(editor.nativeHandle(),"a") == UI_ERROR_INVALID_STATE);
    OK(ui_host_text_update(host,state.session,state.revision,pasted.c_str(),uint32_t(pasted.size()),6,6,0));
    CHECK(text == "a"+plant+"xd" && editor.caretIndex() == 4 && writes == 1);
    CHECK(app.hostKeyDown('Z',UI_KEY_CTRL) && text == "abcd" && writes == 2);
    CHECK(editor.textSelection().backward && editor.caretIndex() == 1 && editor.textSelection().end == 3);
    CHECK(app.hostKeyDown('Y',UI_KEY_CTRL) && text == "a"+plant+"xd" && writes == 3);
    CHECK(app.hostKeyDown(UI_KEY_BACKSPACE) && text == "a"+plant+"d");
    editor.replaceSelection(plant.c_str());
    CHECK(text == "a"+plant+"d" && writes == 4);
    editor.undo();
    editor.setTextSelection(1,3);
    editor.replaceSelection("b");
    CHECK(text == "abxd" && !editor.canRedo());
    locked = true;
    model.notify("Locked");
    state = read();
    uint32_t read_only{}, limit{};
    OK(ui_host_text_get_options(host,state.session,&read_only,&limit));
    CHECK(editor.isReadOnly() && read_only && limit == 5 && !editor.canUndo());
    CHECK(ui_host_text_update(host,state.session,state.revision,"ab",2,2,2,0) == UI_ERROR_INVALID_STATE);
    CHECK(ui_host_text_preview(host,state.session,state.revision,pasted.c_str(),uint32_t(pasted.size()),&range) == UI_ERROR_INVALID_STATE);
    OK(ui_host_text_update(host,state.session,state.revision,"abxd",4,0,4,1));
    CHECK(app.hostKeyDown(UI_KEY_DELETE) && editor.text() == "abxd" && editor.textSelection().end == 4);
    CHECK(ui_node_undo(editor.nativeHandle()) == UI_ERROR_INVALID_STATE);
    text = "replacement";
    model.notify("Text");
    locked = false;
    model.notify("Locked");
    CHECK(editor.text() == text && !editor.canUndo() && !editor.canRedo());
}

int main() try {
    text_literals(false);
    text_literals(true);
    bound_editor();
    fleck::Page page;
    ui_fleck_diagnostic diagnostic{};
    CHECK(!fleck::parse(R"(<Window xmlns="urn:sunfleck:v1"><TextBox MaxLength="-1"/></Window>)",page,diagnostic));
    CHECK(!fleck::parse(R"(<Window xmlns="urn:sunfleck:v1"><TextBlock IsReadOnly="true"/></Window>)",page,diagnostic));
    return 0;
} catch (const std::exception& error) {
    std::fprintf(stderr,"Text editing: %s\n",error.what());
    return 1;
}
