#pragma once
#include <windows.h>
#include <oleidl.h>
#include <sunfleck/ui.h>
namespace win_drop {
using Receiver = ui_drop_effect (*)(void* owner, POINT point, ui_drag_action action, uint32_t kinds,
                                    uint32_t allowed, const ui_drop_data* data, ui_drop_kind* chosen);
HRESULT make_target(HWND window, void* owner, Receiver receiver, IDropTarget** target);
HRESULT attach(HWND window, void* owner, Receiver receiver);
void detach(HWND window);
ui_result drag(HWND window, ui_app* app, const ui_drop_data& data);
}
