#include "native_control_host.h"
#ifdef _WIN32
#include "ui_tree.h"
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

namespace native_control {
// The property disappears with the HWND. Never operate on a recycled handle.
static constexpr wchar_t marker[] = L"Sunfleck.NativeControl.Host";
struct State {
    ui_node* node;
    HWND child;
    bool owned;
    bool enabled;
    bool valid() const { return GetPropW(child,marker) == this; }
    ~State() {
        if (!valid()) return;
        if (owned) {
            RemovePropW(child,marker);
            DestroyWindow(child);
        } else {
            ShowWindow(child,SW_HIDE);
            if (valid()) SetWindowRgn(child,nullptr,TRUE);
            if (valid()) EnableWindow(child,enabled);
            if (valid()) RemovePropW(child,marker);
        }
    }
};

void* handle(const ui_node& node)
{
    const auto& state = node.native_control;
    return state && state->valid() ? state->child : nullptr;
}

bool focused(const ui_node& node)
{
    auto child = static_cast<HWND>(handle(node));
    return child && (GetFocus() == child || IsChild(child,GetFocus()));
}

ui_node* find(const Registry& controls, void* child)
{
    for (const auto& item : controls)
        if (const auto state = item.lock(); state && state->child == child && state->valid()) return state->node;
    return nullptr;
}

ui_result attach(Registry& controls, ui_node& node, void* parent, void* value, ui_native_control_ownership ownership)
{
    auto child = static_cast<HWND>(value);
    if (GetWindowThreadProcessId(child,nullptr) != GetCurrentThreadId() || GetParent(child) != parent ||
        !(GetWindowLongPtrW(child,GWL_STYLE) & WS_CHILD)) return UI_ERROR_INVALID_ARGUMENT;
    if (handle(node) || GetPropW(child,marker)) return UI_ERROR_INVALID_STATE;
    try {
        auto state = std::make_shared<State>();
        state->node = &node;
        state->child = child;
        state->owned = ownership == UI_NATIVE_CONTROL_OWNED;
        state->enabled = IsWindowEnabled(child) != FALSE;
        std::erase_if(controls,[](auto& weak) { return weak.expired(); });
        controls.emplace_back(state);
        if (!SetPropW(child,marker,state.get())) return UI_ERROR_PLATFORM;
        auto window = static_cast<HWND>(parent);
        const auto style = GetWindowLongPtrW(window,GWL_STYLE);
        if (!(style & WS_CLIPCHILDREN)) SetWindowLongPtrW(window,GWL_STYLE,style | WS_CLIPCHILDREN);
        node.native_control = std::move(state);
        return UI_OK;
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
}

static bool show(State& state, std::span<ui_node* const> order, std::span<const UiOverlay> overlays,
                 const ui_node* dialog)
{
    auto& node = *state.node;
    const auto it = std::find(order.begin(),order.end(),&node);
    const auto& t = node.world_transform;
    if (it == order.end() || !node.is_visible() || t.m11 <= 0 || t.m22 <= 0 || t.m12 || t.m21) return false;
    bool in_dialog = !dialog;
    for (auto* ancestor = &node; ancestor; ancestor = ancestor->parent) {
        if (ancestor == dialog) in_dialog = true;
        if (ancestor->opacity <= 0) return false;
    }
    if (!in_dialog) return false;
    const layout::Rect box = node.bounds, clip = node.visible;
    if (clip.left >= clip.right || clip.top >= clip.bottom) return false;
    auto child = state.child;
    auto region = CreateRectRgn(clip.left,clip.top,clip.right,clip.bottom);
    if (!region) return false;
    // Native surfaces can't blend with later draws. Reserve their visible
    // rectangles in window space, then translate to child-local pixels.
    auto subtract = [&](layout::Rect rect) {
        const RECT bounds{rect.left,rect.top,rect.right,rect.bottom};
        if (!RectInRegion(region,&bounds)) return;
        auto mask = CreateRectRgn(rect.left,rect.top,rect.right,rect.bottom);
        if (!mask || CombineRgn(region,region,mask,RGN_DIFF) == ERROR) SetRectRgn(region,0,0,0,0);
        if (mask) DeleteObject(mask);
    };
    for (auto next = it + 1; next != order.end(); ++next) subtract((*next)->visible);
    for (const auto& overlay : overlays) {
        auto* parent = &node;
        while (parent && parent != overlay.owner) parent = parent->parent;
        if (!parent) subtract(overlay.bounds);
    }
    if (OffsetRgn(region,-box.left,-box.top) <= NULLREGION) {
        DeleteObject(region);
        return false;
    }
    const auto previous = CreateRectRgn(0,0,0,0);
    const bool changed = !previous || !GetWindowRgn(child,previous) || !EqualRgn(previous,region);
    if (previous) DeleteObject(previous);
    if (!changed || !SetWindowRgn(child,region,TRUE)) {
        DeleteObject(region);
        if (changed) return false;
    }
    if (!state.valid()) return false;
    const bool enabled = state.enabled && node.accepts_input();
    if (enabled != !!IsWindowEnabled(child)) EnableWindow(child,enabled);
    if (!state.valid()) return false;
    RECT current{};
    GetWindowRect(child,&current);
    MapWindowPoints(nullptr,GetParent(child),reinterpret_cast<POINT*>(&current),2);
    if (current.left != box.left || current.top != box.top || current.right != box.right ||
        current.bottom != box.bottom || !(GetWindowLongPtrW(child,GWL_STYLE) & WS_VISIBLE)) {
        return SetWindowPos(child,nullptr,box.left,box.top,box.right-box.left,box.bottom-box.top,
                            SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW) != FALSE;
    }
    return true;
}

void arrange(Registry& controls, std::span<ui_node* const> order, std::span<const UiOverlay> overlays,
             const ui_node* dialog)
{
    std::erase_if(controls,[&](auto& weak) {
        auto state = weak.lock();
        if (!state || !state->valid()) return true;
        if (!show(*state,order,overlays,dialog) && state->valid() &&
            (GetWindowLongPtrW(state->child,GWL_STYLE) & WS_VISIBLE)) ShowWindow(state->child,SW_HIDE);
        return false;
    });
}
}
#endif
