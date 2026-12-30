#define NOMINMAX
#include "../src/windows_drop.h"
#include <sunfleck/ui.hpp>
#include <shlobj.h>
#include <wrl.h>
#include <cstring>
#include <iostream>
#include <source_location>
#include <stdexcept>
#include <vector>

namespace {
using Microsoft::WRL::ComPtr;

void check(bool condition, std::source_location where = std::source_location::current())
{
    if (!condition) throw std::runtime_error("OLE drag feedback mismatch at line " + std::to_string(where.line()));
}

ComPtr<IDataObject> offer(CLIPFORMAT format, const std::wstring& content)
{
    ComPtr<IDataObject> object;
    check(SUCCEEDED(SHCreateDataObject(nullptr,0,nullptr,nullptr,IID_PPV_ARGS(&object))));
    const size_t prefix = format == CF_HDROP ? sizeof(DROPFILES) : 0;
    const size_t bytes = (content.size()+1)*sizeof(wchar_t);
    auto memory = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT,prefix + bytes);
    check(memory != nullptr);
    auto* buffer = static_cast<unsigned char*>(GlobalLock(memory));
    check(buffer != nullptr);
    if (prefix) {
        auto* files = reinterpret_cast<DROPFILES*>(buffer);
        files->pFiles = sizeof(DROPFILES);
        files->fWide = TRUE;
    }
    std::memcpy(buffer+prefix,content.c_str(),bytes);
    GlobalUnlock(memory);
    FORMATETC type{format,nullptr,DVASPECT_CONTENT,-1,TYMED_HGLOBAL};
    STGMEDIUM data{TYMED_HGLOBAL};
    data.hGlobal = memory;
    if (FAILED(object->SetData(&type,&data,TRUE))) {
        GlobalFree(memory);
        throw std::runtime_error("Failed to prepare OLE data");
    }
    return object;
}

struct Receiver {
    std::vector<ui_drag_action> events;
    bool reject = false;
    static ui_drop_effect receive(void* context, POINT point, ui_drag_action action, uint32_t kinds,
                                  uint32_t allowed, const ui_drop_data* data, ui_drop_kind* chosen)
    {
        auto& state = *static_cast<Receiver*>(context);
        check(point.x == 14 && point.y == 22);
        state.events.push_back(action);
        if (action == UI_DRAG_LEAVE) return UI_DROP_EFFECT_NONE;
        check(allowed == (UI_DROP_EFFECT_COPY | UI_DROP_EFFECT_LINK));
        if (action == UI_DRAG_DROP) {
            check(data && !chosen && data->kind == kinds);
            if (data->kind == UI_DROP_TEXT) check(std::string(data->text) == "示例");
            else check(data->kind == UI_DROP_FILES && data->count == 2 &&
                std::string(data->paths[0]) == "C:\\路径\\first.txt" &&
                std::string(data->paths[1]) == "C:\\second file.txt");
        } else {
            check(chosen && !data && (kinds & (UI_DROP_FILES | UI_DROP_TEXT)));
            *chosen = kinds & UI_DROP_FILES ? UI_DROP_FILES : UI_DROP_TEXT;
        }
        return state.reject ? UI_DROP_EFFECT_NONE : UI_DROP_EFFECT_LINK;
    }
};

// Exercise the production IDropTarget with native data and a real client origin
// without injecting pointer input or waiting in a global drag loop.
void verify_events(HWND window)
{
    Receiver state;
    ComPtr<IDropTarget> target;
    check(SUCCEEDED(win_drop::make_target(window,&state,Receiver::receive,&target)));
    POINT p{14,22};
    check(ClientToScreen(window,&p));
    const POINTL screen{p.x,p.y};
    constexpr DWORD allowed = DROPEFFECT_COPY | DROPEFFECT_LINK;
    auto text = offer(CF_UNICODETEXT,L"示例");
    std::wstring names = L"C:\\路径\\first.txt";
    names.push_back(0);
    names += L"C:\\second file.txt";
    names.push_back(0);
    auto files = offer(CF_HDROP,names);
    for (auto* data : {text.Get(),files.Get()}) {
        state.events.clear();
        DWORD result = allowed;
        check(target->DragEnter(data,0,screen,&result) == S_OK && result == DROPEFFECT_LINK);
        result = allowed;
        check(target->DragOver(0,screen,&result) == S_OK && result == DROPEFFECT_LINK);
        result = allowed;
        check(target->Drop(data,0,screen,&result) == S_OK && result == DROPEFFECT_LINK);
        check(state.events == std::vector<ui_drag_action>{UI_DRAG_ENTER,UI_DRAG_MOVE,UI_DRAG_DROP});
    }
    state.events.clear();
    state.reject = true;
    DWORD result = allowed;
    check(target->DragEnter(files.Get(),0,screen,&result) == S_OK && result == DROPEFFECT_NONE);
    check(target->DragLeave() == S_OK && target->DragLeave() == S_OK);
    check(state.events == std::vector<ui_drag_action>{UI_DRAG_ENTER,UI_DRAG_LEAVE});
}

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
    const auto hr = win_drop::attach(window, nullptr,
        [](void*, POINT, ui_drag_action, uint32_t, uint32_t, const ui_drop_data*, ui_drop_kind*) {
            return UI_DROP_EFFECT_NONE;
        });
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
    } else if (scenario == 4) {
        app.findFleckNode("input").setDragFeedbackHandler(UI_DROP_FILES,
            [](ui_node*,ui_drag_action,ui_drop_kind,int,int,uint32_t,const ui_drop_data*,void*) { return UI_DROP_EFFECT_COPY; });
    }
    app.poll(0);
    expect_registered(window, true);
    if (scenario == 4) verify_events(window);
    app.requestClose();
    app.poll(0);
}
}

int main()
{
    try {
        for (int i = 0; i < 5; ++i) verify(i);
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
