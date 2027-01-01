#define NOMINMAX
#include "windows_accessibility.h"
#include "accessible_text.h"
#include "ui_tree.h"
#include "dwrite_text.h"
#include <algorithm>

namespace accessibility {
namespace {
// Keep range geometry in the same physical screen space as the fragment.
// Use actual shaped clusters, including both edges of a soft wrap or bidi run.
void geometry(ui_node& node, TextRequest& r, POINT origin)
{
    auto clip=node.visible;
    if (node.kind==UI_TEXT_BOX) {
        const auto area=node.text_bounds;
        clip={std::max(clip.left,area.left),std::max(clip.top,area.top),
              std::min(clip.right,area.right),std::min(clip.bottom,area.bottom)};
    }
    const bool single=node.kind==UI_TEXT_BOX && !node.accepts_return;
    int line_top=0,line_bottom=0;
    auto append=[&](size_t start,size_t end,layout::Rect box) {
        if (start>=end || end>r.text.size()) return;
        RECT rect{};
        const int x0=std::max(clip.left,box.left),y0=std::max(clip.top,box.top);
        const int x1=std::min(clip.right,box.right),y1=std::min(clip.bottom,box.bottom);
        if (x1>x0 && y1>y0) {
            rect={origin.x+x0,origin.y+y0,origin.x+x1,origin.y+y1};
            r.characters.push_back({start,end,rect});
        }
        // Fallback fonts can shift the ink top within one visual line (emoji,
        // CJK). Start a new line only when the vertical bands separate.
        const auto overlap=std::min(line_bottom,box.bottom)-std::max(line_top,box.top);
        const auto height=std::min(line_bottom-line_top,box.bottom-box.top);
        if (r.lines.empty() || (!single && overlap*2<height)) {
            line_top=box.top; line_bottom=box.bottom;
            r.lines.push_back({start,end,{}});
        } else r.lines.back().end=std::max(end,r.lines.back().end);
    };
    if (node.kind==UI_DOCUMENT_VIEW) {
        const auto& doc=*node.document;
        for (const auto& g:doc.glyphs) {
            const int dx=node.bounds.left-(doc.horizontal.contains(g.block)?doc.horizontal.at(g.block):0);
            const int dy=node.bounds.top-int(std::lround(node.offset));
            const auto b=g.bounds;
            append(g.index,g.index+g.text.size(),{dx+b.left,dy+b.top,dx+b.right,dy+b.bottom});
        }
        return;
    }
    const auto dpi=std::max(1u,node.layout_cache.inputs.dpi);
    TextFormatScope scope(node.resolved_font);
    InlineTextScope runs(node.resolved_runs);
    if (node.kind==UI_TEXT_BOX || (node.text_selectable && !node.text_stops.empty())) {
        if (node.hosted_editor.composing) return;
        const int h=text_line_height(dpi);
        const TextStop* first=nullptr;
        for (size_t i=0;i<node.text_stops.size();++i) {
            const auto& stop=node.text_stops[i];
            if (stop.trailing) continue;
            if (first && first->index<stop.index) {
                const auto& next=i+1<node.text_stops.size() ? node.text_stops[i+1] : stop;
                const auto& last=next.trailing && next.index==stop.index ? next : stop;
                if (first->y==last.y) {
                    const int left=std::min(first->x,last.x),right=std::max(first->x,last.x);
                    append(first->index,stop.index,{left,first->y,std::max(left+1,right),first->y+h});
                }
            }
            first=&stop;
        }
        return;
    }
    auto bounds=node.text_bounds;
    if (bounds.right<=bounds.left || bounds.bottom<=bounds.top) bounds=node.bounds;
    auto add_page=[&](size_t offset,size_t length,int x,int y,int width) {
        if (offset>r.text.size()) return;
        const auto text=std::wstring_view(r.text).substr(offset,length);
        for (const auto& f:windows_text::fragments(text,dpi,width)) {
            const auto b=f.bounds;
            append(offset+f.start,offset+f.start+f.length,{x+b.left,y+b.top,x+b.right,y+b.bottom});
        }
    };
    if (node.text_pages) {
        for (const auto& p:node.text_pages->current.pages) {
            if (bounds.top+p.bottom<=clip.top || bounds.top+p.top>=clip.bottom) continue;
            auto format=node.resolved_font;
            if (p.horizontal) { format.wrapping=UI_TEXT_NO_WRAP; format.alignment=UI_TEXT_ALIGN_LEFT; }
            TextFormatScope page(format);
            std::vector<StyledRun> local;
            for (const auto& run:node.resolved_runs) {
                const auto l=std::max(p.start,size_t(run.start)),h=std::min(p.start+p.length,size_t(run.start)+run.length);
                if (l<h) local.push_back({uint32_t(l-p.start),uint32_t(h-l),run.format});
            }
            InlineTextScope slice(local);
            add_page(p.start,p.length,bounds.left+int(std::lround(p.left)),bounds.top+int(std::lround(p.top)),int(std::lround(p.width)));
        }
    } else add_page(0,r.text.size(),bounds.left,bounds.top,bounds.right-bounds.left);
}
}

HRESULT text_request(ui_node& node, TextRequest& request, HWND window, POINT origin)
{
    accessible_text::Content content;
    if (accessible_text::read(node,content)!=UI_OK) return UIA_E_ELEMENTNOTAVAILABLE;
    if (request.action!=TextAction::inspect) {
        if (request.text!=content.text) return UIA_E_ELEMENTNOTAVAILABLE;
        if (!node.is_enabled()) return UIA_E_ELEMENTNOTENABLED;
        if (request.end>UINT32_MAX || request.start>request.end) return E_INVALIDARG;
        const auto first=uint32_t(request.start), last=uint32_t(request.end);
        auto rc=request.action==TextAction::select ? ui_node_select_accessible_text(&node,first,last)
            : ui_node_scroll_text_into_view(&node,first,last,request.align_top);
        if (rc==UI_ERROR_INVALID_ARGUMENT) return E_INVALIDARG;
        // A selectable TextBlock paints the selection and processes Copy only
        // when focused. Plain inspection and scrolling leave focus unchanged.
        if (rc==UI_OK && node.kind==UI_TEXT_BLOCK && request.action==TextAction::select)
            rc=ui_node_focus(&node);
        return rc==UI_OK ? S_OK : UIA_E_INVALIDOPERATION;
    }
    request.window=window; request.target=node.debug_id;
    request.text=content.text; request.anchor=content.anchor; request.caret=content.caret;
    request.read_only=content.read_only; request.selectable=content.selectable;
    request.enabled=node.is_enabled(); request.rtl=node.resolved_font.flow==UI_FLOW_RIGHT_TO_LEFT;
    request.scrollable=node.kind==UI_TEXT_BOX || node.kind==UI_DOCUMENT_VIEW;
    if (request.geometry) geometry(node,request,origin);
    return S_OK;
}
}
