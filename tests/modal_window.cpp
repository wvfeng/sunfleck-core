#include <sunfleck/ui.hpp>
#include <cstdio>
#include <stdexcept>
#include <thread>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif

using namespace sunfleck;
#define CHECK(x) do { if (!(x)) throw std::runtime_error(std::to_string(__LINE__) + ": " #x); } while (false)

struct Close {
    ui_close_decision decision = UI_CLOSE_CANCEL;
    uint64_t request = 0;
    static ui_close_decision decide(ui_window*, ui_close_reason, uint64_t request, void* raw) {
        auto& self = *static_cast<Close*>(raw);
        self.request = request;
        return self.decision;
    }
};

static void run(bool desktop)
{
    App app(UI_SOFTWARE,!desktop);
    app.loadFleck(R"(<Window xmlns="urn:sunfleck:v1" Title="Owner"><Button Id="owner" Content="Owner"/></Window>)");
    auto owner = app.currentWindow(), dialog = app.createWindow(), nested = app.createWindow();
    auto button = app.findFleckNode("owner");
    dialog.withContext([&] {
        app.loadFleck(R"(<Window xmlns="urn:sunfleck:v1" Title="Dialog"><Button Id="save" Content="OK"/></Window>)");
    });
    dialog.setOwner(owner);
    CHECK(dialog.owner()->id() == owner.id());
    CHECK(ui_window_set_owner(owner.nativeHandle(),dialog.nativeHandle()) == UI_ERROR_INVALID_ARGUMENT);
    CHECK(ui_window_begin_dialog(dialog.nativeHandle(),owner.nativeHandle()) == UI_ERROR_INVALID_STATE);
    dialog.clearOwner();
    CHECK(!dialog.owner());
    app.openWindow();
    if (!desktop) CHECK(ui_host_focus(app.nativeHandle(),1) == UI_OK);
    app.poll(0);
    button.focus();
    CHECK(button.hasFocus());
    Close close;
    dialog.setClosingHandler(Close::decide,&close);
    dialog.beginDialog(owner);
    app.poll(0);
    CHECK(!dialog.dialogResult() && !button.hasFocus());
    CHECK(ui_node_focus(button.nativeHandle()) == UI_ERROR_INVALID_STATE);
    CHECK(ui_window_request_close(owner.nativeHandle()) == UI_ERROR_INVALID_STATE);
    CHECK(ui_window_begin_dialog(nested.nativeHandle(),owner.nativeHandle()) == UI_ERROR_INVALID_STATE);
    CHECK(ui_window_set_owner(dialog.nativeHandle(),nullptr) == UI_ERROR_INVALID_STATE);
    if (!desktop) {
        CHECK(ui_app_activate_button(app.nativeHandle()) == UI_ERROR_INVALID_STATE);
        CHECK(ui_host_pointer(app.nativeHandle(),UI_POINTER_DOWN,10,10) == UI_ERROR_INVALID_STATE);
        CHECK(ui_host_key_event(app.nativeHandle(),UI_HOST_TAB,0) == UI_ERROR_INVALID_STATE);
        dialog.withContext([&] { app.activateButton(); });
    }
#ifdef _WIN32
    if (desktop) {
        auto hwnd = static_cast<HWND>(owner.nativeWindowHandle());
        auto child = static_cast<HWND>(dialog.nativeWindowHandle());
        CHECK(!IsWindowEnabled(hwnd) && IsWindowEnabled(child));
        CHECK(GetWindow(child,GW_OWNER) == hwnd);
        SendMessageW(hwnd,WM_CLOSE,0,0);
        CHECK(IsWindow(hwnd));
    }
#endif
    ui_result wrong{};
    std::thread worker([&] { wrong = ui_window_end_dialog(dialog.nativeHandle(),UI_DIALOG_ACCEPTED); });
    worker.join();
    CHECK(wrong == UI_ERROR_WRONG_THREAD);
    dialog.endDialog(true);
    app.poll(0);
    CHECK(!dialog.dialogResult() && close.request);
    close.decision = UI_CLOSE_DEFER;
    dialog.endDialog(true);
    CHECK(ui_window_end_dialog(dialog.nativeHandle(),UI_DIALOG_CANCELLED) == UI_ERROR_INVALID_STATE);
    dialog.completeClose(close.request,UI_CLOSE_CANCEL);
    nested.beginDialog(dialog);
    app.poll(0);
    CHECK(ui_window_end_dialog(dialog.nativeHandle(),UI_DIALOG_ACCEPTED) == UI_ERROR_INVALID_STATE);
    nested.requestClose();
    app.poll(0);
    CHECK(nested.dialogResult() == false && !dialog.dialogResult());
    dialog.endDialog(true);
    dialog.completeClose(close.request,UI_CLOSE_ALLOW);
    CHECK(!dialog.dialogResult());
    app.poll(0);
    CHECK(dialog.dialogResult() == true && button.hasFocus());
#ifdef _WIN32
    if (desktop) CHECK(IsWindowEnabled(static_cast<HWND>(owner.nativeWindowHandle())));
#endif
    auto other = app.createWindow();
    app.post([other] { other.endDialog(false); });
    CHECK(!other.showDialog(owner) && other.dialogResult() == false);
    CHECK(button.hasFocus());
    auto modeless = app.createWindow();
    modeless.setOwner(owner);
    modeless.open();
    app.poll(0);
    CHECK(ui_window_set_owner(modeless.nativeHandle(),nullptr) == UI_ERROR_INVALID_STATE);
    owner.requestClose();
    CHECK(ui_app_poll(app.nativeHandle(),0) == UI_EXITED);
}

int main(int argc, char**) try {
    run(argc > 1);
    return 0;
} catch (const std::exception& error) {
    std::fprintf(stderr,"Modal window: %s\n",error.what());
    return 1;
}
