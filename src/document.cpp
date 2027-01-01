#include "document.h"
#include "binding.h"
#include "resource_limits.h"
#include "ui_tree.h"
#include "dock_json.h"
#include "input/hosted_text.h"
#include "dwrite_text.h"
#include <algorithm>
#include <cmath>
#include <set>
#include <thread>
#include <cstring>

namespace document {
using layout::Rect;
using Color = std::array<uint8_t, 4>;
static Rect intersect(Rect a, Rect b) { return {std::max(a.left,b.left),std::max(a.top,b.top),std::min(a.right,b.right),std::min(a.bottom,b.bottom)}; }
static bool inside(Rect r,int x,int y) { return x>=r.left && x<r.right && y>=r.top && y<r.bottom; }
static void fill(std::vector<FillRectCommand>& out, Rect r, Rect clip, Color c) {
    r=intersect(r,clip); if(r.right>r.left && r.bottom>r.top) out.push_back({r.left,r.top,r.right,r.bottom,c});
}
std::shared_ptr<State> parse(std::string_view json) {
    if(json.size()>resource_limits::document_bytes) throw std::range_error("Document too large");
    auto root=docking::json::Reader(json, resource_limits::mib, resource_limits::document_bytes).parse();
    if(root.at("version").number(1,1)!=1) throw std::range_error("Document version");
    auto result=std::make_shared<State>();
    std::set<std::string> ids;
    for(const auto& item:root.at("blocks").array()) {
        Block b; b.kind=item.at("kind").string();
        if(b.kind!="heading" && b.kind!="paragraph" && b.kind!="code" && b.kind!="quote" && b.kind!="list" && b.kind!="table" && b.kind!="rule" && b.kind!="image") throw std::range_error("Document block");
        if(item.has("id")) { b.id=item.at("id").string(); if(!b.id.empty()&&!ids.insert(b.id).second) throw std::range_error("Duplicate heading"); }
        if(item.has("level")) b.level=item.at("level").number(0,6);
        if(item.has("indent")) b.indent=item.at("indent").number(0,32);
        if(item.has("language")) b.language=item.at("language").string();
        if(item.has("raw")) b.raw=item.at("raw").string();
        if(item.has("spans")) for(const auto& entry:item.at("spans").array()) {
            Span s; s.text=hosted_text::decode(entry.at("text").string());
            if(entry.has("href")) s.href=entry.at("href").string();
            if(entry.has("color")) s.color=entry.at("color").string();
            if(entry.has("flags")) s.flags=entry.at("flags").number(0,7);
            b.spans.push_back(std::move(s));
        }
        if(item.has("image")) {
            const auto& im=item.at("image"); b.image.width=im.at("width").number(1,1024); b.image.height=im.at("height").number(1,1024);
            const auto& rows=im.at("rows").array();
            for(const auto& row:rows) {
                const auto& hex=row.string();
                if(hex.size()!=b.image.width*6) throw std::range_error("Image row");
                for(size_t i=0;i<hex.size();i+=2) {
                    auto nibble=[](char c)->int { if(c>='0'&&c<='9') return c-'0'; if(c>='a'&&c<='f') return c-'a'+10; throw std::range_error("Image encoding"); };
                    b.image.rgb.push_back(uint8_t(nibble(hex[i])*16+nibble(hex[i+1])));
                }
            }
            if(b.image.rgb.size()!=size_t(b.image.width)*b.image.height*3) throw std::range_error("Image size");
        }
        result->blocks.push_back(std::move(b));
    }
    return result;
}
static void font(unsigned flags) { document_text_style(flags); }
// A print layout records indivisible rows in document coordinates. It uses
// the same shaper, paragraph runs, glyph positions and image data as the view.
struct Paper {
    int height;
    std::vector<std::pair<int,int>> rows;
};
static void layout(State& s,int width,unsigned dpi,Paper* paper=nullptr) {
    s.format=active_text_format(); s.font_revision=text_resource_revision;
    s.width=width; s.dpi=dpi; s.glyphs.clear(); s.boxes.clear(); s.paragraphs.clear(); s.anchors.clear(); s.plain.clear();
    const auto px=[&](int v){return std::max(1,int(v*dpi/96));};
    std::map<std::tuple<std::wstring,unsigned,unsigned>,int> advances;
    int y=paper ? 0 : px(24);
    for(size_t bi=0;bi<s.blocks.size();++bi) {
        const auto& b=s.blocks[bi];
        const bool wide=b.kind=="code"||b.kind=="table";
        const int left=paper ? std::min(width-px(32),int(b.indent)*px(18)+(b.kind=="quote"?px(8):0))
                             : px(24+int(b.indent)*18);
        const int right=paper ? width : std::max(left+px(32),width-px(30));
        if(!b.id.empty()) s.anchors[b.id]=y-px(16);
        const unsigned size=b.kind=="heading" ? (b.level==1?30:b.level==2?23:19): b.kind=="code"?14:16;
        const unsigned td=std::max(1u,dpi*size/14);
        font(b.kind=="code"||b.kind=="table"?4:0);
        const int line=std::max(px(int(size)*3/2),text_line_height(td)+px(3));
        const int top=y;
        if(b.kind=="code" && !paper) y+=px(32);
        if(b.kind=="rule") { y+=px(16); s.boxes.push_back({{left,top,right,y},bi}); continue; }
        if(b.kind=="image" && b.image.width) {
            int w=std::min(right-left,px(b.image.width));
            if (paper) w=std::min(w,std::max(1,int(int64_t(paper->height)*b.image.width/b.image.height)));
            int h=std::max(1,int(int64_t(w)*b.image.height/b.image.width));
            y+=paper ? std::min(h,paper->height) : h;
            s.boxes.push_back({{left,top,left+w,y},bi}); y+=px(18); continue;
        }
#ifdef _WIN32
        {
            Paragraph p; p.format=active_text_format(); p.dpi=td; p.start=s.plain.size();
            p.format.trimming_set=true; p.format.trimming=UI_TEXT_TRIM_NONE;
            if (wide) { p.format.wrapping=UI_TEXT_NO_WRAP; p.format.alignment=UI_TEXT_ALIGN_LEFT; }
            if (paper) p.format.wrapping=UI_TEXT_WRAP;
            struct Link { size_t start,end; const Span* span; };
            std::vector<Link> links;
            for (const auto& span:b.spans) {
                const auto start=p.text.size();
                for (auto ch:span.text) if (ch!=L'\r') p.text+=ch;
                auto f=p.format;
                const unsigned flags=span.flags|(b.kind=="heading"?1:0)|(wide?4:0);
                if (flags&1) f.weight=UI_FONT_BOLD;
                if (flags&2) f.style=UI_FONT_ITALIC;
                if (flags&4) f.family="Consolas";
                if (!span.href.empty()) f.decorations|=UI_TEXT_UNDERLINE;
                p.runs.push_back({uint32_t(start),uint32_t(p.text.size()-start),std::move(f)});
                p.colors.push_back(!span.color.empty() ? span.color.find("comment")!=std::string::npos?2:span.color.find("string")!=std::string::npos?3:1 : !span.href.empty()?1:0);
                links.push_back({start,p.text.size(),&span});
            }
            int maxx=right;
            auto place=[&](Paragraph paragraph,int x,int row_y,int content_width) {
                TextFormatScope format_scope(paragraph.format); InlineTextScope inline_scope(paragraph.runs);
                const int content_height=windows_text::height(paragraph.text,td,content_width);
                int paragraph_right=x+content_width;
                if (paper) {
                    // Printing needs line breaks, not selection stops for every character.
                    if (b.kind!="table") {
                        int begin=0;
                        for (int end:windows_text::line_ends(paragraph.text,td,content_width)) {
                            paper->rows.emplace_back(row_y+begin,row_y+end);
                            begin=end;
                        }
                    }
                } else for (const auto& fragment:windows_text::fragments(paragraph.text,td,content_width)) {
                    auto r=fragment.bounds; r.left+=x; r.right+=x; r.top+=row_y; r.bottom+=row_y;
                    maxx=std::max(maxx,r.right);
                    if (wide && !paper) paragraph_right=std::max(paragraph_right,r.right);
                    const auto index=paragraph.start-p.start+fragment.start;
                    const auto link=std::find_if(links.begin(),links.end(),[&](const auto& item){return index>=item.start && index<item.end;});
                    const auto* span=link!=links.end()?link->span:nullptr;
                    s.glyphs.push_back({r,paragraph.text.substr(fragment.start,fragment.length),td,span?span->flags:0,paragraph.start+fragment.start,bi,span?span->href:"",span?span->color:"",fragment.rtl});
                }
                paragraph.bounds={x,row_y,paragraph_right,row_y+content_height};
                s.paragraphs.emplace(bi,std::move(paragraph));
                return content_height;
            };
            s.plain+=p.text; s.plain+=L'\n';
            if (b.kind=="table") {
                struct Cell { Paragraph paragraph; size_t row,column; };
                std::vector<Cell> cells;
                std::vector<int> columns;
                size_t row=0,column=0,start=0;
                // Delimiters remain in plain text, but each cell is a separate
                // bidi paragraph. Run ranges are intersected with the cell so
                // shaping and combining clusters can cross style boundaries.
                for (size_t end=0;end<=p.text.size();++end) {
                    if (end<p.text.size() && p.text[end]!=L'\t' && p.text[end]!=L'\n') continue;
                    if (end==p.text.size() && start==end && end && p.text.back()==L'\n') break;
                    Paragraph cell; cell.text=p.text.substr(start,end-start); cell.format=p.format;
                    cell.dpi=td; cell.start=p.start+start;
                    for (size_t i=0;i<p.runs.size();++i) {
                        const auto& run=p.runs[i];
                        const auto first=std::max(start,size_t(run.start)), last=std::min(end,size_t(run.start)+run.length);
                        if (last>first) {
                            cell.runs.push_back({uint32_t(first-start),uint32_t(last-first),run.format});
                            cell.colors.push_back(p.colors[i]);
                        }
                    }
                    TextFormatScope format_scope(cell.format); InlineTextScope inline_scope(cell.runs);
                    if (columns.size()<=column) columns.resize(column+1);
                    columns[column]=std::max(columns[column],windows_text::width(cell.text,td)+px(24));
                    cells.push_back({std::move(cell),row,column});
                    if (end<p.text.size() && p.text[end]==L'\n') { ++row; column=0; } else ++column;
                    start=end+1;
                }
                if (paper && !columns.empty()) {
                    const int available=right-left;
                    if (columns.size()>size_t(available/px(16))) throw std::range_error("Table too wide for paper");
                    int64_t total=0;
                    for (int value:columns) total+=value;
                    if (total>available) std::fill(columns.begin(),columns.end(),available/int(columns.size()));
                }
                size_t current_row=0; int row_height=line,x=left;
                for (auto& cell:cells) {
                    if (cell.row!=current_row) {
                        if (paper) paper->rows.emplace_back(y,y+row_height);
                        y+=row_height; row_height=line; x=left; current_row=cell.row;
                    }
                    row_height=std::max(row_height,place(std::move(cell.paragraph),x,y,columns[cell.column]-px(12)));
                    x+=columns[cell.column]; maxx=std::max(maxx,x);
                }
                if (paper) paper->rows.emplace_back(y,y+row_height);
                y+=row_height;
            } else {
                y+=place(p,left,y,right-left);
            }
            y+=px(12);
            s.boxes.push_back({{left-px(8),top,maxx+px(8),y},bi});
            y+=px(b.kind=="heading"?8:12);
            continue;
        }
#endif
        std::vector<int> columns;
        if(b.kind=="table" && !paper) {
            std::wstring all;for(const auto& span:b.spans)all+=span.text;
            std::wstring cell;size_t column=0;
            for(auto ch:all) {
                if(ch==L'\t'||ch==L'\n') {
                    if(columns.size()<=column)columns.resize(column+1);
                    columns[column]=std::max(columns[column],text_width(cell.c_str(),td)+px(24));
                    cell.clear();column=ch==L'\n'?0:column+1;
                }else cell+=ch;
            }
        }
        size_t column=0;
        int x=left, maxx=right;
        for(const auto& span:b.spans) {
            const unsigned flags=span.flags|(b.kind=="heading"?1:0)|(b.kind=="code"?4:0);
            font(flags);
            for(size_t ci=0;ci<span.text.size();++ci) {
                const auto ch=span.text[ci];
                if(ch=='\r') continue;
                const size_t index=s.plain.size(); s.plain+=ch;
                if(ch=='\n') { x=left;column=0;y+=line;continue; }
                std::wstring text(1,ch=='\t'?L' ':ch);
                if(sizeof(wchar_t)==2 && ch>=0xd800 && ch<=0xdbff && ci+1<span.text.size()) {text+=span.text[++ci];s.plain+=text.back();}
                const auto key=std::tuple{text,td,flags};
                auto found=advances.find(key);
                int advance=(found!=advances.end()?found->second:advances.emplace(key,std::max(1,text_width(text.c_str(),td))).first->second)*(ch=='\t'?4:1);
                if(ch=='\t' && b.kind=="table" && !paper) {int edge=left;for(size_t j=0;j<=column&&j<columns.size();++j)edge+=columns[j];advance=std::max(px(12),edge-x);++column;}
                if((!wide || paper) && x+advance>right && x>left) { x=left;y+=line; }
                s.glyphs.push_back({{x,y,x+advance,y+line},std::move(text),td,flags,index,bi,span.href,span.color});
                x+=advance; maxx=std::max(maxx,x);
            }
        }
        s.plain+=L'\n'; y+=line+px(12);
        s.boxes.push_back({{left-px(8),top,maxx+px(8),y},bi});
        y+=px(b.kind=="heading"?8:12);
    }
    font(0); s.height=y+px(24); s.first=std::min(s.first,s.plain.size()); s.last=std::min(s.last,s.plain.size());
}
static Rect screen(const ui_node& n,Rect r,size_t block) {
    const auto& s=*n.document;
    const int x=n.bounds.left-(s.horizontal.contains(block)?s.horizontal.at(block):0);
    return layout::Box{r.left+x,r.top+n.bounds.top-n.offset,r.right+x,r.bottom+n.bounds.top-n.offset};
}
static void paint_content(const State& s,Rect area,Rect clip,GalleryStyle style,unsigned dpi,
                          std::vector<FillRectCommand>& out,int offset,uint8_t* pixels=nullptr,int stride=0) {
    const auto project=[&](Rect r,size_t block) {
        const int x=area.left-(s.horizontal.contains(block)?s.horizontal.at(block):0);
        const int y=area.top-offset;
        return Rect{r.left+x,r.top+y,r.right+x,r.bottom+y};
    };
    const int top=clip.top-area.top+offset,bottom=clip.bottom-area.top+offset;
    const auto first=std::lower_bound(s.boxes.begin(),s.boxes.end(),top,
        [](const Box& box,int y){return box.bounds.bottom<=y;});
    const auto last=std::lower_bound(first,s.boxes.end(),bottom,
        [](const Box& box,int y){return box.bounds.top<y;});
    const auto begin_block=size_t(first-s.boxes.begin()),end_block=size_t(last-s.boxes.begin());
    const auto ink=text_foreground(theme_rgb(style.colors[UI_THEME_TEXT])), blue=theme_rgb(style.colors[UI_THEME_PRIMARY]);
    const auto panel=theme_rgb(style.colors[UI_THEME_CONTROL]), divider=theme_rgb(style.colors[UI_THEME_DIVIDER]);
    if(!pixels) fill(out,area,clip,theme_rgb(style.colors[UI_THEME_BACKGROUND]));
    for(auto it=first;it!=last;++it) {
        const auto& box=*it;
        auto r=project(box.bounds,box.block); const auto& b=s.blocks[box.block];
        if(r.bottom<clip.top||r.top>clip.bottom) continue;
        if(b.kind=="code"||b.kind=="table") fill(out,r,clip,panel);
        if(b.kind=="quote") fill(out,{r.left,r.top,r.left+3,r.bottom},clip,blue);
        if(b.kind=="rule") fill(out,{r.left,r.top,r.right,r.top+1},clip,divider);
        if(!pixels && b.kind=="code") {
            const auto label=hosted_text::decode(b.language+"     复制代码");
            Rect header{area.left+24,r.top,area.right-24,r.top+int(28*dpi/96)};
            append_text(out,header,clip,blue,dpi,label.c_str(),true,nullptr,false);
        }
        if(b.kind=="image" && b.image.width) for(int y=std::max(r.top,clip.top);y<std::min(r.bottom,clip.bottom);++y) for(int x=std::max(r.left,clip.left);x<std::min(r.right,clip.right);++x) {
            const size_t index=(size_t(y-r.top)*b.image.height/std::max(1,r.bottom-r.top)*b.image.width+size_t(x-r.left)*b.image.width/std::max(1,r.right-r.left))*3;
            // Page blocks never overlap. Avoid allocating one drawing command per image pixel.
            if(pixels) {
                auto* target=pixels+(size_t(y)*stride+x)*4;
                std::memcpy(target,b.image.rgb.data()+index,3);
                target[3]=255;
            } else fill(out,{x,y,x+1,y+1},clip,{b.image.rgb[index],b.image.rgb[index+1],b.image.rgb[index+2],255});
        }
    }
    const auto low=std::min(s.first,s.last),high=std::max(s.first,s.last);
#ifdef _WIN32
    for (auto it=s.paragraphs.lower_bound(begin_block);it!=s.paragraphs.end() && it->first<end_block;++it) {
        const auto& [block,p]=*it;
        const layout::Box paragraph_bounds=project(p.bounds,block);
        const auto bounds=intersect(paragraph_bounds,clip);
        if (bounds.bottom<=bounds.top || bounds.right<=bounds.left) continue;
        auto runs=p.runs;
        const Color colors[]={ink,blue,{105,130,120,255},{38,150,100,255}};
        for (size_t i=0;i<runs.size();++i) {
            const auto c=colors[p.colors[i]];
            runs[i].format.foreground_set=true;
            runs[i].format.foreground=(uint32_t(c[3])<<24)|(uint32_t(c[0])<<16)|(uint32_t(c[1])<<8)|c[2];
        }
        TextFormatScope format_scope(p.format); InlineTextScope inline_scope(runs);
        HostedEditor hosted; hosted.active=true; hosted.reveal=false;
        hosted.first=std::clamp(low,p.start,p.start+p.text.size())-p.start;
        hosted.last=std::clamp(high,p.start,p.start+p.text.size())-p.start;
        std::vector<TextStop> stops;
        EditorGeometry selection{stops,0,false,&hosted,theme_rgb(style.colors[UI_THEME_SELECTED]),theme_rgb(style.colors[UI_THEME_ON_PRIMARY])};
        windows_text::append(out,bounds,clip,ink,p.dpi,p.text.c_str(),false,pixels?nullptr:&selection,0,&paragraph_bounds);
    }
#endif
    auto glyph=std::lower_bound(s.glyphs.begin(),s.glyphs.end(),begin_block,
        [](const Glyph& g,size_t block){return g.block<block;});
    for(;glyph!=s.glyphs.end() && glyph->block<end_block;++glyph) {
        const auto& g=*glyph;
        if (s.paragraphs.contains(g.block)) continue;
        auto r=project(g.bounds,g.block);
        if(r.bottom<=clip.top||r.top>=clip.bottom||r.right<=clip.left||r.left>=clip.right) continue;
        auto c=g.href.empty()?ink:blue;
        if(!g.color.empty()) c= g.color.find("comment")!=std::string::npos?Color{105,130,120,255}:g.color.find("string")!=std::string::npos?Color{38,150,100,255}:blue;
        // An opaque local backdrop keeps glyph compositing independent of all
        // preceding text commands, avoiding quadratic work on article pages.
        auto background=(s.blocks[g.block].kind=="code"||s.blocks[g.block].kind=="table"||(g.flags&4))?panel:theme_rgb(style.colors[UI_THEME_BACKGROUND]);
        if(g.index>=low && g.index<high) background=theme_rgb(style.colors[UI_THEME_SELECTED]);
        fill(out,r,clip,background);
        font(g.flags); append_text(out,r,clip,c,g.dpi,g.text.c_str(),true,nullptr,false);
        if((g.flags&1)!=0) { ++r.left;++r.right;append_text(out,r,clip,c,g.dpi,g.text.c_str(),true,nullptr,false); }
        if(!g.href.empty()) fill(out,{r.left,r.bottom-3,r.right,r.bottom-2},clip,c);
    }
    font(0);
}
void paint(ui_node& node,Rect area,Rect clip,GalleryStyle style,unsigned dpi,std::vector<FillRectCommand>& out) {
    if(!node.document) node.document=std::make_shared<State>();
    auto& s=*node.document;
    const int width=area.right-area.left;
    if(s.width!=width||s.dpi!=dpi||s.format!=active_text_format()||s.font_revision!=text_resource_revision) layout(s,width,dpi);
    node.scroll_limit=std::max(0,s.height-(area.bottom-area.top));
    if(!s.pending_anchor.empty()) { if(s.anchors.contains(s.pending_anchor)) node.offset=s.anchors.at(s.pending_anchor); s.pending_anchor.clear(); }
    node.offset=std::clamp(node.offset,0.0,node.scroll_limit);
    const int offset=area.top-screen(node,{},0).top;
    paint_content(s,area,clip,style,dpi,out,offset);
    node.scrollbar={};node.scrollbar_thumb={};
    if(node.scroll_limit) {
        const int h=area.bottom-area.top,th=std::max(24,int(int64_t(h)*h/s.height));
        const int top=area.top+int(int64_t(h-th)*node.offset/node.scroll_limit);
        node.scrollbar={area.right-8,area.top,area.right,area.bottom}; node.scrollbar_thumb={area.right-8,top,area.right,top+th};
    }
}
void pointer(ui_node& node,int action,int x,int y) {
    if(!node.document) return;
    auto& s=*node.document;
    if(action==3) {s.selecting=false;return;}
    const Glyph* nearest=nullptr;
    auto distance=std::tuple{INT64_MAX,INT64_MAX,INT64_MAX};
    for(const auto& g:s.glyphs) {
        const auto r=screen(node,g.bounds,g.block);
        // Compare distance to the actual hit rectangles before their centers:
        // adjacent styled runs may have different line heights/baselines.
        const int64_t dy=std::max({int64_t(r.top)-y,int64_t(y)-r.bottom, int64_t(0)});
        const int64_t dx=std::max({int64_t(r.left)-x,int64_t(x)-r.right, int64_t(0)});
        const auto d=std::tuple{dy,dx,std::abs(int64_t(x)*2-r.left-r.right)};
        if(d<distance) {distance=d;nearest=&g;}
    }
    const size_t position=nearest?nearest->index+((x>screen(node,nearest->bounds,nearest->block).left+(nearest->bounds.right-nearest->bounds.left)/2)!=nearest->rtl?nearest->text.size():0):0;
    if(action==0) {s.first=s.last=position;s.selecting=true;s.down_x=x;s.down_y=y;}
    if(action==1 && s.selecting) s.last=position;
    if(action==2 && s.selecting) {
        s.last=position; s.selecting=false;
        if(std::abs(x-s.down_x)+std::abs(y-s.down_y)<5) {
            for(const auto& box:s.boxes) {
                auto r=screen(node,box.bounds,box.block);
                if(s.blocks[box.block].kind=="code" && y>=r.top&&y<r.top+int(28*s.dpi/96)) {
                    s.first=s.plain.size();s.last=0;
                    for(const auto& g:s.glyphs) if(g.block==box.block){s.first=std::min(s.first,g.index);s.last=std::max(s.last,g.index+g.text.size());}
                    if(s.first>s.last)s.first=s.last=0;
                    s.event=UI_DOCUMENT_COPY;s.event_value=s.blocks[box.block].raw;return;
                }
            }
            if(nearest&&!nearest->href.empty()&&inside(screen(node,nearest->bounds,nearest->block),x,y)) {s.event=UI_DOCUMENT_LINK;s.event_value=nearest->href;}
        }
    }
}
bool horizontal(ui_node& node,int x,int y,int delta) {
    if(!node.document) return false;
    auto& s=*node.document;
    for(const auto& b:s.boxes) {
        if(s.blocks[b.block].kind!="code"&&s.blocks[b.block].kind!="table") continue;
        auto r=screen(node,b.bounds,b.block);
        if(y<r.top||y>=r.bottom||x<node.bounds.left||x>=node.bounds.right) continue;
        const int limit=std::max(0,b.bounds.right-s.width+24);
        s.horizontal[b.block]=std::clamp(s.horizontal[b.block]+delta,0,limit);return true;
    }
    return false;
}
std::string selected(const State& s) {return hosted_text::encode(std::wstring_view(s.plain).substr(std::min(s.first,s.last),std::max(s.first,s.last)-std::min(s.first,s.last)));}
}

// A page holds a vertical slice of a print-only layout. Never retain the app,
// the viewer, its scroll/selection state or a bitmap for every page.
struct ui_document_pages {
    std::thread::id owner=std::this_thread::get_id();
    document::State content;
    uint32_t width=0,height=0;
    layout::Rect body{};
    std::vector<std::pair<int,int>> ranges;

    void paginate(document::Paper& paper) {
        auto& rows=paper.rows;
        for(const auto& box:content.boxes) {
            const auto& block=content.blocks[box.block];
            if(block.kind=="image" || block.kind=="rule")
                rows.emplace_back(box.bounds.top,box.bounds.bottom);
        }
        for(const auto& glyph:content.glyphs) {
            const auto& r=glyph.bounds;
            if(!rows.empty() && rows.back().first==r.top) rows.back().second=std::max(rows.back().second,r.bottom);
            else rows.emplace_back(r.top,r.bottom);
        }
        std::sort(rows.begin(),rows.end());
        int start=0;
        for(auto [top,bottom]:rows) {
            if(bottom-top>paper.height) throw std::range_error("Row taller than paper");
            if(bottom-start>paper.height) {
                ranges.emplace_back(start,std::min(start+paper.height,top));
                start=top;
            }
        }
        ranges.emplace_back(start,start+paper.height);
    }
};

ui_result ui_document_paginate(ui_node* node,const ui_document_page_settings* settings,ui_document_pages** pages) {
    if(!pages) return UI_ERROR_INVALID_ARGUMENT;
    *pages=nullptr;
    if(!node || node->kind!=UI_DOCUMENT_VIEW || !settings || settings->struct_size<sizeof(*settings))
        return UI_ERROR_INVALID_ARGUMENT;
    if(settings->version!=1) return UI_ERROR_VERSION_MISMATCH;
    if(auto status=binding_app_check(node->owner);status!=UI_OK) return status;
    if(!node->document) return UI_ERROR_INVALID_STATE;
    const auto& p=*settings;
    if(p.dpi<96 || p.dpi>600 || !resource_limits::dimensions(p.width,p.height) ||
       uint64_t(p.margin_left)+p.margin_right+32>p.width ||
       uint64_t(p.margin_top)+p.margin_bottom+32>p.height) return UI_ERROR_INVALID_ARGUMENT;
    const auto px=[&](uint32_t dips){return int((dips*p.dpi+48)/96);};
    const int width=px(p.width),height=px(p.height);
    if(!resource_limits::dimensions(width,height)) return UI_ERROR_INVALID_ARGUMENT;
    try {
        auto snapshot=std::make_unique<ui_document_pages>();
        snapshot->width=width;
        snapshot->height=height;
        const layout::Rect body{px(p.margin_left),px(p.margin_top),width-px(p.margin_right),height-px(p.margin_bottom)};
        snapshot->body=body;
        snapshot->content.blocks=node->document->blocks;
        auto format=text_format::effective(*node);
        format.foreground_set=false;
        format.wrapping=UI_TEXT_WRAP;
        TextFormatScope scope(format);
        document::Paper paper{body.bottom-body.top,{}};
        document::layout(snapshot->content,body.right-body.left,p.dpi,&paper);
        snapshot->paginate(paper);
        *pages=snapshot.release();
        return UI_OK;
    } catch(const std::bad_alloc&) { document::font(0); return UI_ERROR_OUT_OF_MEMORY; }
      catch(...) { document::font(0); return UI_ERROR_INVALID_ARGUMENT; }
}

void ui_document_pages_destroy(ui_document_pages* pages) { delete pages; }

ui_result ui_document_pages_info(const ui_document_pages* pages,uint32_t* count,uint32_t* width,uint32_t* height) {
    if(!pages || !count || !width || !height) return UI_ERROR_INVALID_ARGUMENT;
    if(pages->owner!=std::this_thread::get_id()) return UI_ERROR_WRONG_THREAD;
    *count=uint32_t(pages->ranges.size());
    *width=pages->width;
    *height=pages->height;
    return UI_OK;
}

ui_result ui_document_pages_render(const ui_document_pages* pages,uint32_t index,uint8_t* rgba,size_t capacity) {
    if(!pages || !rgba) return UI_ERROR_INVALID_ARGUMENT;
    if(pages->owner!=std::this_thread::get_id()) return UI_ERROR_WRONG_THREAD;
    const auto bytes=size_t(pages->width)*pages->height*4;
    if(index>=pages->ranges.size() || capacity<bytes) return UI_ERROR_INVALID_ARGUMENT;
    const auto& s=pages->content;
#ifndef _WIN32
    if(s.font_revision!=text_resource_revision) return UI_ERROR_INVALID_STATE;
#endif
    try {
        TextFormatScope scope(s.format);
        auto style=builtin_palette(UI_BUILTIN_SUNFLECK_LITE,false,false);
        style.colors[UI_THEME_BACKGROUND]=0xffffff;
        auto clip=pages->body;
        const auto [start,end]=pages->ranges[index];
        clip.bottom=clip.top+(end-start);
        std::memset(rgba,255,bytes);
        std::vector<FillRectCommand> commands;
        document::paint_content(s,pages->body,clip,style,s.dpi,commands,start,rgba,pages->width);
        rasterize_over(rgba,pages->width,pages->height,commands);
        return UI_OK;
    } catch(const std::bad_alloc&) { document::font(0); return UI_ERROR_OUT_OF_MEMORY; }
      catch(...) { document::font(0); return UI_ERROR_PLATFORM; }
}
