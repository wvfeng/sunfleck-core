#include <sunfleck/ui.hpp>
#include "../src/ui_tree.h"
#include "../src/dwrite_text.h"
#include "../src/document.h"
#include "../src/fleck.h"
#include "../src/text_trimming.h"
#include <iostream>
static void check(bool value,const char* message) { if(!value) throw std::runtime_error(message); }
static ui_binding_value scalar(ui_value_kind kind,int64_t n) { ui_binding_value v{}; v.kind=kind; v.integer=n; return v; }

static void caption_trimming()
{
    TextFormat format;
    check(text_trimming::mode(format,true,false)==UI_TEXT_TRIM_CHARACTER_ELLIPSIS &&
          text_trimming::mode(format,false,false)==UI_TEXT_TRIM_NONE,"Only single lines default to ellipsis");
    format.trimming_set=true;
    check(text_trimming::mode(format,true,false)==UI_TEXT_TRIM_NONE,"Explicit None keeps clipping");
    format.trimming=UI_TEXT_TRIM_WORD_ELLIPSIS;
    check(text_trimming::mode(format,true,true)==UI_TEXT_TRIM_NONE,"An editor must retain all caret stops");
    const auto fit=[](std::wstring_view text,size_t limit,ui_text_trimming mode=UI_TEXT_TRIM_CHARACTER_ELLIPSIS) {
        const auto count=text_trimming::prefix(text.size(),mode,
            [&](size_t at){ return text_trimming::next(text,at); },
            [&](size_t length){ return length<=limit; });
        return text.substr(0,count);
    };
    check(fit(L"Open settings",7)==L"Open se" &&
          fit(L"Open settings",7,UI_TEXT_TRIM_WORD_ELLIPSIS)==L"Open","Word and character cuts differ");
    check(fit(L"Unbroken",4,UI_TEXT_TRIM_WORD_ELLIPSIS)==L"U" &&
          fit(L"Unbroken",0,UI_TEXT_TRIM_WORD_ELLIPSIS).empty(),"Word fallback respects available width");
    check(fit(L"\u6253\u5f00\u8bbe\u7f6e",2,UI_TEXT_TRIM_WORD_ELLIPSIS)==L"\u6253\u5f00",
          "CJK text does not require spaces");
    check(fit(L"\u05e9\u05dc\u05d5\u05dd abc",6,UI_TEXT_TRIM_WORD_ELLIPSIS)==L"\u05e9\u05dc\u05d5\u05dd",
          "RTL retains the logical beginning before bidi reordering");
    for (const std::wstring_view cluster : {L"e\u0301",L"\U0001f331",L"\U0001f1e8\U0001f1f3",
             L"\U0001f469\U0001f3fd\u200d\U0001f4bb",L"\u2764\ufe0f",L"1\ufe0f\u20e3"}) {
        const auto text=L"A"+std::wstring(cluster)+L"BC";
        for (size_t i=1;i<=cluster.size();++i)
            check(fit(text,i)==L"A","No cut inside a surrogate, mark, modifier, flag or joiner sequence");
        check(fit(text,cluster.size()+1)==text.substr(0,cluster.size()+1),"Retain a complete cluster");
    }
    const std::wstring long_text(100000,L'x');
    size_t probes=0, scanned=0;
    const auto prefix=text_trimming::prefix(long_text.size(),UI_TEXT_TRIM_CHARACTER_ELLIPSIS,
        [&](size_t at){ ++scanned; return text_trimming::next(long_text,at); },
        [&](size_t length){ ++probes; return length<=31; });
    check(prefix==31 && probes<=9 && scanned<=33,"Narrow captions bound prefix shaping work on long input");
}

static void caption_pixels()
{
    TextFormat format;
    TextFormatScope scope(format);
    for (unsigned dpi : {96u,144u,192u}) {
        format.trimming_set=false;
        const int width=text_width(L"Open se\u2026",dpi);
        if (!width) return; // Renderer-free builds have no font metrics.
        const int height=32*dpi/96;
        const auto render=[&](const wchar_t* value,bool editing=false,int rotation=0) {
            std::vector<FillRectCommand> commands;
            std::vector<TextStop> stops;
            EditorGeometry editor{stops,0,false};
            constexpr std::array<uint8_t,4> ink{255,255,255,255};
            const layout::Rect box=rotation ? layout::Rect{0,0,height,width} : layout::Rect{0,0,width,height};
            if (rotation) append_rotated_text(commands,box,box,ink,dpi,value,rotation>0);
            else append_text(commands,box,box,ink,dpi,value,true,editing ? &editor : nullptr);
            std::vector<uint8_t> pixels;
            rasterize(pixels,box.right,box.bottom,commands);
            return pixels;
        };
        const auto title=L"Open settings and preferences";
        const auto automatic=render(title);
        format.trimming_set=true;
        format.trimming=UI_TEXT_TRIM_CHARACTER_ELLIPSIS;
        check(automatic==render(title),"The single-line default draws a character ellipsis");
        const auto editor=render(title,true);
        format.trimming=UI_TEXT_TRIM_NONE;
        check(automatic!=render(title) && editor==render(title,true),"Explicit clipping and editor bypass");
        format.trimming=UI_TEXT_TRIM_WORD_ELLIPSIS;
        const auto words=render(title);
        check(words!=automatic && words==render(L"Open\u2026"),"Word trimming retains the complete first word");
        for (int rotation : {-1,1})
            check(render(title,false,rotation)==render(L"Open\u2026",false,rotation),"Both rotated captions center the trimmed text");
    }
}

int main() {
    try {
        caption_trimming();
        caption_pixels();
        sunfleck::App app(UI_SOFTWARE,true);
        app.loadFleck("<Window xmlns='urn:sunfleck:v1'><StackPanel Id='root' Foreground='#80224466' FontSize='22' FlowDirection='RightToLeft'><TextBlock Id='text' Text='Text' TextAlignment='Center' TextWrapping='NoWrap' TextTrimming='CharacterEllipsis' TextDecorations='Underline' LineHeight='34'/><DocumentView Id='doc'/></StackPanel></Window>");
        app.openWindow(); app.poll(0);
        auto root=app.findFleckNode("root"),text=app.findFleckNode("text"),doc=app.findFleckNode("doc");
        check(text.propertyValue(UI_PROPERTY_FOREGROUND).integer==0x80224466,"Inherited foreground");
        check(text.propertyValue(UI_PROPERTY_FLOW_DIRECTION).integer==UI_FLOW_RIGHT_TO_LEFT,"Inherited flow direction");
        check(text.propertySource(UI_PROPERTY_FOREGROUND)==UI_PROPERTY_SOURCE_INHERITED,"Foreground source");
        text.setPropertyValue(UI_PROPERTY_FOREGROUND,scalar(UI_VALUE_COLOR,0xffabcdef));
        text.clearProperty(UI_PROPERTY_FOREGROUND);
        check(text.propertyValue(UI_PROPERTY_FOREGROUND).integer==0x80224466,"Foreground clear");
        const auto invalid=scalar(UI_VALUE_ENUM,99);
        check(ui_node_set_property(text.nativeHandle(),UI_PROPERTY_TEXT_ALIGNMENT,&invalid)!=UI_OK && text.propertyValue(UI_PROPERTY_TEXT_ALIGNMENT).integer==UI_TEXT_ALIGN_CENTER,"Invalid enum retains value");
        root.setPropertyValue(UI_PROPERTY_TEXT_WRAPPING,scalar(UI_VALUE_ENUM,UI_TEXT_NO_WRAP));
        check(doc.propertyValue(UI_PROPERTY_TEXT_WRAPPING).integer==UI_TEXT_WRAP,"Wrapping is not inherited");
        const auto retained=root.nativeHandle();
        try { app.refreshFleck("<Window xmlns='urn:sunfleck:v1'><TextBlock LineHeight='-1'/></Window>"); check(false,"Invalid line height accepted"); } catch(const sunfleck::Error&) {}
        check(app.findFleckNode("root").nativeHandle()==retained,"Invalid text refresh retains old tree");
        const std::string xml="<Window xmlns='urn:sunfleck:v1'><TextBlock Id='t' Foreground='#80402010' LineHeight='28' TextAlignment='Right' TextWrapping='NoWrap' TextTrimming='WordEllipsis' TextDecorations='Underline,Strikethrough' FlowDirection='RightToLeft'/></Window>";
        fleck::Page page; ui_fleck_diagnostic diagnostic{};
        check(fleck::parse(xml,page,diagnostic),"Text properties parse");
        const auto bytes=fleck::compile_resource(page);
        sunfleck::App compiled(UI_SOFTWARE,true);
        check(ui_app_load_fleck_resource(compiled.nativeHandle(),bytes.data(),bytes.size(),&diagnostic)==UI_OK,"Text resource load");
        check(compiled.findFleckNode("t").propertyValue(UI_PROPERTY_TEXT_DECORATIONS).integer==3 && compiled.findFleckNode("t").propertyValue(UI_PROPERTY_LINE_HEIGHT).number==28,"Resource preserves high property bits");
        const std::string document=R"({"version":1,"blocks":[{"kind":"paragraph","spans":[{"text":"A long paragraph to remeasure after changing the inherited font size."}]}]})";
        check(ui_document_load(doc.nativeHandle(),document.data(),document.size())==UI_OK,"Document load");
        app.poll(0);
        const auto oldHeight=doc.nativeHandle()->document->height;
        ui_binding_value size{}; size.kind=UI_VALUE_DOUBLE; size.number=48;
        root.setPropertyValue(UI_PROPERTY_FONT_SIZE,size); app.poll(0);
        check(doc.nativeHandle()->document->height>oldHeight,"Inherited font change invalidates document layout");
#ifdef _WIN32
        TextFormat format; format.size=18; format.line_height=32; format.alignment=UI_TEXT_ALIGN_CENTER; format.wrapping=UI_TEXT_NO_WRAP;
        TextFormatScope scope(format);
        std::vector<FillRectCommand> commands; std::vector<TextStop> stops;
        EditorGeometry editor{stops,0,true};
        windows_text::append(commands,{0,0,300,200},{0,0,300,200},{0,0,0,255},96,L"abc",false,&editor,0);
        check(!stops.empty() && stops.front().x>100,"Center alignment changes caret geometry");
        check(windows_text::line_height(96)==32,"Explicit line height");
        format.alignment=UI_TEXT_ALIGN_LEFT; format.wrapping=UI_TEXT_WRAP;
        commands.clear();
        windows_text::append(commands,{0,0,50,200},{0,0,50,200},{0,0,0,255},96,L"one two three",false,&editor,0);
        check(std::any_of(stops.begin(),stops.end(),[](const auto& s){return s.y>=32;}),"Wrap uses configured line height");
        format.wrapping=UI_TEXT_NO_WRAP;
        commands.clear();
        windows_text::append(commands,{0,0,50,200},{0,0,50,200},{0,0,0,255},96,L"one two three",false,&editor,0);
        check(!stops.empty() && std::all_of(stops.begin(),stops.end(),[&](const auto& s){return s.y==stops.front().y;}),"NoWrap remains on one line");
        format.flow=UI_FLOW_RIGHT_TO_LEFT; format.alignment=UI_TEXT_ALIGN_RIGHT;
        commands.clear();
        windows_text::append(commands,{0,0,300,200},{0,0,300,200},{0,0,0,255},96,L"\u05d0\u05d1\u05d2",false,&editor,0);
        check(stops.front().x>stops.back().x && stops.back().x>200,"RTL caret ordering and absolute right alignment");
        for (unsigned dpi:{96u,144u,192u}) check(windows_text::line_height(dpi)==int(32*dpi/96),"Line height DPI scaling");
        format.flow=UI_FLOW_LEFT_TO_RIGHT; format.alignment=UI_TEXT_ALIGN_LEFT;
        format.foreground_set=true; format.foreground=0x80224466;
        commands.clear(); append_text(commands,{0,0,300,100},{0,0,300,100},{0,0,0,255},96,L"Text",true);
        check(!commands.empty() && std::all_of(commands.begin(),commands.end(),[](auto c){return c.color[0]==0x22 && c.color[1]==0x44 && c.color[2]==0x66 && c.color[3]<=0x80;}),"Foreground keeps ARGB alpha");
        const auto coverage=[&] { uint64_t total=0; for(auto c:commands) total+=uint64_t(c.right-c.left)*(c.bottom-c.top)*c.color[3]; return total; };
        const auto plain=coverage();
        format.decorations=UI_TEXT_UNDERLINE_STRIKETHROUGH;
        commands.clear(); append_text(commands,{0,0,300,100},{0,0,300,100},{0,0,0,255},96,L"Text",true);
        check(coverage()>plain,"Text decorations add glyph coverage");
        format.decorations=0; format.foreground_set=false; format.trimming_set=true; format.trimming=UI_TEXT_TRIM_NONE;
        commands.clear(); append_text(commands,{0,0,50,100},{0,0,50,100},{0,0,0,255},96,L"one two three",true);
        const auto clipped=coverage();
        format.trimming=UI_TEXT_TRIM_CHARACTER_ELLIPSIS;
        commands.clear(); append_text(commands,{0,0,50,100},{0,0,50,100},{0,0,0,255},96,L"one two three",true);
        check(coverage()!=clipped,"Explicit trimming changes rendered overflow");
#endif
        std::cout<<"Text appearance and layout semantics passed\n";
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
