#include <sunfleck/ui.hpp>
#include <cmath>
#include <cstdio>
#include <stdexcept>
#include <string>
#include <thread>

using namespace sunfleck;
#define CHECK(expr) do { if (!(expr)) throw std::runtime_error(std::to_string(__LINE__) + ": " #expr); } while (false)
#define OK(expr) CHECK((expr) == UI_OK)

static constexpr char sample[] = "A\xf0\x9f\x8c\xb1\xe4\xb8\xad"; // UTF-16 boundaries 0, 1, 3, 4.

static void text_controls(App& app)
{
    const auto edit = app.findFleckNode("editor");
    auto* node = edit.nativeHandle();
    ui_accessible_text_info info{};
    size_t size = 0;
    OK(ui_node_get_accessible_text(node, &info, nullptr, &size));
    CHECK(!info.length && size == 1 && info.selectable && !info.read_only);
    char empty = 'x';
    OK(ui_node_get_accessible_text(node, &info, &empty, &size));
    CHECK(!empty);
    edit.setText(sample);
    char tiny[] = "x";
    size = sizeof(tiny);
    CHECK(ui_node_get_accessible_text(node, &info, tiny, &size) == UI_ERROR_BUFFER_TOO_SMALL);
    CHECK(size == sizeof(sample) && info.length == 4 && tiny[0] == 'x');
    char text[sizeof(sample)]{};
    OK(ui_node_get_accessible_text(node, &info, text, &size));
    CHECK(std::string(text) == sample);
    CHECK(ui_node_get_accessible_text(node, nullptr, nullptr, &size) == UI_ERROR_INVALID_ARGUMENT);
    CHECK(ui_node_get_accessible_text(node, &info, nullptr, nullptr) == UI_ERROR_INVALID_ARGUMENT);

    edit.selectAccessibleText(3, 1);
    CHECK(edit.accessibleText(&info) == sample && info.anchor == 3 && info.caret == 1);
    const auto current = edit.textSelection();
    CHECK(current.start == 1 && current.end == 3 && current.backward);
    CHECK(ui_node_select_accessible_text(node, 2, 1) == UI_ERROR_INVALID_ARGUMENT);
    CHECK(ui_node_select_accessible_text(node, 0, 5) == UI_ERROR_INVALID_ARGUMENT);
    CHECK(ui_node_scroll_text_into_view(node, 1, 2, 1) == UI_ERROR_INVALID_ARGUMENT);
    CHECK(ui_node_scroll_text_into_view(node, 3, 1, 1) == UI_ERROR_INVALID_ARGUMENT);
    CHECK(ui_node_scroll_text_into_view(node, 0, 1, 2) == UI_ERROR_INVALID_ARGUMENT);
    CHECK(edit.accessibleText(&info) == sample && info.anchor == 3 && info.caret == 1);

    edit.setIsReadOnly(true);
    edit.selectAccessibleText(4, 0);
    CHECK(edit.accessibleText(&info) == sample && info.read_only && info.anchor == 4 && !info.caret);
    edit.setEnabled(false);
    CHECK(ui_node_select_accessible_text(node, 0, 1) == UI_ERROR_INVALID_STATE);
    CHECK(ui_node_scroll_text_into_view(node, 0, 1, 1) == UI_ERROR_INVALID_STATE);
    CHECK(edit.accessibleText(&info) == sample && info.anchor == 4 && !info.caret);
    edit.setEnabled(true);
    edit.setIsReadOnly(false);
    edit.setText("e\xcc\x81");
    edit.selectAccessibleText(2, 0);
    CHECK(ui_node_select_accessible_text(node, 1, 1) == UI_ERROR_INVALID_ARGUMENT);
    CHECK(edit.accessibleText(&info) == "e\xcc\x81" && info.anchor == 2 && !info.caret);

    const auto block = app.findFleckNode("copy");
    block.setText(sample);
    block.selectAccessibleText(4, 0);
    CHECK(block.accessibleText(&info) == sample && info.selectable && info.read_only && info.anchor == 4 && !info.caret);
    CHECK(ui_node_select_accessible_text(block.nativeHandle(), 1, 2) == UI_ERROR_INVALID_ARGUMENT);
    for (const auto* id : {"plain", "caption"}) {
        const auto label = app.findFleckNode(id);
        CHECK(label.accessibleText(&info) == "Static" && !info.selectable && info.read_only);
        CHECK(ui_node_select_accessible_text(label.nativeHandle(), 0, 1) == UI_ERROR_UNSUPPORTED);
    }
    auto* secret = app.findFleckNode("secret").nativeHandle();
    size = sizeof(text);
    CHECK(ui_node_get_accessible_text(secret, &info, text, &size) == UI_ERROR_UNSUPPORTED);
    CHECK(std::string(text) == sample && size == sizeof(text));
    CHECK(ui_node_select_accessible_text(secret, 0, 1) == UI_ERROR_UNSUPPORTED);
    CHECK(ui_node_scroll_text_into_view(secret, 0, 1, 0) == UI_ERROR_UNSUPPORTED);

    ui_result read{}, select{}, scroll{};
    std::thread worker([&] {
        read = ui_node_get_accessible_text(node, &info, nullptr, &size);
        select = ui_node_select_accessible_text(node, 0, 1);
        scroll = ui_node_scroll_text_into_view(node, 0, 1, 0);
    });
    worker.join();
    CHECK(read == UI_ERROR_WRONG_THREAD && select == UI_ERROR_WRONG_THREAD && scroll == UI_ERROR_WRONG_THREAD);
}

static void editor_scroll(App& app)
{
    const auto edit = app.findFleckNode("editor");
    edit.setText(std::string(180, 'W').c_str());
    OK(ui_host_focus(app.nativeHandle(), 1));
    OK(app.poll(0)); // Rebuild the focus list after re-enabling the editor.
    edit.focus();
    edit.selectAccessibleText(2, 1);
    ui_host_text_state state{};
    state.struct_size = sizeof(state);
    state.version = 1;
    OK(ui_host_text_read(app.nativeHandle(), &state));
    CHECK(state.active && !state.scroll_x);
    edit.scrollTextIntoView(178, 180, false);
    OK(ui_host_text_read(app.nativeHandle(), &state));
    CHECK(state.scroll_x > 0 && state.selection_start == 1 && state.selection_end == 2 && state.selection_backward);
    edit.scrollTextIntoView(0, 0);
    OK(ui_host_text_read(app.nativeHandle(), &state));
    CHECK(!state.scroll_x && state.selection_start == 1 && state.selection_end == 2 && state.selection_backward);
}

static void document_scroll(App& app)
{
    const auto doc = app.findFleckNode("article");
    std::string json = R"({"version":1,"blocks":[{"kind":"paragraph","spans":[{"text":")";
    json += sample;
    json += R"("}]})";
    for (int n = 0; n < 15; ++n) json += R"(,{"kind":"paragraph","spans":[{"text":"Body"}]})";
    json += R"(,{"kind":"heading","id":"end","level":2,"spans":[{"text":"End"}]}]})";
    doc.loadDocument(json);
    ui_accessible_text_info info{};
    size_t size{};
    CHECK(ui_node_get_accessible_text(doc.nativeHandle(), &info, nullptr, &size) == UI_ERROR_INVALID_STATE);
    OK(app.poll(0));
    const auto full = doc.accessibleText(&info);
    CHECK(full.starts_with(sample) && info.read_only && info.selectable);
    const auto marker = full.rfind("End");
    CHECK(marker != std::string::npos && full.size()-marker <= info.length);
    // The suffix beginning at the marker contains only ASCII.
    const auto end = info.length - uint32_t(full.size()-marker);
    doc.selectAccessibleText(3, 1);
    CHECK(doc.documentSelection() == "\xf0\x9f\x8c\xb1");
    CHECK(ui_node_select_accessible_text(doc.nativeHandle(), 0, 2) == UI_ERROR_INVALID_ARGUMENT);
    CHECK(doc.accessibleText(&info) == full && info.anchor == 3 && info.caret == 1);

    CHECK(doc.scrollMetrics().max_top > 100);
    doc.scrollToHeading("end");
    doc.scrollTo(0, 40);
    OK(app.poll(0));
    CHECK(doc.documentScroll() == 40);
    OK(ui_host_resize(app.nativeHandle(), 800, 800, 192));
    OK(app.poll(0));
    CHECK(doc.documentScroll() == 80 && std::abs(doc.scrollMetrics().top-40) < 0.01);
    doc.scrollTo(0, 0);
    doc.scrollToHeading("end");
    OK(app.poll(0));
    CHECK(doc.scrollMetrics().top > 100);
    doc.scrollToHeading("end");
    doc.setDocumentScroll(20);
    OK(app.poll(0));
    CHECK(std::abs(doc.scrollMetrics().top-10) < 0.01);
    doc.scrollTextIntoView(end, end+3, false);
    OK(app.poll(0));
    CHECK(doc.scrollMetrics().top > 100);
    doc.scrollTextIntoView(0, 1);
    OK(app.poll(0));
    CHECK(doc.scrollMetrics().top < 100 && doc.documentSelection() == "\xf0\x9f\x8c\xb1");
}

int main() try
{
    App app(UI_SOFTWARE, true);
    app.loadFleck(R"(<Window xmlns="urn:sunfleck:v1" Width="400" Height="400">
      <StackPanel Spacing="2">
        <TextBox Id="editor" Height="36"/>
        <PasswordBox Id="secret" Text="private" Height="36"/>
        <TextBlock Id="copy" IsTextSelectionEnabled="true" Height="28"/>
        <TextBlock Id="plain" Text="Static" Height="28"/>
        <Label Id="caption" Text="Static" Height="28"/>
        <DocumentView Id="article" Height="120"/>
      </StackPanel>
    </Window>)");
    app.openWindow();
    OK(ui_host_resize(app.nativeHandle(), 400, 400, 96));
    OK(app.poll(0));
    text_controls(app);
    editor_scroll(app);
    document_scroll(app);
    return 0;
} catch (const std::exception& error) {
    std::fprintf(stderr, "%s\n", error.what());
    return 1;
}
