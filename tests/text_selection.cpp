#include <sunfleck/property_model.hpp>
#include <cstdio>
#include <cstdlib>
#include <string>

using namespace sunfleck;

#define CHECK(expr) do { if (!(expr)) { std::fprintf(stderr, "selection line %d: %s\n", __LINE__, #expr); std::exit(1); } } while (0)

int main()
{
    static_assert(sizeof(ui_text_selection) == 12);
    App app(UI_SOFTWARE, true);
    auto input = app.createNode(UI_TEXT_BOX);
    auto editor = input.nativeHandle();
    auto native = app.nativeHandle();
    auto label = app.createNode(UI_TEXT_BLOCK);
    ui_text_selection unchanged{1, 2, 1};
    CHECK(ui_node_get_text_selection(label.nativeHandle(), &unchanged) == UI_ERROR_INVALID_ARGUMENT);
    CHECK(unchanged.start == 1 && unchanged.end == 2 && unchanged.backward == 1);
    CHECK(ui_node_select_all(nullptr) == UI_ERROR_INVALID_ARGUMENT);
    CHECK(ui_node_set_text_selection(label.nativeHandle(), 0, 0, 0) == UI_ERROR_INVALID_ARGUMENT);
    CHECK(ui_node_get_text_selection(editor, nullptr) == UI_ERROR_INVALID_ARGUMENT);
    input.selectAll();
    CHECK(input.caretIndex() == 0 && input.textSelection().end == 0);
    auto password = app.createNode(UI_PASSWORD_BOX);
    password.setText("abc");
    password.selectAll();
    CHECK(password.textSelection().start == 0 && password.caretIndex() == 3);
    auto multiline = app.createNode(UI_TEXT_BOX);
    multiline.setAcceptsReturn(true);
    multiline.setText("a\r\nb");
    multiline.setTextSelection(1, 3);
    CHECK(ui_node_set_text_selection(multiline.nativeHandle(), 2, 2, 0) == UI_ERROR_INVALID_ARGUMENT);
    CHECK(multiline.textSelection().start == 1 && multiline.caretIndex() == 3);

    // UTF-16 offsets: A [0,1), e + acute [1,3), woman + ZWJ + laptop [3,8), Z [8,9).
    std::string source = "Ae\xcc\x81\xf0\x9f\x91\xa9\xe2\x80\x8d\xf0\x9f\x92\xbbZ";
    int writes = 0;
    PropertyModel model(app);
    model.property("Text", [&] { return source; }, [&](std::string value) { ++writes; source = value; });
    model.bind(input, UI_PROPERTY_TEXT, "Text", UI_BIND_TWO_WAY, UI_UPDATE_PROPERTY_CHANGED);
    input.setTextSelection(1, 8, true);
    CHECK(input.caretIndex() == 1 && input.textSelection().backward == 1);
    for (auto offset : {2u, 4u, 5u, 6u, 7u, 10u, UINT32_MAX}) {
        CHECK(ui_node_set_text_selection(editor, offset, offset, 0) == UI_ERROR_INVALID_ARGUMENT);
        CHECK(ui_node_set_text_selection(editor, 0, offset, 0) == UI_ERROR_INVALID_ARGUMENT);
    }
    CHECK(ui_node_set_text_selection(editor, 8, 1, 0) == UI_ERROR_INVALID_ARGUMENT);
    CHECK(ui_node_set_text_selection(editor, 1, 8, 2) == UI_ERROR_INVALID_ARGUMENT);
    CHECK(input.textSelection().end == 8 && input.caretIndex() == 1 && writes == 0);
    app.setRoot(input);
    app.openWindow();
    CHECK(ui_host_resize(native, 480, 240, 96) == UI_OK);
    CHECK(ui_host_focus(native, 1) == UI_OK);
    app.poll(0);
    input.focus();
    app.poll(0);
    ui_host_text_state state{};
    state.struct_size = sizeof(state);
    state.version = 1;
    CHECK(ui_host_text_read(native, &state) == UI_OK && state.active);
    CHECK(state.selection_start == 1 && state.selection_end == 8 && state.selection_backward);
    const auto session = state.session, revision = state.revision;
    input.selectAll();
    CHECK(input.caretIndex() == 9 && input.textSelection().start == 0 && !input.textSelection().backward);
    CHECK(ui_host_text_update(native, session, revision, "late", 4, 0, 0, 0) == UI_ERROR_INVALID_STATE);
    CHECK(ui_host_text_read(native, &state) == UI_OK && state.session == session && state.revision != revision);
    CHECK(state.selection_start == 0 && state.selection_end == 9 && !state.selection_backward);
    input.setCaretIndex(3);
    CHECK(ui_host_text_read(native, &state) == UI_OK && state.selection_start == 3 && state.selection_end == 3);
    CHECK(writes == 0 && input.text() == source);

    const ui_host_composition_range preview{sizeof(preview), 1, 5, 5, 0, 0, 5};
    CHECK(ui_host_text_preview(native, session, state.revision, "draft", 5, &preview) == UI_OK);
    CHECK(ui_node_select_all(editor) == UI_ERROR_INVALID_STATE);
    CHECK(ui_node_set_text_selection(editor, 0, 0, 0) == UI_ERROR_INVALID_STATE);
    CHECK(input.caretIndex() == 3 && input.text() == source && writes == 0);
    CHECK(ui_host_text_update(native, session, state.revision, "done", 4, 1, 4, 1) == UI_OK);
    CHECK(source == "done" && writes == 1 && input.caretIndex() == 1 && input.textSelection().end == 4);
    input.setCaretIndex(0);
    CHECK(input.textSelection().start == 0 && input.textSelection().end == 0 && writes == 1);
    return 0;
}
