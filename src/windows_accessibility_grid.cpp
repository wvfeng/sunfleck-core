#define NOMINMAX
#include "windows_accessibility.h"
#include "accessible_grid.h"
#include "ui_tree.h"
#include "utf8_text.h"

namespace accessibility {
HRESULT describe_part(ui_node& grid, GridPart part, POINT origin, Element& out, bool with_text)
{
    if (grid.kind!=UI_DATA_GRID || !part.active()) return UIA_E_ELEMENTNOTAVAILABLE;
    const uint64_t source=grid.items_source ? grid.items_source->debug_id : 0;
    if (part.source && part.source!=source) return UIA_E_ELEMENTNOTAVAILABLE;
    // Headers belong to columns, not to the current ItemsSource.
    part.source=part.header() ? 0 : source;
    ui_rect bounds{};
    ui_grid_accessible_cell info{};
    const auto query=[&](char* text,size_t* size) {
        if (part.header()) return ui_data_grid_accessible_header(&grid,part.column,text,size,&bounds);
        return ui_data_grid_accessible_cell(&grid,part.row,part.column,text,size,&info);
    };
    if (query(nullptr,nullptr)!=UI_OK || (part.identity && info.identity!=part.identity))
        return UIA_E_ELEMENTNOTAVAILABLE;
    if (with_text) {
        // Most titles and cell values fit in one read. Never query a virtual
        // display value when a client asks only for coordinates or navigation.
        char local[256];
        size_t bytes=sizeof(local);
        auto result=query(local,&bytes);
        if (result==UI_OK) out.name=utf8_text::decode(local);
        else if (result==UI_ERROR_BUFFER_TOO_SMALL && bytes) {
            std::string value(bytes,'\0');
            if (query(value.data(),&bytes)!=UI_OK) return UIA_E_ELEMENTNOTAVAILABLE;
            out.name=utf8_text::decode(value.c_str());
        } else return UIA_E_ELEMENTNOTAVAILABLE;
    }
    if (part.cell()) {
        part.identity=info.identity;
        bounds=info.bounds;
        out.selected=info.selected!=0;
        out.scroll_item=true;
    }
    out.id=out.parent=grid.debug_id;
    out.part=part;
    out.enabled=grid.is_enabled();
    out.automation_id=utf8_text::decode(grid.fleck_id)+(part.header() ? L".Header." :
        L".Cell."+std::to_wstring(part.row)+L".")+std::to_wstring(part.column);
    if (bounds.width>0 && bounds.height>0) {
        const auto x=origin.x+bounds.x,y=origin.y+bounds.y;
        out.screen={x,y,x+bounds.width,y+bounds.height};
    }
    return S_OK;
}

void visible_parts(ui_node& grid, POINT origin, std::vector<Element>& out)
{
    const auto view=accessible_grid::viewport(grid);
    const auto append=[&](uint32_t row, uint32_t col) {
        Element child;
        if (SUCCEEDED(describe_part(grid,{row,col},origin,child,false)) &&
            child.screen.right>child.screen.left) out.push_back(std::move(child));
    };
    const auto append_row=[&](uint32_t row) {
        for (uint32_t c=0;c<view.frozen_count;++c) append(row,c);
        for (uint32_t c=0;c<view.column_count;++c) append(row,view.first_column+c);
    };
    append_row(UINT32_MAX);
    for (uint32_t i=0;i<view.row_count;++i) append_row(view.first_row+i);
}
}
