#include <sunfleck/choice.hpp>
#include <cstdio>
#include <stdexcept>

using namespace sunfleck;

#define CHECK(expr) do { if (!(expr)) throw std::runtime_error(std::to_string(__LINE__) + ": " #expr); } while (false)
#define OK(expr) CHECK((expr) == UI_OK)

int main() try
{
    App app(UI_SOFTWARE, true);
    auto* native = app.nativeHandle();
    PropertyModel alpha(app), beta(app), same(app), source(app);
    ui_node* root = nullptr;
    CHECK(ui_editable_choice_create(native, source.nativeHandle(), UI_CHOICE_RESTRICTED, &root) == UI_ERROR_INVALID_STATE);
    source.enableTextCollection();
    const char* labels[] = {"Alpha", "Beta", "Alpine", "Beta"};
    ui_model* rows[] = {alpha.nativeHandle(), beta.nativeHandle(), nullptr, same.nativeHandle()};
    source.spliceModels(0, 0, labels, rows);
    const auto first = source.item(0).first, alpine = source.item(2).first, last = source.item(3).first;
    EditableChoice pick(app, source);
    root = pick.root().nativeHandle();
    CHECK(ui_editable_choice_select(root, UINT64_MAX) == UI_ERROR_INVALID_ARGUMENT);
    CHECK(ui_editable_choice_query(root, nullptr) == UI_ERROR_INVALID_ARGUMENT);
    CHECK(ui_editable_choice_finish(root, 2) == UI_ERROR_INVALID_ARGUMENT);
    pick.select(first);
    CHECK(pick.text() == "Alpha" && pick.selectedModel() == alpha.nativeHandle());
    int confirmations = 0;
    pick.editor().setAction([](ui_node*, void* counter) noexcept { ++*static_cast<int*>(counter); }, &confirmations);
    auto panel = app.createNode(UI_STACK_PANEL);
    auto other = app.createNode(UI_BUTTON);
    panel.append(pick.root());
    panel.append(other);
    app.setRoot(panel);
    app.openWindow();
    OK(ui_host_resize(native, 480, 360, 96));
    OK(ui_host_focus(native, 1));
    app.poll(0);
    pick.editor().focus();
    app.poll(0);
    auto key = [&](unsigned code) {
        uint32_t handled = 0;
        OK(ui_host_key_down(native, code, 0, 0, &handled));
        CHECK(handled);
        app.poll(0);
    };
    auto read = [&] {
        ui_host_text_state t{};
        t.struct_size = sizeof(t);
        t.version = 1;
        OK(ui_host_text_read(native, &t));
        CHECK(t.active);
        return t;
    };
    auto edit = [&](const std::string& ascii) {
        const auto t = read();
        const auto n = uint32_t(ascii.size());
        OK(ui_host_text_update(native, t.session, t.revision, ascii.c_str(), n, n, n, 0));
        app.poll(0);
    };

    edit("Al");
    CHECK(pick.state().candidate_count == 2 && pick.state().is_open);
    key(UI_KEY_DOWN);
    key(UI_KEY_DOWN);
    CHECK(pick.state().highlighted_identity == alpine && pick.selectedIdentity() == first);
    key(UI_KEY_ESCAPE);
    CHECK(!pick.state().is_open && pick.editor().text() == "Alpha" && pick.selectedModel() == alpha.nativeHandle());
    edit("missing");
    key(UI_KEY_ENTER);
    CHECK(pick.state().invalid && pick.editor().text() == "missing" && pick.selectedIdentity() == first);
    key(UI_KEY_ESCAPE);
    edit("Beta");
    CHECK(!pick.tryCommit()); // A duplicate label does not define a unique item.
    CHECK(confirmations == 0);
    key(UI_KEY_UP);
    key(UI_KEY_ENTER);
    CHECK(!pick.state().invalid && pick.selectedIdentity() == last && pick.selectedModel() == same.nativeHandle());
    CHECK(pick.tryCommit() && pick.selectedIdentity() == last && confirmations == 1);

    const auto t = read();
    const ui_host_composition_range preview{sizeof(preview), 1, 2, 2, 0, 0, 2};
    OK(ui_host_text_preview(native, t.session, t.revision, "Al", 2, &preview));
    key(UI_KEY_ENTER);
    key(UI_KEY_DOWN);
    key(UI_KEY_ESCAPE);
    CHECK(!pick.state().is_open && pick.selectedIdentity() == last);
    CHECK(ui_editable_choice_finish(root, 0) == UI_ERROR_INVALID_STATE);
    OK(ui_host_text_update(native, t.session, t.revision, "Al", 2, 2, 2, 0));
    CHECK(pick.state().candidate_count == 2 && pick.state().is_open);
    pick.cancel();
    source.moveItems(3, 1, 0);
    CHECK(pick.selectedIdentity() == last && pick.selectedModel() == same.nativeHandle());
    edit("Al");
    const auto point = pick.list().child(UI_VISUAL_TREE, 1).toWindow({5, 5});
    OK(ui_host_pointer(native, UI_POINTER_DOWN, int32_t(point.x), int32_t(point.y)));
    OK(ui_host_pointer(native, UI_POINTER_UP, int32_t(point.x), int32_t(point.y)));
    app.poll(0);
    CHECK(!pick.state().is_open && pick.selectedIdentity() == alpine && pick.text() == "Alpine");
    CHECK(confirmations == 2);
    pick.select(last);
    pick.query("Al");
    other.focus();
    CHECK(pick.selectedIdentity() == last && pick.editor().text() == "Beta" && !pick.state().is_open);
    CHECK(confirmations == 2);

    EditableChoice free(app, source, UI_CHOICE_FREE_TEXT);
    free.query("Novel");
    CHECK(free.tryCommit() && free.text() == "Novel" && !free.selectedIdentity() && !free.selectedModel());
    free.query("Beta");
    free.cancel();
    CHECK(free.text() == "Novel" && free.editor().text() == "Novel" && pick.selectedIdentity() == last);
    free.query("Alpha");
    CHECK(free.tryCommit() && free.selectedIdentity() == first);
    free.select(0);
    CHECK(free.text().empty() && !free.selectedModel());
    source.spliceItems(0, 1, {});
    CHECK(!pick.selectedIdentity() && !pick.selectedModel() && pick.text().empty() && pick.editor().text().empty());
    pick.select(first);
    pick.query("Newest");
    CHECK(!pick.state().is_open);
    const char* added[] = {"Newest"};
    source.spliceItems(0, 0, added);
    CHECK(pick.state().candidate_count == 1 && pick.state().is_open);
    source.spliceItems(0, 2, {});
    CHECK(!pick.state().is_open && !pick.selectedIdentity() && pick.editor().text() == "Newest");
    pick.cancel();
    CHECK(pick.editor().text().empty());
    return 0;
} catch (const std::exception& error) {
    std::fprintf(stderr, "EditableChoice: %s\n", error.what());
    return 1;
}
