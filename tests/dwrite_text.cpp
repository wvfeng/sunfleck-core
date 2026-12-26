#include "../src/dwrite_text.h"
#include "../src/input/text_navigation.h"
#include "../src/text_format.h"
#include "../src/inline_text.h"
#include <iostream>
#include <stdexcept>
#include <algorithm>
#include <limits>
#define NOMINMAX
#include <dwrite.h>
#include <wrl/client.h>

static void check(bool value,const char* message) { if (!value) throw std::runtime_error(message); }

static void empty_editor() {
    const auto before=windows_text::boundary_builds();
    const auto opens=windows_text::break_iterator_opens();
    check(windows_text::clusters(L"")==std::vector<size_t>{0},"Empty text has only its origin");
    const layout::Rect bounds{8,12,328,72};
    for (unsigned dpi:{96u,144u,192u}) for (const auto flow:{UI_FLOW_LEFT_TO_RIGHT,UI_FLOW_RIGHT_TO_LEFT}) {
        TextFormat format;
        format.flow=flow;
        format.alignment=UI_TEXT_ALIGN_CENTER;
        TextFormatScope scope(format);
        HostedEditor hosted;
        std::vector<FillRectCommand> commands;
        std::vector<TextStop> stops;
        EditorGeometry editor{stops,0,false,&hosted};
        const auto draw=[&] {
            windows_text::append(commands,bounds,bounds,{0,0,0,255},dpi,L"",true,&editor,0);
            const auto raster=windows_text::last_raster();
            check(!raster.mask_bytes && !raster.color_bytes && !raster.alpha_bytes,
                  "Empty editor needs no glyph surface");
            check(stops.size()==1 && !stops.front().index && !stops.front().trailing &&
                  stops.front().x==hosted.caret_x && stops.front().y==hosted.caret_y && !hosted.reveal,
                  "Empty editor retains the aligned insertion point and reveal geometry");
        };
        draw();
        check(commands.empty(),"Inactive blank editor leaves placeholder visible");
        editor.show=true;
        draw();
        check(commands.size()==1 && commands.front().left==hosted.caret_x &&
              commands.front().top==hosted.caret_y && commands.front().right-hosted.caret_x==int(dpi/96) &&
              commands.front().bottom>hosted.caret_y,"Focused blank editor draws only its caret");
        stops.clear();
        windows_text::append_caret_stops(stops,L"",dpi,layout::Box(bounds),0,37);
        check(stops.size()==1 && stops.front().index==37,"Empty line retains the document offset");
    }
    check(windows_text::boundary_builds()==before && windows_text::break_iterator_opens()==opens,
          "Empty editors do not initialize grapheme segmentation");
}

static void first_input() {
    const auto before=windows_text::boundary_builds();
    const auto opens=windows_text::break_iterator_opens();
    const layout::Rect bounds{10,12,310,62};
    const auto input=[&](const wchar_t* text) {
        std::vector<FillRectCommand> commands;
        std::vector<TextStop> stops;
        HostedEditor hosted;
        const auto length=std::wstring_view(text).size();
        EditorGeometry editor{stops,length,true,&hosted};
        windows_text::append(commands,bounds,bounds,{0,0,0,255},96,text,true,&editor,0);
        check(!commands.empty() && !stops.empty() && stops.front().index==0 &&
              stops.back().index==length && hosted.caret_x>stops.front().x,
              "First input paints the text and advances the caret");
    };
    for (const auto* text:{L"a",L"ab",L"\u4e2d",L"\u4e2d\u6587"}) input(text);
    input(L"ab");
    check(windows_text::boundary_builds()==before+4,"Simple input reuses shaped cluster boundaries");
    check(windows_text::clusters(L"A\r\n\u4e2d\n\u3400\rb")==std::vector<size_t>{0,1,3,4,5,6,7,8},
          "Mixed ASCII and Han text keeps CRLF together and separates lone line breaks");
    check(windows_text::clusters(L"\u4dbf\u4e00\u9fff")==std::vector<size_t>{0,1,2,3},
          "Extension A and basic Han ranges include both ends");
    check(windows_text::break_iterator_opens()==opens,"Simple input skips ICU segmentation");
    check(windows_text::clusters(L"A\u4e2d\ufe00")==std::vector<size_t>{0,1,3} &&
          windows_text::clusters(L"ae\u0301")==std::vector<size_t>{0,1,3} &&
          windows_text::clusters(L"a\U0001f469\u200d\U0001f4bb")==std::vector<size_t>{0,1,6} &&
          windows_text::break_iterator_opens()==opens+3,
          "Variation selectors, combining marks and ZWJ sequences use ICU for the full text");
}

static void visible_surface_limit() {
    std::vector<FillRectCommand> commands;
    std::vector<TextStop> stops;
    HostedEditor hosted;
    EditorGeometry editor{stops,0,true,&hosted};
    const layout::Box paragraph{.25,.25,1200.25,24000.25};
    const auto draw=[&](layout::Rect clip) {
        commands.clear();
        windows_text::append(commands,paragraph,clip,{0,0,0,255},96,L"private text",false,&editor,0,&paragraph,true);
    };
    draw({0,0,1200,300});
    check(!commands.empty() && !stops.empty(),"Tall editor paints its first viewport");
    const auto raster=windows_text::last_raster();
    check(raster.mask_bytes==1200*300 && raster.color_bytes==0 &&
          raster.alpha_bytes>0 && raster.alpha_bytes<=3*raster.mask_bytes,"Monochrome raster is bounded by clip");
    hosted.reveal=true;
    draw({1200,0,1500,500});
    check(commands.empty() && stops.empty() && hosted.reveal && windows_text::last_raster().mask_bytes==0,
          "Empty clip skips work and preserves pending reveal");

    const layout::Rect large{0,0,5000,10000};
    windows_text::append(commands,large,{0,0,4096,4096},{0,0,0,255},96,L"limit",false,&editor,0,nullptr,true);
    check(!commands.empty() && windows_text::last_raster().mask_bytes==16777216,"Exact surface limit is allowed");
    commands.clear();
    try {
        windows_text::append(commands,large,{0,1,4097,4097},{0,0,0,255},96,L"private text",false,&editor,0,nullptr,true);
        check(false,"Oversized visible raster accepted");
    } catch (const std::range_error& error) {
        const std::string message=error.what();
        for (const auto value:{"TextBox","5000x10000","4097x4096","16777216"})
            check(message.find(value)!=message.npos,"Limit diagnostic includes control, dimensions and ceiling");
        check(message.find("private")==message.npos && commands.empty() && windows_text::last_raster().mask_bytes==0,
              "Limit failure is private and precedes allocation");
    }
}

static void check_commands(const std::vector<FillRectCommand>& full,const std::vector<FillRectCommand>& slice,layout::Rect clip) {
    size_t index=0;
    for (auto command:full) {
        command.left=std::max(command.left,clip.left);
        command.right=std::min(command.right,clip.right);
        command.top=std::max(command.top,clip.top);
        command.bottom=std::min(command.bottom,clip.bottom);
        if (command.left>=command.right || command.top>=command.bottom) continue;
        check(index<slice.size(),"Missing cropped glyph or selection");
        const auto& actual=slice[index++];
        check(command.left==actual.left && command.right==actual.right && command.top==actual.top &&
              command.bottom==actual.bottom && command.color==actual.color,"Visible commands match full rendering");
    }
    check(index && index==slice.size(),"Additional cropped commands");
}

static void colored_slice(unsigned dpi) {
    const auto* text=L"colored words and plain words\nline two colored\nline three goes here\nlast line";
    TextFormat red;
    red.foreground_set=true;
    red.foreground=0xffcd1520;
    const StyledRun runs[]={{0,8,red},{30,15,red}};
    InlineTextScope scope(runs);
    const layout::Box paragraph{.25,.75,260.25,76.75};
    const layout::Rect area=paragraph;
    HostedEditor hosted;
    hosted.reveal=false;
    hosted.scroll_y=19;
    hosted.first=8; hosted.last=27;
    hosted.composing=true;
    hosted.composition_first=12; hosted.composition_last=44;
    std::vector<TextStop> stops;
    EditorGeometry editor{stops,32,true,&hosted,{10,20,80,255},{255,255,255,255}};
    std::vector<FillRectCommand> full;
    windows_text::append(full,area,area,{10,20,30,255},dpi,text,false,&editor,0,&paragraph,true);
    const auto original=hosted;
    for (const layout::Rect clip: {layout::Rect{14,9,135,64},layout::Rect{31,14,152,69}}) {
        std::vector<FillRectCommand> slice;
        windows_text::append(slice,area,clip,{10,20,30,255},dpi,text,false,&editor,0,&paragraph,true);
        const auto raster=windows_text::last_raster();
        check(raster.mask_bytes==121*55 && raster.color_bytes==4*raster.mask_bytes &&
              raster.alpha_bytes>0 && raster.alpha_bytes<=3*raster.mask_bytes,"Colored raster and glyph texture fit clip");
        check(original.caret_x==hosted.caret_x && original.caret_y==hosted.caret_y && original.scroll_y==hosted.scroll_y,
              "Changing the parent clip preserves caret and internal scroll");
        check_commands(full,slice,clip);
    }
}

static void long_editor_geometry(bool wrap) {
    TextFormat format;
    format.wrapping=wrap?UI_TEXT_WRAP:UI_TEXT_NO_WRAP;
    TextFormatScope scope(format);
    const layout::Box paragraph{.25,.25,320.25,112.25};
    const layout::Rect area=paragraph,clip{23,8,291,94};
    std::wstring text(1450,L'W');
    text+=L"abc \u05d0\u05d1\u05d2 e\u0301";
    text.append(1400,L'x');
    const size_t middle=1455;
    const auto caret=windows_text::editor_caret(text,96,320,middle,false);
    HostedEditor hosted;
    hosted.reveal=false;
    hosted.scroll_x=wrap?0:int(caret.x)-104;
    hosted.scroll_y=wrap?int(caret.y)-34:0;
    hosted.first=0; hosted.last=text.size();
    std::vector<TextStop> all,visible;
    std::vector<FillRectCommand> full,slice;
    EditorGeometry editor{all,middle,false,&hosted,{40,50,70,255},{255,255,255,255}};
    EditorGeometry local{visible,middle,false,&hosted,editor.selection,editor.selected_text};
    const layout::Box translated{paragraph.left-hosted.scroll_x,paragraph.top-hosted.scroll_y,
                                 paragraph.right-hosted.scroll_x,paragraph.bottom-hosted.scroll_y};
    // Reference the original, unsliced paragraph hit geometry.
    windows_text::append(full,area,clip,{0,0,0,255},96,text.c_str(),!wrap,&editor,0,&translated);
    windows_text::append(slice,area,clip,{0,0,0,255},96,text.c_str(),!wrap,&local,0,&paragraph,true);
    check_commands(full,slice,clip);
    check(visible.size()<all.size()/4,"Long editor only retains local navigation stops");
    for (const auto& stop:all) {
        if (stop.x<clip.left || stop.x>=clip.right || stop.y+30<clip.top || stop.y>=clip.bottom) continue;
        const auto* match=text_navigation::locate(visible,{stop.index,stop.trailing});
        check(match && match->x==stop.x && match->y==stop.y && match->rtl==stop.rtl && match->trailing==stop.trailing,
              "Visible bidi/cluster stops use global paragraph coordinates");
    }
    for (const bool edge:{false,true}) for (int dx:{-1,1}) {
        const auto a=text_navigation::move(all,{middle,false},dx,0,false,edge);
        const auto b=text_navigation::move(visible,{middle,false},dx,0,false,edge);
        check(a && b && a->index==b->index && a->trailing==b->trailing,"Horizontal and Home/End navigation");
    }
    std::vector<TextStop> offscreen;
    windows_text::append_caret_stops(offscreen,text,96,translated,middle,10000);
    const auto* global=text_navigation::locate(offscreen,{middle+10000,false});
    check(global && global->x==hosted.caret_x && global->y==hosted.caret_y && offscreen.size()<all.size()/4,
          "Offscreen caret retains global index and neighbouring geometry");
}

static void line_break_affinity() {
    for (const std::wstring_view line:{L"AA\nBB",L"AA\r\nBB",L"AA\n",L"AA\r\n",L"AA\n\n"}) {
        const auto end=line.find_last_of(L'\n')+1;
        const auto a=windows_text::editor_caret(line,96,320,end,false);
        const auto b=windows_text::editor_caret(line,96,320,end,true);
        const auto extent=windows_text::editor_extent(line,96,320);
        check(a.x==0 && a.y>0 && a.x==b.x && a.y==b.y && std::abs(a.y+a.height-extent.height)<.01,
              "A hard break places both affinities on the next line, including a final empty line");
    }
    const auto width=windows_text::measure_width(L"WWWW ",96);
    const auto leading=windows_text::editor_caret(L"WWWW WWWW",96,width,5,false);
    const auto trailing=windows_text::editor_caret(L"WWWW WWWW",96,width,5,true);
    check(leading.y>trailing.y && leading.x<trailing.x,"A soft break preserves both visual edges");

    const std::wstring blank(4096,L'\n');
    const layout::Rect bounds{0,0,320,100};
    std::vector<TextStop> stops;
    std::vector<FillRectCommand> commands;
    HostedEditor hosted;
    hosted.first=hosted.last=hosted.caret=blank.size();
    EditorGeometry editor{stops,blank.size(),true,&hosted};
    editor.trailing=true;
    windows_text::append(commands,bounds,bounds,{0,0,0,255},96,blank.c_str(),false,&editor,0,nullptr,true);
    const auto* end=text_navigation::locate(stops,{blank.size(),true});
    check(end && end->x==0 && end->y==hosted.caret_y && end->y>50 && end->y<100 &&
          hosted.scroll_y>40000 && stops.size()<64 && !commands.empty(),"Reveal the final blank line with bounded geometry");
}

static void small_ideograph_strokes() {
    Microsoft::WRL::ComPtr<IDWriteFactory> factory;
    Microsoft::WRL::ComPtr<IDWriteFontCollection> fonts;
    check(SUCCEEDED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED,__uuidof(IDWriteFactory),
        reinterpret_cast<IUnknown**>(factory.GetAddressOf()))),"DirectWrite factory");
    check(SUCCEEDED(factory->GetSystemFontCollection(&fonts)),"System font collection");
    UINT32 index=0;
    BOOL installed=FALSE;
    check(SUCCEEDED(fonts->FindFamilyName(L"Microsoft YaHei UI",&index,&installed)),"YaHei UI lookup");
    if (!installed) return; // A fallback font need not have the same stroke geometry.

    for (unsigned dpi : {96u,120u}) {
        TextFormat format;
        format.size=14.0*96/dpi;
        TextFormatScope scope(format);
        const layout::Rect bounds{0,0,32,24};
        std::vector<FillRectCommand> commands;
        windows_text::append(commands,bounds,bounds,{0,0,0,255},dpi,L"\u5bb9\u5668",true,nullptr,0);
        // Locate the roof of U+5BB9 by its long horizontal stroke. Both ends
        // should extend down into the next scanline at 14 physical pixels.
        int dark_pixels[12]{};
        for (const auto& c:commands) {
            if (c.top<12 && c.left<14 && c.color[3]>=96) dark_pixels[c.top]+=std::min(c.right,14)-c.left;
        }
        const auto roof=std::find_if(dark_pixels,dark_pixels+12,[](int count){return count>=10;})-dark_pixels;
        check(roof<12,"Small YaHei UI ideograph has a horizontal roof stroke");
        const auto has_stroke=[&](int x) {
            return std::any_of(commands.begin(),commands.end(),[&](const auto& c) {
                return c.top==roof+1 && c.left<=x && c.right>x && c.color[3]>=96;
            });
        };
        check(has_stroke(1) && has_stroke(12),"Small YaHei UI ideograph preserves both ends of the roof");
    }
}

int main() {
    try {
        empty_editor();
        first_input();
        line_break_affinity();
        const auto before = windows_text::boundary_builds();
        constexpr auto sample = L"Editing e\u0301 \u4e2d\u6587 123";
        check(windows_text::measure_width(sample,96)>0 && windows_text::measure_height(sample,96,70)>0 &&
            windows_text::editor_extent(sample,96,70).height>0 && windows_text::boundary_builds()==before,
            "Measurement cannot eagerly build editor boundaries");
        const auto stops = windows_text::clusters(sample);
        check(stops.size()>2 && windows_text::clusters(sample)==stops && windows_text::boundary_builds()==before+1,
            "Cluster boundaries are generated on demand and reused");
        visible_surface_limit();
        for (unsigned dpi:{96u,144u}) colored_slice(dpi);
        for (const bool wrap:{false,true}) long_editor_geometry(wrap);
        small_ideograph_strokes();
        check(windows_text::width(L"",96)==0,"Empty width");
        for (const auto flow : {UI_FLOW_LEFT_TO_RIGHT,UI_FLOW_RIGHT_TO_LEFT}) {
            TextFormat style;
            style.flow=flow;
            TextFormatScope scope(style);
            const auto expected=windows_text::measure_width(L"Longer command  ",120);
            check(expected>80,"Intrinsic width including spaces");
            for (const auto align : {UI_TEXT_ALIGN_CENTER,UI_TEXT_ALIGN_RIGHT,UI_TEXT_ALIGN_JUSTIFY}) {
                style.alignment=align;
                check(windows_text::measure_width(L"Longer command  ",120)==expected,
                      "Unbounded DirectWrite metrics are alignment independent");
            }
        }
        {
            TextFormat format; format.size=512;
            TextFormatScope scope(format);
            const std::wstring text(4000,L'M');
            const double infinity=std::numeric_limits<double>::infinity();
            check(windows_text::measure_width(text,96)>1000000,"Intrinsic text width is not capped at one million pixels");
            const auto unbounded=windows_text::measure_height(text,96,infinity);
            check(unbounded==windows_text::measure_line_height(96),"Unbounded text stays on one line beyond old sentinel");
            check(windows_text::measure_height(text,96,1000000)>unbounded,"Large finite width remains a wrapping constraint");
            check(windows_text::measure_height(L"M\nM",96,infinity)>unbounded,"Unbounded width preserves explicit line breaks");
        }
        {
            TextFormat format; format.flow=UI_FLOW_RIGHT_TO_LEFT; format.alignment=UI_TEXT_ALIGN_RIGHT;
            TextFormatScope scope(format);
            std::vector<FillRectCommand> commands; std::vector<TextStop> stops;
            EditorGeometry editor{stops,0,false};
            windows_text::append(commands,{0,0,200,100},{0,0,200,100},{0,0,0,255},96,L"\u05d0\u05d1\u05d2",true,&editor,0);
            check(text_navigation::horizontal(stops,0,-1,true)==1,"RTL left arrow follows visual glyph geometry");
            check(text_navigation::horizontal(stops,1,1,true)==0,"RTL right arrow reverses visual movement");
        }
        auto combining=windows_text::clusters(L"e\u0301x");
        check(combining.front()==0 && combining.back()==3 && std::find(combining.begin(),combining.end(),1)==combining.end(),"Combining sequence is one editing cluster");
        auto emoji=windows_text::clusters(L"\U0001f331x");
        check(emoji.front()==0 && emoji.back()==3 && std::find(emoji.begin(),emoji.end(),1)==emoji.end(),"Supplementary character has no surrogate-interior caret");
        for (const auto* sequence : {L"\U0001f469\u200d\U0001f4bb",L"\U0001f44d\U0001f3fd",L"\U0001f1e8\U0001f1f3"}) {
            const auto stops=windows_text::clusters(sequence);
            check(stops.size()==2 && stops.front()==0 && stops.back()==std::wstring_view(sequence).size(),"Emoji sequence has only boundary carets");
        }
        check(windows_text::width(L"\u4e2d\u6587",96)>0,"System CJK fallback");
        const int width=windows_text::width(L"Sunfleck",96);
        check(std::abs(windows_text::width(L"Sunfleck",192)-2*width)<=1,"DPI measurement");
        check(windows_text::line_height(192)>=2*windows_text::line_height(96)-1,"DPI line height");
        {
            const auto extent=windows_text::measure_width(L"MMMM MMMM",144);
            const auto tight=windows_text::measure_height(L"MMMM MMMM",144,extent-.125);
            const auto loose=windows_text::measure_height(L"MMMM MMMM",144,extent+.125);
            check(tight>loose,"Fractional width constraints retain distinct wrapping and cache entries");
            std::vector<FillRectCommand> commands;
            std::vector<TextStop> stops;
            HostedEditor hosted; hosted.active=true; hosted.caret=9;
            EditorGeometry editor{stops,9,true,&hosted};
            layout::Box paragraph{.25,.75,.25+extent-.125,150};
            const layout::Rect pixels=paragraph;
            windows_text::append(commands,pixels,pixels,{0,0,0,255},144,L"MMMM MMMM",false,&editor,0,&paragraph,true);
            const int wrapped_y=hosted.caret_y;
            paragraph.right+=.25; hosted.reveal=true;
            windows_text::append(commands,pixels,pixels,{0,0,0,255},144,L"MMMM MMMM",false,&editor,0,&paragraph,true);
            check(hosted.caret_y<wrapped_y,"Editor wrapping retains fractional viewport width before raster rounding");
        }
        {
            TextFormat format; format.wrapping=UI_TEXT_NO_WRAP; format.flow=UI_FLOW_RIGHT_TO_LEFT;
            TextFormatScope scope(format);
            const layout::Box paragraph{-100,-8,300,60};
            const layout::Rect slice{0,0,120,35};
            std::vector<FillRectCommand> full,cropped;
            std::vector<TextStop> full_stops,cropped_stops;
            HostedEditor selection; selection.active=true; selection.first=1; selection.last=7; selection.reveal=false;
            EditorGeometry full_editor{full_stops,0,false,&selection,{0,0,200,255},{255,255,255,255}};
            EditorGeometry cropped_editor{cropped_stops,0,false,&selection,{0,0,200,255},{255,255,255,255}};
            const auto* text=L"Mixed \u05d0\u05d1\u05d2 e\u0301 and long content";
            windows_text::append(full,paragraph,slice,{0,0,0,255},96,text,false,&full_editor,0,&paragraph);
            windows_text::append(cropped,slice,slice,{0,0,0,255},96,text,false,&cropped_editor,0,&paragraph);
            check(!full.empty() && full.size()==cropped.size(),"Visible paragraph slice retains selection and glyphs");
            for (size_t i=0;i<full.size();++i) {
                const auto a=full[i],b=cropped[i];
                check(a.left==b.left && a.top==b.top && a.right==b.right && a.bottom==b.bottom && a.color==b.color,"Cropping preserves paragraph coordinates");
            }
            const layout::Box very_wide{-100,0,1000000,40};
            cropped.clear();
            windows_text::append(cropped,slice,slice,{0,0,0,255},96,text,false,&cropped_editor,0,&very_wide);
            check(!cropped.empty(),"Large offscreen paragraph rasterizes only its visible slice");
        }
        for (unsigned dpi : {96u,144u,192u}) {
            std::vector<FillRectCommand> commands;
            std::vector<TextStop> stops;
            HostedEditor hosted; hosted.active=true; hosted.first=0; hosted.last=2; hosted.caret=12;
            EditorGeometry editor{stops,12,true,&hosted,{0,0,200,255},{255,255,255,255}};
            const layout::Rect bounds{10,20,110,120};
            windows_text::append(commands,bounds,bounds,{20,40,60,255},dpi,L"e\u0301 ABC long words\n\u05d0\u05d1\u05d2",false,&editor,0);
            check(!commands.empty() && stops.size()>4,"Text, selection and caret commands");
            check(std::any_of(commands.begin(),commands.end(),[](auto c){return c.color[3]>0 && c.color[3]<255;}),"Glyph alpha coverage");
            check(std::none_of(stops.begin(),stops.end(),[](auto p){return p.index==1;}),"Caret stops use shaping clusters");
            check(std::any_of(stops.begin(),stops.end(),[&](auto p){return p.y>stops.front().y;}),"Wrapping uses layout metrics");
            for (auto c:commands) check(c.left>=bounds.left && c.top>=bounds.top && c.right<=bounds.right && c.bottom<=bounds.bottom,"Clipped glyphs and selection");
            auto previous=commands;
            commands.clear(); windows_text::append(commands,bounds,bounds,{20,40,60,255},dpi,L"e\u0301 ABC long words\n\u05d0\u05d1\u05d2",false,&editor,0);
            check(previous.size()==commands.size(),"Cached layout/mask preserves command count");
            for (size_t i=0;i<commands.size();++i) {
                auto a=previous[i],b=commands[i];
                check(a.left==b.left && a.top==b.top && a.right==b.right && a.bottom==b.bottom && a.color==b.color,"Cached output stable");
            }
        }
        std::cout<<"DirectWrite shaping, clusters, DPI, wrapping, selection and glyph coverage passed\n";
    } catch(const std::exception& e) { std::cerr<<e.what()<<'\n'; return 1; }
}
