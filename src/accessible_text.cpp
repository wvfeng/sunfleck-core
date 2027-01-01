#include "accessible_text.h"
#include "binding.h"
#include "ui_tree.h"
#include "input/hosted_text.h"
#include "dwrite_text.h"
#include <cstring>

namespace accessible_text {
ui_result read(ui_node& node, Content& value)
{
    value = {};
    switch (node.kind) {
    case UI_DOCUMENT_VIEW:
        if (!node.document || node.document->width < 0) return UI_ERROR_INVALID_STATE;
        value = {node.document->plain, node.document->first, node.document->last, true, true};
        return UI_OK;
    case UI_TEXT_BOX:
        value.text = node.text;
        value.read_only = node.read_only;
        value.selectable = true;
        break;
    case UI_TEXT_BLOCK: case UI_LABEL:
        value.text = node.display_text();
        value.read_only = true;
        value.selectable = node.kind == UI_TEXT_BLOCK && node.text_selectable;
        break;
    default:
        // Never read an unsupported control's display text, including PasswordBox.
        return UI_ERROR_UNSUPPORTED;
    }
    if (value.selectable) {
        auto [first,last] = node.selection(value.text.size());
        const bool backward = node.selection_anchor && node.caret == first;
        value.anchor = backward ? last : first;
        value.caret = backward ? first : last;
    }
    return UI_OK;
}

static ui_result reveal_document(ui_node& node, size_t position, bool top)
{
    auto& doc = *node.document;
    if (doc.glyphs.empty()) return UI_OK;
    // Table cells and bidirectional runs need logical offsets, not screen order.
    const document::Glyph* match = nullptr;
    for (const auto& glyph : doc.glyphs) {
        if (glyph.index > position && match) break;
        match = &glyph;
    }
    const auto r = match->bounds;
    const int height = node.bounds.bottom-node.bounds.top;
    const int offset = top ? r.top : r.bottom-height;
    const auto& block = doc.blocks[match->block];
    if (block.kind=="table" || block.kind=="code") {
        int& left = doc.horizontal[match->block];
        left = std::max(0,std::min(r.left,std::max(left,r.right-doc.width+24)));
    }
    return ui_document_set_scroll(&node,std::clamp(offset,0,int(node.scroll_limit)));
}

static ui_result reveal_editor(ui_node& node, size_t index, bool trailing, bool top)
{
    const auto bounds = node.text_bounds;
    const int width = bounds.right-bounds.left, height = bounds.bottom-bounds.top;
    if (width<=0 || height<=0 || node.hosted_editor.composing) return UI_ERROR_INVALID_STATE;
    auto& view = node.hosted_editor;
    auto format = node.resolved_font;
    if (!node.accepts_return) format.wrapping = UI_TEXT_NO_WRAP;
    TextFormatScope scope(format);
    const unsigned dpi = node.layout_cache.inputs.dpi ? node.layout_cache.inputs.dpi : 96;
    layout::Box rect;
#ifdef _WIN32
    if (node.text.size()>TextPages::page_size) {
        if (!node.editor_pages) node.editor_pages=std::make_unique<EditorPages>();
        rect=node.editor_pages->insertion(node.text,dpi,width,index,trailing);
    } else {
        const auto caret=windows_text::editor_caret(node.text,dpi,width,index,trailing);
        rect={caret.x,caret.y,caret.x+1,caret.y+caret.height};
    }
#else
    const auto it=std::find_if(node.text_stops.begin(),node.text_stops.end(),
        [&](const auto& stop){return stop.index==index;});
    if (it==node.text_stops.end()) return UI_ERROR_INVALID_STATE;
    const int x=it->x-bounds.left+view.scroll_x,y=it->y-bounds.top+view.scroll_y;
    rect={x,y,x+1,y+text_line_height(dpi)};
#endif
    if (rect.left<view.scroll_x) view.scroll_x=int(std::floor(rect.left));
    else if (rect.right>view.scroll_x+width) view.scroll_x=int(std::ceil(rect.right))-width;
    view.scroll_y=std::max(0,top ? int(std::floor(rect.top)) : int(std::ceil(rect.bottom))-height);
    view.reveal=false;
    binding_app_dirty(node.owner);
    return UI_OK;
}

static ui_result change(ui_node* node, uint32_t a, uint32_t b, bool scroll, bool align_top)
{
    if (!node) return UI_ERROR_INVALID_ARGUMENT;
    if (auto rc=binding_app_check(node->owner); rc!=UI_OK) return rc;
    try {
        Content content;
        if (auto rc=read(*node,content); rc!=UI_OK) return rc;
        if (!content.selectable || (scroll && node->kind==UI_TEXT_BLOCK)) return UI_ERROR_UNSUPPORTED;
        if (!node->is_enabled()) return UI_ERROR_INVALID_STATE;
        if (!scroll && node->kind==UI_TEXT_BOX)
            return ui_node_set_text_selection(node,std::min(a,b),std::max(a,b),a>b);
        const size_t anchor=hosted_text::native_offset(content.text,a);
        const size_t caret=a==b ? anchor : hosted_text::native_offset(content.text,b);
        const auto format=text_format::effective(*node);
        TextFormatScope scope(format);
        if (!boundary(content.text,anchor) || (anchor!=caret && !boundary(content.text,caret)))
            return UI_ERROR_INVALID_ARGUMENT;
        if (scroll) {
            if (node->kind==UI_DOCUMENT_VIEW)
                return reveal_document(*node,align_top || anchor==caret ? anchor : caret-1,align_top);
            return reveal_editor(*node,align_top ? anchor : caret,!align_top && anchor!=caret,align_top);
        }
        if (node->kind==UI_DOCUMENT_VIEW) {
            node->document->first=anchor;
            node->document->last=caret;
        } else {
            node->set_text_selection(std::min(anchor,caret),std::max(anchor,caret),anchor>caret);
            node->select_all=anchor!=caret && std::min(anchor,caret)==0 && std::max(anchor,caret)==content.text.size();
        }
        binding_app_dirty(node->owner);
        return UI_OK;
    } catch (const std::range_error&) { return UI_ERROR_INVALID_ARGUMENT; }
      catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
      catch (...) { return UI_ERROR_INVALID_STATE; }
}
}

ui_result ui_node_get_accessible_text(ui_node* node, ui_accessible_text_info* info, char* utf8, size_t* size)
{
    if (!node || !info || !size) return UI_ERROR_INVALID_ARGUMENT;
    if (auto rc=binding_app_check(node->owner); rc!=UI_OK) return rc;
    try {
        accessible_text::Content content;
        if (auto rc=accessible_text::read(*node,content); rc!=UI_OK) return rc;
        const auto text=content.text;
        const auto encoded=hosted_text::encode(text);
        *info={hosted_text::utf16_offset(text,text.size()),hosted_text::utf16_offset(text,content.anchor),
               hosted_text::utf16_offset(text,content.caret),content.read_only,content.selectable};
        const size_t capacity=utf8 ? *size : 0;
        *size=encoded.size()+1;
        if (utf8) {
            if (capacity<*size) return UI_ERROR_BUFFER_TOO_SMALL;
            std::memcpy(utf8,encoded.c_str(),*size);
        }
        return UI_OK;
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
      catch (...) { return UI_ERROR_INVALID_STATE; }
}

ui_result ui_node_select_accessible_text(ui_node* node, uint32_t anchor, uint32_t caret)
{
    return accessible_text::change(node,anchor,caret,false,false);
}

ui_result ui_node_scroll_text_into_view(ui_node* node, uint32_t start, uint32_t end, uint32_t align_top)
{
    if (start>end || align_top>1) return UI_ERROR_INVALID_ARGUMENT;
    return accessible_text::change(node,start,end,true,align_top!=0);
}
