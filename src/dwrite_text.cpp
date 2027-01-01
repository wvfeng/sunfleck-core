#include "dwrite_text.h"
#include "text_format.h"
#include "inline_text.h"
#include "text_pages.h"
#include "resource_limits.h"
#include "utf8_text.h"
#ifdef _WIN32
#define NOMINMAX
#include <dwrite_2.h>
#include "input/text_breaks.h"
#include <wrl/client.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <list>
#include <limits>
#include <stdexcept>

namespace windows_text {
namespace {
using Microsoft::WRL::ComPtr;
using Color = std::array<uint8_t,4>;
thread_local RasterStats raster_stats{};
thread_local size_t built_boundaries = 0;
thread_local size_t opened_break_iterators = 0;
thread_local LayoutStats layout_counts{};
void checked(HRESULT result) { if (FAILED(result)) throw std::runtime_error("DirectWrite operation failed"); }
IDWriteFactory2* factory() {
    thread_local ComPtr<IDWriteFactory2> value;
    if (!value) checked(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED,__uuidof(IDWriteFactory2),reinterpret_cast<IUnknown**>(value.GetAddressOf())));
    return value.Get();
}
DWRITE_GRID_FIT_MODE grid_fit(float em_pixels,const DWRITE_GLYPH_RUN_DESCRIPTION* description) {
    // Grid fitting can collapse short strokes in dense glyphs (e.g. YaHei UI
    // U+5BB9 at 14 px). Only change rasterization, keeping shaped advances.
    if (em_pixels<16 && description && description->string) {
        for (UINT32 i=0;i<description->stringLength;) {
            UChar32 codepoint;
            U16_NEXT(description->string,i,description->stringLength,codepoint);
            if (u_hasBinaryProperty(codepoint,UCHAR_IDEOGRAPHIC)) return DWRITE_GRID_FIT_MODE_DISABLED;
        }
    }
    return DWRITE_GRID_FIT_MODE_DEFAULT;
}
struct ColorEffect final : IUnknown {
    ULONG references=1;
    Color color;
    explicit ColorEffect(uint32_t value):color{uint8_t(value>>16),uint8_t(value>>8),uint8_t(value),uint8_t(value>>24)}{}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id,void** out) override {
        if (!out) return E_POINTER;
        *out=nullptr;
        if (id!=__uuidof(IUnknown)) return E_NOINTERFACE;
        *out=static_cast<IUnknown*>(this); AddRef(); return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++references; }
    ULONG STDMETHODCALLTYPE Release() override { const auto count=--references; if (!count) delete this; return count; }
};
struct EditorLine {
    size_t start,end;
    float bottom;
    std::vector<DWRITE_HIT_TEST_METRICS> runs;
};
struct Layout {
    std::wstring text;
    TextFormat font;
    std::vector<StyledRun> runs;
    unsigned dpi=96, flags=0;
    double width=0;
    bool single=false, editor=false;
    ComPtr<IDWriteTextLayout> object;
    DWRITE_TEXT_METRICS metrics{};
    std::vector<size_t> boundaries;
    std::vector<EditorLine> lines;
    size_t line_bytes=0;
    std::vector<uint8_t> mask;
    std::vector<Color> pixels;
    Color raster_color{};
    int mask_width=0,mask_height=0;
    double scroll_x=-1,scroll_y=-1;
};
Layout make(std::wstring_view text, unsigned dpi, unsigned flags, double width, bool single, bool editor) {
    layout_counts.max_units=std::max(layout_counts.max_units,text.size());
    layout_counts.total_units+=text.size();
    ++layout_counts.layouts;
    Layout result; result.text=text; result.dpi=dpi; result.flags=flags; result.width=width; result.single=single; result.editor=editor;
    result.font=active_text_format();
    result.runs.assign(current_text_runs.begin(),current_text_runs.end());
    const auto family=utf8_text::decode(result.font.family);
    ComPtr<IDWriteTextFormat> format;
    const auto* selected_family=flags&4 ? L"Consolas" : family.c_str();
    checked(factory()->CreateTextFormat(selected_family,collection_for(result.font.resources,selected_family),
        flags&1 ? DWRITE_FONT_WEIGHT_BOLD : DWRITE_FONT_WEIGHT(result.font.weight),
        flags&2 ? DWRITE_FONT_STYLE_ITALIC : DWRITE_FONT_STYLE(result.font.style),DWRITE_FONT_STRETCH(result.font.stretch),
        float(result.font.size*dpi/96.0),L"",&format));
    checked(format->SetWordWrapping(single || result.font.wrapping==UI_TEXT_NO_WRAP ? DWRITE_WORD_WRAPPING_NO_WRAP : DWRITE_WORD_WRAPPING_WRAP));
    const bool rtl=result.font.flow==UI_FLOW_RIGHT_TO_LEFT;
    checked(format->SetReadingDirection(rtl ? DWRITE_READING_DIRECTION_RIGHT_TO_LEFT : DWRITE_READING_DIRECTION_LEFT_TO_RIGHT));
    const auto alignment=result.font.alignment==UI_TEXT_ALIGN_CENTER ? DWRITE_TEXT_ALIGNMENT_CENTER :
        result.font.alignment==UI_TEXT_ALIGN_JUSTIFY ? DWRITE_TEXT_ALIGNMENT_JUSTIFIED :
        (result.font.alignment==UI_TEXT_ALIGN_RIGHT)!=rtl ? DWRITE_TEXT_ALIGNMENT_TRAILING : DWRITE_TEXT_ALIGNMENT_LEADING;
    // At FLT_MAX a centered/right-aligned origin loses all glyph-width
    // precision. Intrinsic measurement needs a physical zero origin, including RTL.
    checked(format->SetTextAlignment(std::isfinite(width) ? alignment :
        rtl ? DWRITE_TEXT_ALIGNMENT_TRAILING : DWRITE_TEXT_ALIGNMENT_LEADING));
    const auto trimming=result.font.trimming_set ? result.font.trimming : single ? UI_TEXT_TRIM_CHARACTER_ELLIPSIS : UI_TEXT_TRIM_NONE;
    if (trimming!=UI_TEXT_TRIM_NONE && !editor && std::isfinite(width)) {
        ComPtr<IDWriteInlineObject> ellipsis;
        checked(factory()->CreateEllipsisTrimmingSign(format.Get(),&ellipsis));
        const DWRITE_TRIMMING trim{trimming==UI_TEXT_TRIM_WORD_ELLIPSIS ? DWRITE_TRIMMING_GRANULARITY_WORD : DWRITE_TRIMMING_GRANULARITY_CHARACTER,0,0};
        checked(format->SetTrimming(&trim,ellipsis.Get()));
    }
    checked(factory()->CreateTextLayout(result.text.data(),UINT32(result.text.size()),format.Get(),
        float(std::min(std::max(0.0,width),double(std::numeric_limits<float>::max()))),std::numeric_limits<float>::max(),&result.object));
    const DWRITE_TEXT_RANGE range{0,UINT32(result.text.size())};
    checked(result.object->SetUnderline((result.font.decorations&UI_TEXT_UNDERLINE)!=0,range));
    checked(result.object->SetStrikethrough((result.font.decorations&UI_TEXT_STRIKETHROUGH)!=0,range));
    ComPtr<IDWriteFontCollection> system_fonts;
    for (const auto& run:result.runs) {
        if (run.start>=result.text.size()) continue;
        const DWRITE_TEXT_RANGE part{run.start,std::min(run.length,UINT32(result.text.size()-run.start))};
        const auto& f=run.format;
        const auto family=utf8_text::decode(f.family);
        auto* collection=collection_for(f.resources,family.c_str());
        if (!collection) {
            if (!system_fonts) checked(factory()->GetSystemFontCollection(&system_fonts));
            collection=system_fonts.Get();
        }
        checked(result.object->SetFontCollection(collection,part));
        checked(result.object->SetFontFamilyName(family.c_str(),part));
        checked(result.object->SetFontSize(float(f.size*dpi/96.0),part));
        checked(result.object->SetFontWeight(DWRITE_FONT_WEIGHT(f.weight),part));
        checked(result.object->SetFontStyle(DWRITE_FONT_STYLE(f.style),part));
        checked(result.object->SetFontStretch(DWRITE_FONT_STRETCH(f.stretch),part));
        checked(result.object->SetUnderline((f.decorations&UI_TEXT_UNDERLINE)!=0,part));
        checked(result.object->SetStrikethrough((f.decorations&UI_TEXT_STRIKETHROUGH)!=0,part));
        if (f.foreground_set) {
            ComPtr<ColorEffect> effect; effect.Attach(new ColorEffect(f.foreground));
            checked(result.object->SetDrawingEffect(effect.Get(),part));
        }
    }
    if (result.font.line_height>0) {
        UINT32 line_count=0;
        result.object->GetLineMetrics(nullptr,0,&line_count);
        std::vector<DWRITE_LINE_METRICS> lines(line_count);
        if (line_count) checked(result.object->GetLineMetrics(lines.data(),line_count,&line_count));
        const float height=float(result.font.line_height*dpi/96.0);
        const float baseline=line_count ? lines[0].baseline+(height-lines[0].height)/2 : height*.8f;
        checked(result.object->SetLineSpacing(DWRITE_LINE_SPACING_METHOD_UNIFORM,height,std::max(0.f,baseline)));
    }
    checked(result.object->GetMetrics(&result.metrics));
    return result;
}
// Only remove stops reported by shaping. For all-ASCII and basic/Extension A
// Han text, CR + LF is the only pair without a grapheme boundary. Check the
// entire string: even a single combining mark can affect its preceding base.
void keep_grapheme_boundaries(std::wstring_view text,std::vector<size_t>& positions) {
    if (std::all_of(text.begin(),text.end(),[](wchar_t c) {
        return c<=0x7f || (c>=0x3400 && c<=0x4dbf) || (c>=0x4e00 && c<=0x9fff);
    })) {
        std::erase_if(positions,[&](size_t i) {
            return i>0 && i<text.size() && text[i-1]==L'\r' && text[i]==L'\n';
        });
        return;
    }
    UErrorCode error=U_ZERO_ERROR;
    auto* breaks=ubrk_open(UBRK_CHARACTER,"",reinterpret_cast<const UChar*>(text.data()),int32_t(text.size()),&error);
    if (U_FAILURE(error) || !breaks) throw std::runtime_error("Windows ICU character segmentation failed");
    struct CloseBreaks { UBreakIterator* value; ~CloseBreaks() { ubrk_close(value); } } close{breaks};
    ++opened_break_iterators;
    std::erase_if(positions,[&](size_t boundary){return !ubrk_isBoundary(breaks,int32_t(boundary));});
}
// Measuring pages needs the editor's wrapping and trimming rules, but not
// the shaping and grapheme boundaries for every offscreen character.
const std::vector<size_t>& boundaries(Layout& result) {
    if (!result.boundaries.empty()) return result.boundaries;
    // A blank editor has one insertion point and no clusters to segment.
    // In particular, showing a placeholder need not open the ICU break iterator.
    if (result.text.empty()) {
        result.boundaries.push_back(0);
        return result.boundaries;
    }
    UINT32 count=0; result.object->GetClusterMetrics(nullptr,0,&count);
    std::vector<DWRITE_CLUSTER_METRICS> metrics(count);
    if (count) checked(result.object->GetClusterMetrics(metrics.data(),count,&count));
    std::vector<size_t> positions{0};
    positions.reserve(size_t(count)+1);
    size_t position=0;
    for (const auto& cluster : metrics) { position+=cluster.length; positions.push_back(position); }
    // Shaping clusters and user-perceived characters are different boundaries.
    // A fallback run can split a combining sequence; never expose that split to editing.
    keep_grapheme_boundaries(result.text,positions);
    ++built_boundaries;
    result.boundaries=std::move(positions);
    return result.boundaries;
}
thread_local std::list<Layout> layouts;
Layout& cached(std::wstring_view text,unsigned dpi,unsigned flags,double width,bool single,bool editor) {
    auto found=std::find_if(layouts.begin(),layouts.end(),[&](const auto& l) {
        return l.font==active_text_format() && std::equal(l.runs.begin(),l.runs.end(),current_text_runs.begin(),current_text_runs.end()) && l.text==text && l.dpi==dpi && l.flags==flags && l.width==width && l.single==single && l.editor==editor;
    });
    if (found==layouts.end()) layouts.push_front(make(text,dpi,flags,width,single,editor));
    else layouts.splice(layouts.begin(),layouts,found);
    size_t bytes=0;
    for (auto it=layouts.begin();it!=layouts.end();) {
        bytes+=it->mask.size()+it->pixels.size()*sizeof(Color)+it->text.size()*sizeof(wchar_t)
            +it->boundaries.size()*sizeof(size_t)+it->runs.size()*sizeof(StyledRun)+it->line_bytes;
        if (it!=layouts.begin() && bytes>8*1024*1024) it=layouts.erase(it); else ++it;
    }
    if (layouts.size()>64) layouts.pop_back();
    return layouts.front();
}
struct Hit { float x=0,y=0; DWRITE_HIT_TEST_METRICS metrics{}; };
Hit hit(Layout& layout,size_t position,bool trailing=false) {
    Hit result;
    const bool end=position>=layout.text.size() && !layout.text.empty();
    position=std::min(position,layout.text.size());
    // A hard break owns no trailing caret on the preceding line. Soft
    // wrapping and bidi boundaries still have two distinct visual edges.
    const bool after_break=position && (layout.text[position-1]==L'\n' || layout.text[position-1]==L'\r');
    if ((trailing || end) && position && !after_break) {
        // A grapheme can span several fallback shaping clusters (e.g. ZWJ
        // emoji). Its trailing edge belongs to the final shaping cluster.
        --position;
        trailing=true;
    } else trailing=false;
    checked(layout.object->HitTestTextPosition(UINT32(position),trailing,&result.x,&result.y,&result.metrics));
    return result;
}
EditorExtent extent_of(Layout& layout) {
    const auto& m=layout.metrics;
    EditorExtent extent{m.left,m.left+m.widthIncludingTrailingWhitespace,m.height};
    // DirectWrite can accumulate different float rounding errors for the
    // layout width and the cluster edges of a long line. Manual scrolling
    // must reach both edges even when the caret is in the middle.
    if (m.lineCount==1 && layout.text.size()>TextPages::page_size) {
        const auto start=hit(layout,0).x, end=hit(layout,layout.text.size()).x;
        const auto left=std::min(start,end), right=std::max(start,end);
        if (m.maxBidiReorderingDepth==1) return {left,right,m.height};
        extent.left=std::min(extent.left,double(left));
        extent.right=std::max(extent.right,double(right));
    }
    return extent;
}
using Interval=std::pair<size_t,size_t>;
using Intervals=std::vector<Interval>;

std::vector<DWRITE_HIT_TEST_METRICS> hit_range(Layout& layout,size_t first,size_t last,float x,float y) {
    UINT32 count=0;
    layout.object->HitTestTextRange(UINT32(first),UINT32(last-first),x,y,nullptr,0,&count);
    std::vector<DWRITE_HIT_TEST_METRICS> metrics(count);
    if (count) checked(layout.object->HitTestTextRange(UINT32(first),UINT32(last-first),x,y,metrics.data(),count,&count));
    return metrics;
}
// A visual line can contain several disjoint logical intervals. In particular,
// just taking the offsets under the left and right clip edges loses RTL runs.
void collect_line(Layout& layout,EditorLine& line,double left,double right,Intervals& ranges) {
    if (line.end-line.start<=TextPages::page_size) {
        ranges.emplace_back(line.start,line.end);
        return;
    }
    if (line.runs.empty()) {
        line.runs=hit_range(layout,line.start,line.end,0,0);
        std::sort(line.runs.begin(),line.runs.end(),[](const auto& a,const auto& b){return a.left<b.left;});
        layout.line_bytes+=line.runs.size()*sizeof(DWRITE_HIT_TEST_METRICS);
    }
    // Retain Home/End even when a single line spans many viewports.
    ranges.emplace_back(line.start,line.start);
    ranges.emplace_back(line.end,line.end);
    auto it=std::lower_bound(line.runs.begin(),line.runs.end(),left,[](const auto& run,double x){return run.left<x;});
    if (it!=line.runs.begin()) --it;
    for (;it!=line.runs.end() && it->left<right;++it) {
        if (it->left+it->width<left) continue;
        const auto at=[&](double x) {
            DWRITE_HIT_TEST_METRICS part{};
            BOOL trailing,inside;
            checked(layout.object->HitTestPoint(float(x),it->top+it->height*.5f,&trailing,&inside,&part));
            return std::clamp(part.textPosition,it->textPosition,it->textPosition+it->length);
        };
        auto first=it->textPosition,last=first+it->length;
        const bool rtl=(it->bidiLevel&1)!=0;
        if (it->left<left) (rtl?last:first)=at(left);
        if (it->left+it->width>right) (rtl?first:last)=at(right);
        ranges.emplace_back(first,last);
    }
}
Intervals editor_ranges(Layout& layout,const Hit& caret,const layout::Box* viewport,const HostedEditor* hosted) {
    if (layout.lines.empty()) {
        UINT32 count=layout.metrics.lineCount;
        std::vector<DWRITE_LINE_METRICS> metrics(count);
        checked(layout.object->GetLineMetrics(metrics.data(),count,&count));
        size_t start=0;
        float bottom=0;
        layout.lines.reserve(count);
        for (const auto& line:metrics) {
            bottom+=line.height;
            layout.lines.push_back({start,start+line.length,bottom,{}});
            start+=line.length;
        }
        layout.line_bytes=layout.lines.size()*sizeof(EditorLine);
    }
    Intervals ranges;
    const auto collect=[&](layout::Box region) {
        // Include one line above and below for keyboard navigation.
        auto it=std::upper_bound(layout.lines.begin(),layout.lines.end(),region.top,
                                 [](double y,const auto& line){return y<line.bottom;});
        if (it!=layout.lines.begin()) --it;
        for (;it!=layout.lines.end();++it) {
            collect_line(layout,*it,region.left-2,region.right+2,ranges);
            if (it->bottom>=region.bottom) {
                if (++it!=layout.lines.end()) collect_line(layout,*it,region.left-2,region.right+2,ranges);
                break;
            }
        }
    };
    if (viewport) collect(*viewport);
    if (!viewport || caret.x<viewport->left || caret.x>=viewport->right ||
        caret.y<viewport->top || caret.y>=viewport->bottom) {
        collect({caret.x-1,caret.y,caret.x+1,caret.y+caret.metrics.height*.5});
    }
    if (hosted) {
        ranges.emplace_back(hosted->first,hosted->first);
        ranges.emplace_back(hosted->last,hosted->last);
    }
    // Expand to grapheme boundaries and retain one neighbouring cluster on
    // either side. Coalesce before both selection and hit testing.
    const auto& edges=boundaries(layout);
    std::sort(ranges.begin(),ranges.end());
    size_t count=0;
    for (auto [first,last]:ranges) {
        const auto a=std::lower_bound(edges.begin(),edges.end(),first);
        const auto b=std::upper_bound(a,edges.end(),last);
        first=a==edges.begin()?0:a[-1];
        last=b==edges.end()?edges.back():*b;
        if (count && first<=ranges[count-1].second) ranges[count-1].second=std::max(last,ranges[count-1].second);
        else ranges[count++]={first,last};
    }
    ranges.resize(count);
    return ranges;
}
void append_stops(Layout& layout,std::vector<TextStop>& stops,double x,double y,size_t base,std::span<const Interval> ranges) {
    const auto& edges=boundaries(layout);
    for (const auto [first,last]:ranges) {
        auto it=std::lower_bound(edges.begin(),edges.end(),first);
        for (;it!=edges.end() && *it<=last;++it) {
            const auto add=[&](bool trailing) {
                const auto stop=hit(layout,*it,trailing);
                stops.push_back({int(std::lround(x+stop.x)),int(std::lround(y+stop.y)),base+*it,trailing,
                                 (stop.metrics.bidiLevel&1)!=0});
            };
            add(false);
            if (*it) add(true);
        }
    }
}
void fill(std::vector<FillRectCommand>& out,layout::Rect r,layout::Rect clip,Color color) {
    r={std::max(r.left,clip.left),std::max(r.top,clip.top),std::min(r.right,clip.right),std::min(r.bottom,clip.bottom)};
    if (r.right>r.left && r.bottom>r.top) out.push_back({r.left,r.top,r.right,r.bottom,color});
}
class Renderer final : public IDWriteTextRenderer {
    ULONG references=1;
    int width,height;
    std::vector<uint8_t>& mask;
    std::vector<Color>& colors;
    Color fallback;
    Color ink(IUnknown* effect) const { return effect ? static_cast<ColorEffect*>(effect)->color : fallback; }
    void pixel(size_t index,unsigned coverage,Color color) {
        auto& destination=mask[index];
        destination=uint8_t(coverage+(unsigned(destination)*(255-coverage)+127)/255);
        if (colors.empty()) return;
        const unsigned alpha=(coverage*color[3]+127)/255;
        auto& old=colors[index];
        const unsigned retained=(unsigned(old[3])*(255-alpha)+127)/255;
        const unsigned total=alpha+retained;
        if (total) for (unsigned c=0;c<3;++c) old[c]=uint8_t((unsigned(color[c])*alpha+unsigned(old[c])*retained+total/2)/total);
        old[3]=uint8_t(total);
    }
    void rectangle(float x,float y,float w,float h,IUnknown* effect) {
        for (int row=std::max(0,int(std::floor(y)));row<std::min(height,int(std::ceil(y+h)));++row)
            for (int col=std::max(0,int(std::floor(x)));col<std::min(width,int(std::ceil(x+w)));++col) pixel(size_t(row)*width+col,255,ink(effect));
    }
public:
    Renderer(int w,int h,std::vector<uint8_t>& pixels,std::vector<Color>& canvas,Color color):width(w),height(h),mask(pixels),colors(canvas),fallback(color){}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id,void** object) override {
        if (!object) return E_POINTER;
        *object=nullptr;
        if (id==__uuidof(IUnknown) || id==__uuidof(IDWritePixelSnapping) || id==__uuidof(IDWriteTextRenderer)) { *object=static_cast<IDWriteTextRenderer*>(this); AddRef(); return S_OK; }
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++references; }
    ULONG STDMETHODCALLTYPE Release() override { return --references; }
    HRESULT STDMETHODCALLTYPE IsPixelSnappingDisabled(void*,BOOL* disabled) override { *disabled=TRUE; return S_OK; }
    HRESULT STDMETHODCALLTYPE GetCurrentTransform(void*,DWRITE_MATRIX* transform) override { *transform={1,0,0,1,0,0}; return S_OK; }
    HRESULT STDMETHODCALLTYPE GetPixelsPerDip(void*,FLOAT* scale) override { *scale=1; return S_OK; }
    HRESULT STDMETHODCALLTYPE DrawGlyphRun(void*,FLOAT x,FLOAT y,DWRITE_MEASURING_MODE mode,const DWRITE_GLYPH_RUN* run,const DWRITE_GLYPH_RUN_DESCRIPTION* description,IUnknown* effect) override {
        try {
            ComPtr<IDWriteGlyphRunAnalysis> analysis;
            checked(factory()->CreateGlyphRunAnalysis(run,nullptr,DWRITE_RENDERING_MODE_NATURAL_SYMMETRIC,mode,
                grid_fit(run->fontEmSize,description),DWRITE_TEXT_ANTIALIAS_MODE_CLEARTYPE,x,y,&analysis));
            RECT r{}; checked(analysis->GetAlphaTextureBounds(DWRITE_TEXTURE_CLEARTYPE_3x1,&r));
            r.left=std::max(0L,r.left); r.top=std::max(0L,r.top); r.right=std::min(LONG(width),r.right); r.bottom=std::min(LONG(height),r.bottom);
            if (r.right<=r.left || r.bottom<=r.top) return S_OK;
            std::vector<uint8_t> pixels(size_t(r.right-r.left)*(r.bottom-r.top)*3);
            raster_stats.alpha_bytes=std::max(raster_stats.alpha_bytes,pixels.size());
            checked(analysis->CreateAlphaTexture(DWRITE_TEXTURE_CLEARTYPE_3x1,&r,pixels.data(),UINT32(pixels.size())));
            size_t i=0;
            for (int row=r.top;row<r.bottom;++row) for (int col=r.left;col<r.right;++col,i+=3) {
                const unsigned alpha=(unsigned(pixels[i])+pixels[i+1]+pixels[i+2]+1)/3;
                pixel(size_t(row)*width+col,alpha,ink(effect));
            }
            return S_OK;
        } catch(const std::bad_alloc&) { return E_OUTOFMEMORY; } catch(...) { return E_FAIL; }
    }
    HRESULT STDMETHODCALLTYPE DrawUnderline(void*,FLOAT x,FLOAT y,const DWRITE_UNDERLINE* line,IUnknown* effect) override { rectangle(x,y+line->offset,line->width,line->thickness,effect); return S_OK; }
    HRESULT STDMETHODCALLTYPE DrawStrikethrough(void*,FLOAT x,FLOAT y,const DWRITE_STRIKETHROUGH* line,IUnknown* effect) override { rectangle(x,y+line->offset,line->width,line->thickness,effect); return S_OK; }
    HRESULT STDMETHODCALLTYPE DrawInlineObject(void* context,FLOAT x,FLOAT y,IDWriteInlineObject* object,BOOL sideways,BOOL rtl,IUnknown* effect) override { return object->Draw(context,this,x,y,sideways,rtl,effect); }
};
}
void discard_font_layouts(const FontResources& resources) {
    if (resources) std::erase_if(layouts,[&](const auto& layout){return layout.font.resources==resources;});
}
int width(std::wstring_view text,unsigned dpi,unsigned flags) {
    return int(std::ceil(cached(text,dpi,flags,std::numeric_limits<double>::infinity(),true,false).metrics.widthIncludingTrailingWhitespace));
}
int line_height(unsigned dpi,unsigned flags) {
    InlineTextScope plain({});
    return int(std::ceil(cached(L"M",dpi,flags,std::numeric_limits<double>::infinity(),true,false).metrics.height));
}
int height(std::wstring_view text,unsigned dpi,int width,unsigned flags) {
    return int(std::ceil(cached(text,dpi,flags,std::max(1,width),false,false).metrics.height));
}
std::vector<int> line_ends(std::wstring_view text,unsigned dpi,int width) {
    auto& layout=cached(text,dpi,0,std::max(1,width),false,false);
    UINT32 count=layout.metrics.lineCount;
    if (!count) return {};
    std::vector<DWRITE_LINE_METRICS> lines(count);
    checked(layout.object->GetLineMetrics(lines.data(),count,&count));
    std::vector<int> result;
    result.reserve(count);
    double y=0;
    for (const auto& line:lines) {
        y+=line.height;
        result.push_back(int(std::lround(y)));
    }
    result.back()=int(std::ceil(layout.metrics.height));
    return result;
}
size_t last_line_start(std::wstring_view text,unsigned dpi,double width) {
    auto& layout=cached(text,dpi,0,width,false,false);
    if (layout.metrics.lineCount < 2) return 0;
    UINT32 count=layout.metrics.lineCount;
    std::vector<DWRITE_LINE_METRICS> lines(count);
    checked(layout.object->GetLineMetrics(lines.data(),count,&count));
    return text.size()-lines.back().length;
}
double measure_width(std::wstring_view text,unsigned dpi) {
    return cached(text,dpi,0,std::numeric_limits<double>::infinity(),true,false).metrics.widthIncludingTrailingWhitespace;
}
double measure_height(std::wstring_view text,unsigned dpi,double width) {
    return cached(text,dpi,0,std::max(0.0,width),false,false).metrics.height;
}
double measure_line_height(unsigned dpi) {
    InlineTextScope plain({});
    return cached(L"M",dpi,0,std::numeric_limits<double>::infinity(),true,false).metrics.height;
}
std::vector<Fragment> fragments(std::wstring_view text,unsigned dpi,int width) {
    auto& layout=cached(text,dpi,0,std::max(1,width),false,true);
    const auto& stops=boundaries(layout);
    std::vector<Fragment> result;
    for (size_t i=1;i<stops.size();++i) {
        const auto start=UINT32(stops[i-1]),length=UINT32(stops[i]-start);
        for (const auto& hit:hit_range(layout,start,start+length,0,0))
            result.push_back({{int(std::floor(hit.left)),int(std::floor(hit.top)),int(std::ceil(hit.left+hit.width)),int(std::ceil(hit.top+hit.height))},start,length,(hit.bidiLevel&1)!=0});
    }
    return result;
}
std::vector<size_t> clusters(std::wstring_view text) {
    if (text.empty()) return {0};
    return boundaries(cached(text,96,0,std::numeric_limits<double>::infinity(),true,true));
}
// The final line of a bounded probe may be incomplete. Its start is a
// DirectWrite wrap opportunity, including emergency wraps inside long words.
EditorPage wrapped_page(std::wstring_view probe,unsigned dpi,double width) {
    auto& layout=cached(probe,dpi,0,width,false,true);
    UINT32 count=layout.metrics.lineCount;
    if (count<2) return {};
    std::vector<DWRITE_LINE_METRICS> lines(count);
    checked(layout.object->GetLineMetrics(lines.data(),count,&count));
    auto extent=extent_of(layout);
    extent.height=0;
    size_t length=0;
    for (size_t i=0;i+1<count;++i) {
        extent.height+=lines[i].height;
        length+=lines[i].length;
    }
    // A fallback font can split one extended grapheme across glyph runs.
    // Never promote such an internal position to an editing boundary.
    while (length && text_breaks::before(probe,length)!=length) {
        const auto& line=lines[count-2];
        length-=line.length;
        extent.height-=line.height;
        --count;
    }
    return {length,extent};
}
size_t fit_tile(std::wstring_view text,unsigned dpi,double width,double available) {
    auto& layout=cached(text,dpi,0,width,false,true);
    UINT32 count=0;
    layout.object->GetClusterMetrics(nullptr,0,&count);
    std::vector<DWRITE_CLUSTER_METRICS> clusters(count);
    checked(layout.object->GetClusterMetrics(clusters.data(),count,&count));
    size_t pos=0,word=0;
    for (const auto& cluster:clusters) {
        if (cluster.width>available && (pos || available<width) && !cluster.isWhitespace) return word ? word : pos;
        pos+=cluster.length;
        available-=cluster.width;
        if (cluster.canWrapLineAfter) word=pos;
    }
    return pos;
}
TileMetrics tile_metrics(std::wstring_view text,unsigned dpi,double width) {
    auto& layout=cached(text,dpi,0,width,false,true);
    UINT32 count=layout.metrics.lineCount;
    std::vector<DWRITE_LINE_METRICS> lines(count);
    checked(layout.object->GetLineMetrics(lines.data(),count,&count));
    const auto& m=layout.metrics;
    // In RTL, trailing spaces extend to the left of the aligned ink.
    const double left=m.left-(layout.font.flow==UI_FLOW_RIGHT_TO_LEFT ? m.widthIncludingTrailingWhitespace-m.width : 0);
    return {m.widthIncludingTrailingWhitespace,m.height,lines.front().baseline,left};
}
EditorExtent editor_extent(std::wstring_view text,unsigned dpi,double width) {
    return extent_of(cached(text,dpi,0,width,false,true));
}
EditorCaret editor_caret(std::wstring_view text,unsigned dpi,double width,size_t index,bool trailing) {
    const auto caret=hit(cached(text,dpi,0,width,false,true),index,trailing);
    return {caret.x,caret.y,caret.metrics.height};
}
void append_caret_stops(std::vector<TextStop>& stops,std::wstring_view text,unsigned dpi,layout::Box paragraph,
                        size_t index,size_t base,bool trailing) {
    auto& layout=cached(text,dpi,0,paragraph.right-paragraph.left,false,true);
    const Interval all{0,text.size()};
    if (text.size()<=TextPages::page_size) append_stops(layout,stops,paragraph.left,paragraph.top,base,{&all,1});
    else append_stops(layout,stops,paragraph.left,paragraph.top,base,editor_ranges(layout,hit(layout,index,trailing),nullptr,nullptr));
}
void reveal_editor(HostedEditor& view,layout::Rect bounds,layout::Box paragraph,EditorExtent extent,EditorCaret caret) {
    const double width=double(bounds.right)-bounds.left,height=double(bounds.bottom)-bounds.top;
    auto& sx=view.scroll_x;
    auto& sy=view.scroll_y;
    if (view.reveal) {
        if (caret.x<sx) sx=int(std::floor(caret.x));
        if (caret.x>=sx+width) sx=int(std::ceil(caret.x)-width+1);
        if (caret.y<sy) sy=int(std::floor(caret.y));
        if (caret.y+caret.height>sy+height) sy=int(std::ceil(caret.y+caret.height)-height);
    }
    // NoWrap multiline editors also need horizontal reveal. Alignment may
    // place overflowing text to the left, so retain the layout's origin.
    const auto left=std::min(extent.left,caret.x), right=std::max(extent.right,caret.x);
    sx=std::clamp(sx,int(std::min(0.,std::floor(left))),int(std::max(0.,std::ceil(right)-width+1)));
    sy=std::clamp(sy,0,int(std::max(0.,std::ceil(extent.height)-height)));
    view.reveal=false;
    view.caret_x=int(std::lround(paragraph.left+caret.x-sx));
    view.caret_y=int(std::lround(paragraph.top+caret.y-sy));
}
void reset_layout_stats() { layout_counts={}; }
LayoutStats layout_stats() { return layout_counts; }
RasterStats last_raster() { return raster_stats; }
size_t boundary_builds() { return built_boundaries; }
size_t break_iterator_opens() { return opened_break_iterators; }
void append(std::vector<FillRectCommand>& commands,layout::Rect bounds,layout::Rect clip,Color color,
    unsigned dpi,const wchar_t* text,bool single,EditorGeometry* editor,unsigned flags,const layout::Box* paragraph_bounds,
    bool viewport_editor,bool page_editor) {
    raster_stats={};
    if (editor) editor->stops.clear();
    clip={std::max(bounds.left,clip.left),std::max(bounds.top,clip.top),std::min(bounds.right,clip.right),std::min(bounds.bottom,clip.bottom)};
    if (clip.right<=clip.left || clip.bottom<=clip.top || (!*text && !editor)) return;
    const uint64_t area=uint64_t(int64_t(clip.right)-clip.left)*uint64_t(int64_t(clip.bottom)-clip.top);
    if (area>resource_limits::pixels) {
        const auto dimensions=[](layout::Rect r) {
            return std::to_string(int64_t(r.right)-r.left)+"x"+std::to_string(int64_t(r.bottom)-r.top)+
                " at ("+std::to_string(r.left)+","+std::to_string(r.top)+")";
        };
        const std::string message=std::string("DirectWrite surface limit: ")+(viewport_editor?"TextBox":"text")+
            " bounds="+dimensions(bounds)+" visible="+dimensions(clip)+" limit="+std::to_string(resource_limits::pixels)+" pixels";
        std::fprintf(stderr,"Sunfleck: %s\n",message.c_str());
        throw std::range_error(message);
    }
    const int width=clip.right-clip.left,height=clip.bottom-clip.top;
    const layout::Box paragraph=paragraph_bounds?*paragraph_bounds:layout::Box(bounds);
    auto& layout=cached(text,dpi,flags,paragraph.right-paragraph.left,single,editor!=nullptr);
    auto* hosted=editor?editor->hosted:nullptr;
    const auto caret=editor?hit(layout,editor->index,editor->trailing):Hit{};
    // The editor owns the entire control viewport. Its parent clip only
    // restricts painting. Paged editors already applied their scroll once.
    double origin_x=paragraph.left,origin_y=paragraph.top;
    if (editor && !page_editor && (!paragraph_bounds || viewport_editor)) {
        if (hosted) {
            reveal_editor(*hosted,bounds,paragraph,extent_of(layout),{caret.x,caret.y,caret.metrics.height});
            origin_x-=hosted->scroll_x;
            origin_y-=hosted->scroll_y;
        } else {
            if (single) origin_x-=std::max(0.,double(std::ceil(caret.x))+bounds.left-bounds.right+1);
            origin_y-=std::max(0.,double(std::ceil(caret.y+caret.metrics.height))+bounds.top-bounds.bottom);
        }
    }
    const double raster_x=clip.left-origin_x,raster_y=clip.top-origin_y;
    const Interval all{0,layout.text.size()};
    Intervals visible;
    std::span<const Interval> intervals{&all,1};
    const auto draw_caret=[&] {
        if (!editor || !editor->show) return;
        const int x=int(std::lround(origin_x+caret.x)),y=int(std::lround(origin_y+caret.y));
        fill(commands,{x,y,x+std::max(1,int(dpi/96)),y+int(std::ceil(caret.metrics.height))},clip,color);
    };
    if (editor) {
        if (viewport_editor && layout.text.size()>TextPages::page_size) {
            const layout::Box viewport{raster_x,raster_y,raster_x+width,raster_y+height};
            visible=editor_ranges(layout,caret,&viewport,hosted);
            intervals=visible;
        }
        append_stops(layout,editor->stops,origin_x,origin_y,0,intervals);
        // Keep DirectWrite's aligned caret and reveal geometry, but skip
        // allocating and scanning a viewport-sized mask without any glyphs.
        if (layout.text.empty()) {
            draw_caret();
            return;
        }
    }
    const auto ranges=[&](size_t first,size_t last) {
        std::vector<layout::Rect> output;
        for (const auto [start,end]:intervals) {
            const auto a=std::max(first,start),b=std::min(last,end);
            if (a>=b) continue;
            for (const auto& m:hit_range(layout,a,b,float(origin_x),float(origin_y))) {
                if (m.left>=clip.right || m.top>=clip.bottom || m.left+m.width<=clip.left || m.top+m.height<=clip.top) continue;
                output.push_back({int(std::floor(m.left)),int(std::floor(m.top)),int(std::ceil(m.left+m.width)),int(std::ceil(m.top+m.height))});
            }
        }
        return output;
    };
    std::vector<layout::Rect> selection;
    if (hosted) {
        selection=ranges(hosted->first,hosted->last);
        for (auto r:selection) fill(commands,r,clip,editor->selection);
    }
    if (layout.mask_width!=width || layout.mask_height!=height || layout.scroll_x!=raster_x || layout.scroll_y!=raster_y || (!layout.runs.empty() && layout.raster_color!=color)) {
        std::vector<uint8_t> mask(size_t(width)*height);
        std::vector<Color> pixels(layout.runs.empty()?0:size_t(width)*height);
        Renderer renderer(width,height,mask,pixels,color);
        checked(layout.object->Draw(nullptr,&renderer,float(-raster_x),float(-raster_y)));
        layout.mask=std::move(mask); layout.mask_width=width; layout.mask_height=height; layout.scroll_x=raster_x; layout.scroll_y=raster_y;
        layout.pixels=std::move(pixels); layout.raster_color=color;
    }
    raster_stats.mask_bytes=layout.mask.size();
    raster_stats.color_bytes=layout.pixels.size()*sizeof(Color);
    const auto first_command=commands.size();
    for (int y=clip.top;y<clip.bottom;++y) for (int x=clip.left;x<clip.right;++x) {
        const size_t offset=size_t(y-clip.top)*width+(x-clip.left);
        const unsigned coverage=layout.mask[offset];
        if (!coverage) continue;
        const bool selected=std::any_of(selection.begin(),selection.end(),[&](auto r){return x>=r.left && x<r.right && y>=r.top && y<r.bottom;});
        auto ink=selected?editor->selected_text:layout.pixels.empty()?color:layout.pixels[offset];
        if (selected || layout.pixels.empty()) ink[3]=uint8_t((unsigned(ink[3])*coverage+127)/255);
        if (commands.size()>first_command && commands.back().top==y && commands.back().right==x && commands.back().color==ink) commands.back().right=x+1;
        else commands.push_back({x,y,x+1,y+1,ink});
    }
    if (hosted && hosted->composing) for (auto r:ranges(hosted->composition_first,hosted->composition_last)) fill(commands,{r.left,r.bottom-1,r.right,r.bottom},clip,color);
    draw_caret();
}
}
#endif
