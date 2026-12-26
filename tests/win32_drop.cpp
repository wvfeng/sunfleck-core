#define NOMINMAX
#include "../src/windows_drop.h"
#include <sunfleck/ui.hpp>
#include <iostream>
#include <stdexcept>

namespace {
BOOL CALLBACK find_window(HWND window, LPARAM data)
{
    wchar_t name[32]{};
    if (GetClassNameW(window, name, 32) && !lstrcmpW(name, L"SunfleckPreview")) {
        *reinterpret_cast<HWND*>(data) = window;
        return FALSE;
    }
    return TRUE;
}

HWND own_window()
{
    HWND found = nullptr;
    EnumThreadWindows(GetCurrentThreadId(), find_window, reinterpret_cast<LPARAM>(&found));
    if (!found) throw std::runtime_error("Missing window");
    return found;
}

// Probe using OLE's duplicate-registration contract. A successful probe
// owns its registration and must revoke it before testing the next state.
void expect_registered(HWND window, bool expected)
{
    const auto hr = win_drop::attach(window, nullptr, [](void*, POINT, ui_drop_kind, const ui_drop_data*) { return false; });
    if (SUCCEEDED(hr)) win_drop::detach(window);
    if (hr != (expected ? DRAGDROP_E_ALREADYREGISTERED : S_OK))
        throw std::runtime_error("Unexpected drag/drop registration");
}

void verify(int scenario)
{
    const char* plain = R"(<Window xmlns="urn:sunfleck:v1"><TextBox Id="input"/></Window>)";
    const char* target = R"(<Window xmlns="urn:sunfleck:v1"><TextBox Id="input" AllowDrop="true"/></Window>)";
    sunfleck::App app(UI_SOFTWARE, false);
    app.loadFleck(scenario == 0 ? target : plain);
    app.openWindow();
    HWND window = own_window();
    expect_registered(window, scenario == 0);
    app.poll(0);
    expect_registered(window, scenario == 0);
    auto input = app.findFleckNode("input").nativeHandle();
    if (scenario == 1) {
        app.refreshFleck(target);
    } else if (scenario == 2) {
        if (ui_node_set_drop_handler(input, UI_DROP_FILES, [](ui_node*, const ui_drop_data*, void*) { return 1; }, nullptr) != UI_OK)
            throw std::runtime_error("Could not set late handler");
    } else if (scenario == 3) {
        // An invalid payload exercises source-only initialization without
        // entering an interactive system drag loop.
        ui_drop_data bad{};
        bad.kind = UI_DROP_FILES;
        if (ui_node_start_drag(input, &bad) != UI_ERROR_INVALID_ARGUMENT)
            throw std::runtime_error("Source-only drag did not reach payload validation");
    }
    app.poll(0);
    expect_registered(window, true);
    app.requestClose();
    app.poll(0);
}
}

int main()
{
    try {
        for (int i = 0; i < 4; ++i) verify(i);
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
