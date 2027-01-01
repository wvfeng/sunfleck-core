#pragma once
#include <windows.h>
#include <objbase.h>
#include <oleauto.h>
#include <UIAutomation.h>
#include <memory>
#include <string>
#include <vector>
#include <sunfleck/ui.h>
#include "windows_accessibility_text.h"

namespace accessibility {
constexpr UINT request_message = WM_APP + 0x365;
enum class Action { inspect, focus, invoke, expand, collapse, select, toggle, number, text, scroll, grid_part, scroll_item, text_range };
struct ScrollAxis {
    double percent = UIA_ScrollPatternNoScroll;
    double view = 100;
    bool available() const { return percent != UIA_ScrollPatternNoScroll; }
};
struct ScrollChange {
    ScrollAmount amount = ScrollAmount_NoAmount;
    double percent = UIA_ScrollPatternNoScroll;
};
// Virtual cells outlive a recycled visual. Match both the collection domain
// and the identity at the requested view position before every operation.
struct GridPart {
    uint32_t row=UINT32_MAX, column=UINT32_MAX;
    uint64_t identity{}, source{};
    bool active() const { return column!=UINT32_MAX; }
    bool header() const { return active() && row==UINT32_MAX; }
    bool cell() const { return active() && row!=UINT32_MAX; }
    bool operator==(const GridPart&) const = default;
};
struct Element {
    GridPart part{};
    uint64_t editor_grid{};
    GridPart editor_cell{};
    const GridPart& grid_item() const { return editor_grid ? editor_cell : part; }
    uint32_t rows{}, columns{};
    bool scroll_item{};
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
    GridPart part{};
    bool include_cells{}, need_name{};
    TextRequest range;
    ScrollChange horizontal, vertical;
    HRESULT scroll_offsets(const ui_scroll_metrics& metrics, bool rtl, double& left, double& top) const;
};
HRESULT describe_part(ui_node& grid, GridPart part, POINT origin, Element& out, bool with_text);
void visible_parts(ui_node& grid, POINT origin, std::vector<Element>& out);
HRESULT text_request(ui_node& node, TextRequest& request, HWND window, POINT origin);
class Bridge;
using Window = std::shared_ptr<Bridge>;
Window create(HWND window);
void focus_changed(const Window&, uint64_t id);
LRESULT provider(const Window&, WPARAM, LPARAM);
using Handler = HRESULT (*)(void*, Request&);
LRESULT dispatch(const Window&, WPARAM ticket, void* app, Handler);
}

