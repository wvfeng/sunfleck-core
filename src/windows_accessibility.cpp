#define NOMINMAX
#include "windows_accessibility.h"
#include <wrl.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <map>
#include <mutex>
using Microsoft::WRL::ComPtr;
namespace accessibility {
namespace {
bool valid_percent(double value) {
    return value == UIA_ScrollPatternNoScroll || (std::isfinite(value) && value >= 0 && value <= 100);
}

bool valid_amount(ScrollAmount amount) {
    return amount >= ScrollAmount_LargeDecrement && amount <= ScrollAmount_SmallIncrement;
}

ScrollAxis describe_axis(double offset, double limit, double viewport, double extent, bool reverse) {
    if (limit <= 0 || viewport <= 0 || extent <= 0) return {};
    const double percent = std::clamp(offset / limit, 0., 1.) * 100;
    return {reverse ? 100 - percent : percent, std::clamp(viewport / extent, 0., 1.) * 100};
}

HRESULT move_axis(const ScrollChange& change, double offset, double limit, double viewport, bool reverse, double& next) {
    next = offset;
    if (change.percent == UIA_ScrollPatternNoScroll && change.amount == ScrollAmount_NoAmount) return S_OK;
    if (limit <= 0 || viewport <= 0) return UIA_E_INVALIDOPERATION;
    if (change.percent != UIA_ScrollPatternNoScroll) {
        next = (reverse ? 100 - change.percent : change.percent) / 100 * limit;
        return S_OK;
    }
    // The host's wheel step is 24 DIP. Large increments use the actual
    // viewport after reserving scrollbars, headers and frozen columns.
    const bool large = change.amount == ScrollAmount_LargeIncrement || change.amount == ScrollAmount_LargeDecrement;
    const bool increment = change.amount == ScrollAmount_LargeIncrement || change.amount == ScrollAmount_SmallIncrement;
    const double delta = large ? viewport : std::min(24., viewport);
    next = std::clamp(offset + (increment != reverse ? delta : -delta), 0., limit);
    return S_OK;
}
}

void Element::describe_scroll(const ui_scroll_metrics& metrics, bool rtl) {
    horizontal = describe_axis(metrics.left, metrics.max_left, metrics.viewport_width, metrics.extent_width, rtl);
    vertical = describe_axis(metrics.top, metrics.max_top, metrics.viewport_height, metrics.extent_height, false);
}

HRESULT Request::scroll_offsets(const ui_scroll_metrics& metrics, bool rtl, double& left, double& top) const {
    const auto result = move_axis(horizontal, metrics.left, metrics.max_left, metrics.viewport_width, rtl, left);
    if (FAILED(result)) return result;
    return move_axis(vertical, metrics.top, metrics.max_top, metrics.viewport_height, false, top);
}

class Bridge {
public:
    HWND hwnd;
    std::mutex mutex;
    std::map<UINT_PTR, std::shared_ptr<Request>> requests;
    explicit Bridge(HWND h) : hwnd(h) {}
};
Window create(HWND window) { return std::make_shared<Bridge>(window); }

LRESULT dispatch(const Window& window, WPARAM ticket, void* app, Handler handler)
{
    if (!window) return UIA_E_ELEMENTNOTAVAILABLE;
    std::shared_ptr<Request> request;
    {
        std::lock_guard lock(window->mutex);
        auto pending = window->requests.extract(ticket);
        if (pending.empty()) return UIA_E_ELEMENTNOTAVAILABLE;
        request = std::move(pending.mapped());
    }
    try { return handler(app, *request); }
    catch (const std::bad_alloc&) { return E_OUTOFMEMORY; }
    catch (...) { return E_FAIL; }
}

class Provider final : public Microsoft::WRL::RuntimeClass<Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>,
    IRawElementProviderSimple, IRawElementProviderFragmentRoot, IRawElementProviderFragment,
    IInvokeProvider, IToggleProvider, IRangeValueProvider, IValueProvider, IExpandCollapseProvider, ISelectionItemProvider, ISelectionProvider,
    IScrollProvider, IScrollItemProvider, IGridProvider, ITableProvider, IGridItemProvider, ITableItemProvider> {
    GridPart part;
    std::weak_ptr<Bridge> bridge;
    uint64_t id;

    static HRESULT send_request(const std::weak_ptr<Bridge>& source, Request& r) {
        auto window = source.lock();
        if (!window) return UIA_E_ELEMENTNOTAVAILABLE;
        static std::atomic<UINT_PTR> next{1};
        const auto ticket = next.fetch_add(1);
        auto request = std::make_shared<Request>(std::move(r));
        {
            std::lock_guard lock(window->mutex);
            window->requests.emplace(ticket,request);
        }
        DWORD_PTR result{};
        const auto ok = SendMessageTimeoutW(window->hwnd,request_message,ticket,0,
            SMTO_ABORTIFHUNG | SMTO_ERRORONEXIT,3000,&result);
        std::lock_guard lock(window->mutex);
        if (window->requests.erase(ticket) || !ok) return UIA_E_ELEMENTNOTAVAILABLE;
        r = std::move(*request);
        return static_cast<HRESULT>(result);
    }
    HRESULT send(Request& r) const { return send_request(bridge,r); }
    template<class F> HRESULT read(F f,bool tree=false,bool need_name=false) const noexcept {
        try {
            Request r;
            r.include_cells=tree;
            if (part.active() && !tree) {
                r.action=Action::grid_part; r.target=id; r.part=part; r.need_name=need_name;
            }
            const auto status = send(r);
            if (FAILED(status)) return status;
            for (const auto& e : r.elements) if (e.id==id && (!part.active() ? !e.part.active() :
                (e.part.row==part.row && e.part.column==part.column && e.part.identity==part.identity &&
                 (!part.source || e.part.source==part.source)))) return f(e,r.elements);
            return UIA_E_ELEMENTNOTAVAILABLE;
        } catch (...) { return E_OUTOFMEMORY; }
    }
    HRESULT action(Action a, double number = 0, LPCWSTR text = nullptr) noexcept {
        try {
            Request r; r.action=a; r.target=id; r.number=number; r.part=part;
            if (text) r.text=text;
            return send(r);
        } catch (...) { return E_OUTOFMEMORY; }
    }
    HRESULT scroll(ScrollChange horizontal, ScrollChange vertical) noexcept {
        try {
            Request r;
            r.action=Action::scroll; r.target=id;
            r.horizontal=horizontal; r.vertical=vertical;
            return send(r);
        } catch (...) { return E_OUTOFMEMORY; }
    }
    template<class T, class F> HRESULT read_scroll(T* out, F get) const noexcept {
        if (!out) return E_POINTER;
        return read([&](const Element& e,const auto&) { *out=get(e); return S_OK; });
    }
    template<class I> HRESULT element(uint64_t target,I** out,GridPart address={}) const {
        auto p = Microsoft::WRL::Make<Provider>(bridge,target,address);
        return p ? p.CopyTo(out) : E_OUTOFMEMORY;
    }
    HRESULT grid_element(GridPart address,IRawElementProviderSimple** out) const {
        Request r;
        r.action=Action::grid_part; r.target=id; r.part=address;
        const auto status=send(r);
        if (FAILED(status)) return status;
        return element(id,out,r.elements.front().part);
    }
    HRESULT headers(SAFEARRAY** out,bool column) const noexcept {
        if (!out) return E_POINTER;
        *out=nullptr;
        return read([&](const Element& e,const auto&) -> HRESULT {
            const auto count=column ? (e.grid_item().cell() ? 1u : e.columns) : 0u;
            auto* array=SafeArrayCreateVector(VT_UNKNOWN,0,count);
            if (!array) return E_OUTOFMEMORY;
            for (LONG i=0;i<LONG(count);++i) {
                ComPtr<IRawElementProviderSimple> header;
                const auto col=e.grid_item().cell() ? e.grid_item().column : uint32_t(i);
                HRESULT hr=element(e.editor_grid ? e.editor_grid : id,header.GetAddressOf(),{UINT32_MAX,col});
                if (SUCCEEDED(hr)) hr=SafeArrayPutElement(array,&i,header.Get());
                if (FAILED(hr)) { SafeArrayDestroy(array); return hr; }
            }
            *out=array;
            return S_OK;
        });
    }
    static bool has_text(ui_node_kind kind) {
        return kind==UI_TEXT_BOX || kind==UI_LABEL || kind==UI_TEXT_BLOCK || kind==UI_DOCUMENT_VIEW;
    }
    static int type(ui_node_kind k) {
        switch(k) {
        case UI_TOOL_BAR: return UIA_ToolBarControlTypeId;
        case UI_ICON: return UIA_ImageControlTypeId;
        case UI_COMMAND_BAR: case UI_BUTTON: case UI_TOGGLE_BUTTON: case UI_EXPANDER: return UIA_ButtonControlTypeId;
        case UI_CHECK_BOX: case UI_SWITCH: return UIA_CheckBoxControlTypeId;
        case UI_RADIO_BUTTON: return UIA_RadioButtonControlTypeId;
        case UI_SLIDER: return UIA_SliderControlTypeId;
        case UI_SPIN_BOX: return UIA_SpinnerControlTypeId;
        case UI_PROGRESS_BAR: return UIA_ProgressBarControlTypeId;
        case UI_COMBO_BOX: return UIA_ComboBoxControlTypeId;
        case UI_TEXT_BOX: case UI_PASSWORD_BOX: return UIA_EditControlTypeId;
        case UI_LIST_VIEW: return UIA_ListControlTypeId;
        case UI_SCROLL_VIEW: return UIA_PaneControlTypeId;
        case UI_DATA_GRID: return UIA_DataGridControlTypeId;
        case UI_DATA_GRID_ROW: return UIA_DataItemControlTypeId;
        case UI_LIST_ITEM: return UIA_ListItemControlTypeId;
        case UI_TAB_VIEW: return UIA_TabControlTypeId;
        case UI_TAB_ITEM: return UIA_TabItemControlTypeId;
        case UI_TREE_VIEW: return UIA_TreeControlTypeId;
        case UI_TREE_ITEM: return UIA_TreeItemControlTypeId;
        case UI_HYPERLINK: return UIA_HyperlinkControlTypeId;
        case UI_DOCUMENT_VIEW: return UIA_DocumentControlTypeId;
        case UI_TEXT_BLOCK: case UI_LABEL: return UIA_TextControlTypeId;
        default: return UIA_GroupControlTypeId;
        }
    }
public:
    Provider(std::weak_ptr<Bridge> b,uint64_t target,GridPart address={}) : part(address), bridge(std::move(b)), id(target) {}
    IFACEMETHODIMP get_ProviderOptions(ProviderOptions* out) override { *out=ProviderOptions_ServerSideProvider; return S_OK; }
    IFACEMETHODIMP get_HostRawElementProvider(IRawElementProviderSimple** out) override {
        *out=nullptr; if(id) return S_OK;
        auto b=bridge.lock(); return b ? UiaHostProviderFromHwnd(b->hwnd,out) : UIA_E_ELEMENTNOTAVAILABLE;
    }
    IFACEMETHODIMP GetPatternProvider(PATTERNID pattern,IUnknown** out) override {
        *out=nullptr;
        return read([&](const Element& e,const auto&) -> HRESULT {
            if (!id) return S_OK;
            const auto k=e.kind;
            if (pattern==UIA_InvokePatternId && (k==UI_BUTTON || k==UI_HYPERLINK || k==UI_COMMAND_BAR)) *out=static_cast<IInvokeProvider*>(this);
            if (pattern==UIA_TogglePatternId && (k==UI_TOGGLE_BUTTON || k==UI_CHECK_BOX || k==UI_SWITCH)) *out=static_cast<IToggleProvider*>(this);
            if (pattern==UIA_RangeValuePatternId && (k==UI_SLIDER || k==UI_PROGRESS_BAR || k==UI_SPIN_BOX)) *out=static_cast<IRangeValueProvider*>(this);
            if (pattern==UIA_ValuePatternId && type(k)==UIA_EditControlTypeId) *out=static_cast<IValueProvider*>(this);
            if (pattern==UIA_ExpandCollapsePatternId && (k==UI_TREE_ITEM || k==UI_COMBO_BOX || k==UI_EXPANDER || k==UI_COMMAND_BAR)) *out=static_cast<IExpandCollapseProvider*>(this);
            if (pattern==UIA_SelectionItemPatternId && (k==UI_LIST_ITEM || k==UI_DATA_GRID_ROW || k==UI_RADIO_BUTTON || k==UI_TAB_ITEM || k==UI_TREE_ITEM)) *out=static_cast<ISelectionItemProvider*>(this);
            if (pattern==UIA_SelectionPatternId && (k==UI_LIST_VIEW || k==UI_TREE_VIEW || k==UI_TAB_VIEW || k==UI_COMBO_BOX)) *out=static_cast<ISelectionProvider*>(this);
            if (pattern==UIA_ScrollPatternId && e.scrollable()) *out=static_cast<IScrollProvider*>(this);
            if (pattern==UIA_ScrollItemPatternId && e.scroll_item) *out=static_cast<IScrollItemProvider*>(this);
            if (pattern==UIA_GridPatternId && k==UI_DATA_GRID) *out=static_cast<IGridProvider*>(this);
            if (pattern==UIA_TablePatternId && k==UI_DATA_GRID) *out=static_cast<ITableProvider*>(this);
            if (pattern==UIA_GridItemPatternId && e.grid_item().cell()) *out=static_cast<IGridItemProvider*>(this);
            if (pattern==UIA_TableItemPatternId && e.grid_item().cell()) *out=static_cast<ITableItemProvider*>(this);
            if (pattern==UIA_TextPatternId && has_text(k)) {
                return text_provider(static_cast<IRawElementProviderSimple*>(this),
                    [source=bridge,target=id](TextRequest& range) {
                        Request r;
                        r.action=Action::text_range; r.target=target; r.range=std::move(range);
                        const auto hr=send_request(source,r);
                        range=std::move(r.range);
                        return hr;
                    },out);
            }
            if (*out) (*out)->AddRef();
            return S_OK;
        });
    }
    IFACEMETHODIMP GetPropertyValue(PROPERTYID property,VARIANT* out) override {
        VariantInit(out);
        return read([&](const Element& e,const auto&) -> HRESULT {
            if (property==UIA_ControlTypePropertyId) { out->vt=VT_I4; out->lVal=e.part.header() ? UIA_HeaderItemControlTypeId :
                e.part.cell() ? UIA_DataItemControlTypeId : id ? type(e.kind) : UIA_WindowControlTypeId; }
            else if (e.scrollable() && (property==UIA_ScrollHorizontalScrollPercentPropertyId || property==UIA_ScrollVerticalScrollPercentPropertyId ||
                property==UIA_ScrollHorizontalViewSizePropertyId || property==UIA_ScrollVerticalViewSizePropertyId)) {
                out->vt=VT_R8;
                if (property==UIA_ScrollHorizontalScrollPercentPropertyId) out->dblVal=e.horizontal.percent;
                if (property==UIA_ScrollVerticalScrollPercentPropertyId) out->dblVal=e.vertical.percent;
                if (property==UIA_ScrollHorizontalViewSizePropertyId) out->dblVal=e.horizontal.view;
                if (property==UIA_ScrollVerticalViewSizePropertyId) out->dblVal=e.vertical.view;
            }
            else if (property==UIA_NamePropertyId || property==UIA_AutomationIdPropertyId || property==UIA_FrameworkIdPropertyId) {
                out->vt=VT_BSTR;
                out->bstrVal=SysAllocString(property==UIA_NamePropertyId ? e.name.c_str() : property==UIA_AutomationIdPropertyId ? e.automation_id.c_str() : L"Sunfleck");
                if(!out->bstrVal) return E_OUTOFMEMORY;
            } else {
                bool value;
                switch(property) {
                case UIA_IsEnabledPropertyId: value=e.enabled; break;
                case UIA_IsGridPatternAvailablePropertyId: case UIA_IsTablePatternAvailablePropertyId: value=e.kind==UI_DATA_GRID; break;
                case UIA_IsGridItemPatternAvailablePropertyId: case UIA_IsTableItemPatternAvailablePropertyId: value=e.grid_item().cell(); break;
                case UIA_IsScrollItemPatternAvailablePropertyId: value=e.scroll_item; break;
                case UIA_IsTextPatternAvailablePropertyId: value=has_text(e.kind); break;
                case UIA_IsOffscreenPropertyId: value=e.screen.right<=e.screen.left || e.screen.bottom<=e.screen.top; break;
                case UIA_IsScrollPatternAvailablePropertyId: value=e.scrollable(); break;
                case UIA_ScrollHorizontallyScrollablePropertyId: value=e.horizontal.available(); break;
                case UIA_ScrollVerticallyScrollablePropertyId: value=e.vertical.available(); break;
                case UIA_IsKeyboardFocusablePropertyId: value=e.focusable; break;
                case UIA_HasKeyboardFocusPropertyId: value=e.focused; break;
                case UIA_IsPasswordPropertyId: value=id && e.kind==UI_PASSWORD_BOX; break;
                case UIA_IsContentElementPropertyId: case UIA_IsControlElementPropertyId: value=true; break;
                default: return S_OK;
                }
                out->vt=VT_BOOL; out->boolVal=value ? VARIANT_TRUE : VARIANT_FALSE;
            }
            return S_OK;
        },false,property==UIA_NamePropertyId);
    }
    IFACEMETHODIMP Navigate(NavigateDirection dir,IRawElementProviderFragment** out) override {
        if (!out) return E_POINTER;
        *out=nullptr;
        if (dir==NavigateDirection_Parent && part.active())
            return read([&](const Element&,const auto&){return element(id,out);});
        return read([&](const Element& e,const auto& nodes) -> HRESULT {
            if(dir==NavigateDirection_Parent) return id ? element(e.parent,out) : S_OK;
            const Element* found=nullptr;
            for(const auto& candidate:nodes) {
                if (!candidate.id) continue;
                if(dir==NavigateDirection_FirstChild || dir==NavigateDirection_LastChild) {
                    if (!part.active() && candidate.parent==id) {
                        found=&candidate;
                        if(dir==NavigateDirection_FirstChild) break;
                    }
                } else if(id && candidate.parent==e.parent) {
                    if(dir==NavigateDirection_PreviousSibling && &candidate==&e) break;
                    if(dir==NavigateDirection_NextSibling && found) {found=&candidate; break;}
                    if(dir==NavigateDirection_PreviousSibling || &candidate==&e) found=&candidate;
                }
            }
            return found && found!=&e ? element(found->id,out,found->part) : S_OK;
        },true);
    }
    IFACEMETHODIMP GetRuntimeId(SAFEARRAY** out) override {
        *out=nullptr; if (!id) return S_OK;
        LONG values[]={UiaAppendRuntimeId,static_cast<LONG>(id>>32),static_cast<LONG>(id),
            LONG(part.source>>32),LONG(part.source),LONG(part.identity>>32),LONG(part.identity),
            LONG(part.row),LONG(part.column)};
        const LONG count=part.active() ? LONG(std::size(values)) : 3;
        auto a=SafeArrayCreateVector(VT_I4,0,count); if(!a) return E_OUTOFMEMORY;
        for(LONG i=0;i<count;++i) SafeArrayPutElement(a,&i,&values[i]);
        *out=a; return S_OK;
    }
    IFACEMETHODIMP get_BoundingRectangle(UiaRect* out) override {
        return read([&](const Element& e,const auto&) {auto r=e.screen; *out={double(r.left),double(r.top),double(r.right-r.left),double(r.bottom-r.top)};return S_OK;});
    }
    IFACEMETHODIMP GetEmbeddedFragmentRoots(SAFEARRAY** out) override {*out=nullptr;return S_OK;}
    IFACEMETHODIMP SetFocus() override {return part.active() ? UIA_E_INVALIDOPERATION : action(Action::focus);}
    IFACEMETHODIMP get_FragmentRoot(IRawElementProviderFragmentRoot** out) override {return element(0,out);}
    IFACEMETHODIMP ElementProviderFromPoint(double x,double y,IRawElementProviderFragment** out) override {
        *out=nullptr;
        return read([&](const Element&,const auto& nodes) -> HRESULT {
            for(auto it=nodes.rbegin();it!=nodes.rend();++it) {
                auto r=it->screen; if(x>=r.left && x<r.right && y>=r.top && y<r.bottom) return element(it->id,out,it->part);
            }
            return S_OK;
        },true);
    }
    IFACEMETHODIMP GetFocus(IRawElementProviderFragment** out) override {
        *out=nullptr; return read([&](const Element&,const auto& nodes) -> HRESULT {
            for(const auto& e:nodes) if(e.focused) return element(e.id,out);
            return S_OK;
        });
    }
    IFACEMETHODIMP Invoke() override {return action(Action::invoke);}
    IFACEMETHODIMP Scroll(ScrollAmount horizontal, ScrollAmount vertical) override {
        if (!valid_amount(horizontal) || !valid_amount(vertical)) return E_INVALIDARG;
        return scroll({horizontal}, {vertical});
    }
    IFACEMETHODIMP SetScrollPercent(double horizontal, double vertical) override {
        if (!valid_percent(horizontal) || !valid_percent(vertical)) return E_INVALIDARG;
        return scroll({ScrollAmount_NoAmount, horizontal}, {ScrollAmount_NoAmount, vertical});
    }
    IFACEMETHODIMP get_HorizontallyScrollable(BOOL* out) override {
        return read_scroll(out, [](const Element& e) { return e.horizontal.available(); });
    }
    IFACEMETHODIMP get_VerticallyScrollable(BOOL* out) override {
        return read_scroll(out, [](const Element& e) { return e.vertical.available(); });
    }
    IFACEMETHODIMP get_HorizontalScrollPercent(double* out) override {
        return read_scroll(out, [](const Element& e) { return e.horizontal.percent; });
    }
    IFACEMETHODIMP get_VerticalScrollPercent(double* out) override {
        return read_scroll(out, [](const Element& e) { return e.vertical.percent; });
    }
    IFACEMETHODIMP get_HorizontalViewSize(double* out) override {
        return read_scroll(out, [](const Element& e) { return e.horizontal.view; });
    }
    IFACEMETHODIMP get_VerticalViewSize(double* out) override {
        return read_scroll(out, [](const Element& e) { return e.vertical.view; });
    }
    IFACEMETHODIMP get_RowCount(int* out) override {
        return read_scroll(out,[](const Element& e) { return int(e.rows); });
    }
    IFACEMETHODIMP get_ColumnCount(int* out) override {
        return read_scroll(out,[](const Element& e) { return int(e.columns); });
    }
    IFACEMETHODIMP GetItem(int row,int column,IRawElementProviderSimple** out) override {
        if (!out) return E_POINTER;
        *out=nullptr;
        if (row<0 || column<0) return E_INVALIDARG;
        return read([&](const Element& e,const auto&) -> HRESULT {
            if (uint32_t(row)>=e.rows || uint32_t(column)>=e.columns) return E_INVALIDARG;
            return grid_element({uint32_t(row),uint32_t(column)},out);
        });
    }
    IFACEMETHODIMP get_RowOrColumnMajor(RowOrColumnMajor* out) override {
        if (!out) return E_POINTER;
        *out=RowOrColumnMajor_RowMajor;
        return S_OK;
    }
    IFACEMETHODIMP GetColumnHeaders(SAFEARRAY** out) override { return headers(out,true); }
    IFACEMETHODIMP GetRowHeaders(SAFEARRAY** out) override { return headers(out,false); }
    IFACEMETHODIMP GetColumnHeaderItems(SAFEARRAY** out) override { return headers(out,true); }
    IFACEMETHODIMP GetRowHeaderItems(SAFEARRAY** out) override { return headers(out,false); }
    IFACEMETHODIMP get_Row(int* out) override {
        return read_scroll(out,[](const Element& e){return int(e.grid_item().row);});
    }
    IFACEMETHODIMP get_Column(int* out) override {
        return read_scroll(out,[](const Element& e){return int(e.grid_item().column);});
    }
    IFACEMETHODIMP get_RowSpan(int* out) override { return read_scroll(out,[](const Element&){return 1;}); }
    IFACEMETHODIMP get_ColumnSpan(int* out) override { return read_scroll(out,[](const Element&){return 1;}); }
    IFACEMETHODIMP get_ContainingGrid(IRawElementProviderSimple** out) override {
        if (!out) return E_POINTER;
        *out=nullptr;
        return read([&](const Element& e,const auto&){return element(e.editor_grid ? e.editor_grid : id,out);});
    }
    IFACEMETHODIMP ScrollIntoView() override { return action(Action::scroll_item); }
    IFACEMETHODIMP Toggle() override {return action(Action::toggle);}
    IFACEMETHODIMP get_ToggleState(ToggleState* out) override {return read([&](const Element& e,const auto&){
        *out=(e.kind==UI_CHECK_BOX || e.kind==UI_TOGGLE_BUTTON) && e.number==2 ? ToggleState_Indeterminate : e.number ? ToggleState_On : ToggleState_Off;
        return S_OK;
    });}
    IFACEMETHODIMP SetValue(double v) override {return std::isfinite(v) ? action(Action::number,v) : E_INVALIDARG;}
    IFACEMETHODIMP get_Value(double* out) override {return read([&](const Element& e,const auto&){*out=e.number;return S_OK;});}
    IFACEMETHODIMP get_IsReadOnly(BOOL* out) override {return read([&](const Element& e,const auto&){*out=e.read_only || e.kind==UI_PROGRESS_BAR;return S_OK;});}
    IFACEMETHODIMP get_Maximum(double* out) override {return read([&](const Element& e,const auto&){*out=e.maximum;return S_OK;});}
    IFACEMETHODIMP get_Minimum(double* out) override {return read([&](const Element& e,const auto&){*out=e.minimum;return S_OK;});}
    IFACEMETHODIMP get_LargeChange(double* out) override {*out=10;return S_OK;}
    IFACEMETHODIMP get_SmallChange(double* out) override {return read([&](const Element& e,const auto&){*out=e.small_change;return S_OK;});}
    IFACEMETHODIMP SetValue(LPCWSTR value) override {return value ? action(Action::text,0,value) : E_INVALIDARG;}
    IFACEMETHODIMP get_Value(BSTR* out) override {
        *out=nullptr;return read([&](const Element& e,const auto&) -> HRESULT {
            if(e.kind==UI_PASSWORD_BOX) return E_ACCESSDENIED;
            *out=SysAllocString(e.value.c_str());return *out ? S_OK : E_OUTOFMEMORY;
        });
    }
    IFACEMETHODIMP Expand() override {return action(Action::expand);}
    IFACEMETHODIMP Collapse() override {return action(Action::collapse);}
    IFACEMETHODIMP get_ExpandCollapseState(ExpandCollapseState* out) override {return read([&](const Element& e,const auto&){*out=e.expanded ? ExpandCollapseState_Expanded : ExpandCollapseState_Collapsed;return S_OK;});}
    IFACEMETHODIMP GetSelection(SAFEARRAY** out) override {
        *out=nullptr;
        return read([&](const Element&,const auto& nodes) -> HRESULT {
            auto found=std::find_if(nodes.begin(),nodes.end(),[&](const auto& e) {
                return e.id && e.parent==id && e.selected;
            });
            auto array=SafeArrayCreateVector(VT_UNKNOWN,0,found!=nodes.end() ? 1 : 0);
            if (!array) return E_OUTOFMEMORY;
            if (found!=nodes.end()) {
                ComPtr<IRawElementProviderSimple> selected;
                HRESULT hr=element(found->id,selected.GetAddressOf());
                LONG index=0;
                if (SUCCEEDED(hr)) hr=SafeArrayPutElement(array,&index,selected.Get());
                if (FAILED(hr)) { SafeArrayDestroy(array); return hr; }
            }
            *out=array; return S_OK;
        });
    }
    IFACEMETHODIMP get_CanSelectMultiple(BOOL* out) override { *out=FALSE; return S_OK; }
    IFACEMETHODIMP get_IsSelectionRequired(BOOL* out) override { *out=FALSE; return S_OK; }
    IFACEMETHODIMP Select() override {return action(Action::select);}
    IFACEMETHODIMP AddToSelection() override {return Select();}
    IFACEMETHODIMP RemoveFromSelection() override {return UIA_E_INVALIDOPERATION;}
    IFACEMETHODIMP get_IsSelected(BOOL* out) override {return read([&](const Element& e,const auto&){*out=e.selected;return S_OK;});}
    IFACEMETHODIMP get_SelectionContainer(IRawElementProviderSimple** out) override {return read([&](const Element& e,const auto&){return element(e.parent,out);});}
};

void focus_changed(const Window& window,uint64_t id)
{
    if (!window || !UiaClientsAreListening()) return;
    auto focused=Microsoft::WRL::Make<Provider>(window,id);
    if (focused) UiaRaiseAutomationEvent(focused.Get(),UIA_AutomationFocusChangedEventId);
}

LRESULT provider(const Window& window, WPARAM w, LPARAM l) {
    auto root=Microsoft::WRL::Make<Provider>(window,0);
    return root ? UiaReturnRawElementProvider(window->hwnd,w,l,root.Get()) : 0;
}
}
