#pragma once
#include <windows.h>
#include <objbase.h>
#include <oleauto.h>
#include <UIAutomation.h>
#include <memory>
#include <string>
#include <vector>
#include <sunfleck/ui.h>

namespace accessibility {
constexpr UINT request_message = WM_APP + 0x365;
enum class Action { inspect, focus, invoke, expand, collapse, select, toggle, number, text, scroll };
struct ScrollAxis {
    double percent = UIA_ScrollPatternNoScroll;
    double view = 100;
    bool available() const { return percent != UIA_ScrollPatternNoScroll; }
};
struct ScrollChange {
    ScrollAmount amount = ScrollAmount_NoAmount;
    double percent = UIA_ScrollPatternNoScroll;
};
struct Element {
    uint64_t id{}, parent{};
    ui_node_kind kind{};
    RECT screen{};
    std::wstring name, automation_id, value;
    double number{};
    double minimum{}, maximum{100}, small_change{1};
    bool enabled{}, focusable{}, focused{}, expanded{}, selected{}, read_only{};
    ScrollAxis horizontal, vertical;
    bool scrollable() const { return horizontal.available() || vertical.available(); }
    void describe_scroll(const ui_scroll_metrics& metrics, bool rtl);
};
struct Request {
    Action action = Action::inspect;
    uint64_t target{};
    double number{};
    std::wstring text;
    std::vector<Element> elements;
    ScrollChange horizontal, vertical;
    HRESULT scroll_offsets(const ui_scroll_metrics& metrics, bool rtl, double& left, double& top) const;
};
class Bridge;
using Window = std::shared_ptr<Bridge>;
Window create(HWND window);
void focus_changed(const Window&, uint64_t id);
LRESULT provider(const Window&, WPARAM, LPARAM);
using Handler = HRESULT (*)(void*, Request&);
LRESULT dispatch(const Window&, WPARAM ticket, void* app, Handler);
}

