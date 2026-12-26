#include <sunfleck/ui.hpp>
#include "../src/ui_tree.h"
#include "../src/utf8_text.h"
#include "png.h"
#ifdef _WIN32
#define NOMINMAX
#include <dwrite_2.h>
#include <wrl/client.h>
#else
#include <ft2build.h>
#include FT_FREETYPE_H
#endif
#include <algorithm>
#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {
constexpr std::wstring_view chinese=L"容器窗口属性设置";
constexpr std::wstring_view latin=L"Agypq 08:36 68%";
struct Sample { const char* id; int size; bool latin_only=false; };
constexpr Sample samples[]={{"default",0},{"12",12},{"13",13},{"14",14},{"15",15},{"16",16},{"17",17},{"latin",14,true}};

void check(bool ok,const std::string& message) {
    if (!ok) throw std::runtime_error(message);
}

std::string page() {
    std::string xml=R"(<Window xmlns="urn:sunfleck:v1"><StackPanel Padding="0" Spacing="0">
        <StackPanel Orientation="Horizontal" Padding="0" Spacing="0" Height="36">
            <TextBlock Width="100" Text="字号"/>
            <TextBlock Width="336" Text="ToggleButton"/>
            <TextBlock Width="336" Text="TextBlock"/>
        </StackPanel>)";
    for (const auto& [id,size,latin_only]:samples) {
        const auto text=(latin_only?"":utf8_text::encode(chinese)+"  ")+utf8_text::encode(latin);
        const auto style=size?" FontSize='"+std::to_string(size)+"'":"";
        const auto label=latin_only?"Latin 14":size?std::to_string(size)+" DIP":"默认字号";
        xml+="<StackPanel Orientation='Horizontal' Padding='0' Spacing='0' Height='44'>"
             "<TextBlock Width='100' Text='"+label+"'/>"
             "<ToggleButton Id='button"+id+"' Width='320' Height='44' TextAlignment='Left' Padding='4' Text='"+text+"'"+style+"/>"
             "<TextBlock Id='block"+id+"' Margin='16,0,0,0' Width='320' Height='44' Text='"+text+"'"+style+"/>"
             "</StackPanel>";
    }
    return xml+"</StackPanel></Window>";
}

// Build a reference from the installed font's glyph outlines, independent of
// Sunfleck's layout, glyph cache and renderer.
#ifdef _WIN32
using Microsoft::WRL::ComPtr;
struct Reference {
    ComPtr<IDWriteFactory2> factory;
    ComPtr<IDWriteFontFace> face;

    Reference() {
        check(SUCCEEDED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED,__uuidof(IDWriteFactory2),
            reinterpret_cast<IUnknown**>(factory.GetAddressOf()))),"DirectWrite factory");
        ComPtr<IDWriteFontCollection> fonts;
        ComPtr<IDWriteFontFamily> family;
        ComPtr<IDWriteFont> font;
        UINT32 index=0;
        BOOL found=FALSE;
        check(SUCCEEDED(factory->GetSystemFontCollection(&fonts)) &&
              SUCCEEDED(fonts->FindFamilyName(L"Microsoft YaHei UI",&index,&found)),"System font lookup");
        if (!found) {
            std::cout<<"YaHei UI unavailable, comparing controls with system fallback\n";
            return;
        }
        check(SUCCEEDED(fonts->GetFontFamily(index,&family)) &&
              SUCCEEDED(family->GetFirstMatchingFont(DWRITE_FONT_WEIGHT_NORMAL,DWRITE_FONT_STRETCH_NORMAL,
                  DWRITE_FONT_STYLE_NORMAL,&font)) && SUCCEEDED(font->CreateFontFace(&face)),"YaHei UI font face");
    }

    test_png::Bytes coverage(std::wstring_view text,float em,int width,int height) const {
        if (!face) return {};
        const auto fit=text==chinese && em<16?DWRITE_GRID_FIT_MODE_DISABLED:DWRITE_GRID_FIT_MODE_DEFAULT;
        // The samples use BMP characters without ligatures or contextual shaping.
        const std::vector<UINT32> characters(text.begin(),text.end());
        std::vector<UINT16> glyphs(text.size());
        check(SUCCEEDED(face->GetGlyphIndices(characters.data(),UINT32(characters.size()),glyphs.data())) &&
              std::all_of(glyphs.begin(),glyphs.end(),[](auto g){return g!=0;}),"Missing sample glyph");
        DWRITE_FONT_METRICS metrics{};
        face->GetMetrics(&metrics);
        const float baseline=em*metrics.ascent/metrics.designUnitsPerEm;
        const DWRITE_GLYPH_RUN run{face.Get(),em,UINT32(glyphs.size()),glyphs.data()};
        ComPtr<IDWriteGlyphRunAnalysis> analysis;
        check(SUCCEEDED(factory->CreateGlyphRunAnalysis(&run,nullptr,DWRITE_RENDERING_MODE_NATURAL_SYMMETRIC,
            DWRITE_MEASURING_MODE_NATURAL,fit,
            DWRITE_TEXT_ANTIALIAS_MODE_CLEARTYPE,0,baseline,&analysis)),"Reference glyph analysis");
        const RECT rect{0,0,width,height};
        test_png::Bytes rgb(size_t(width)*height*3);
        check(SUCCEEDED(analysis->CreateAlphaTexture(DWRITE_TEXTURE_CLEARTYPE_3x1,&rect,rgb.data(),UINT32(rgb.size()))),
              "Reference coverage");
        test_png::Bytes mask(size_t(width)*height);
        for (size_t i=0;i<mask.size();++i) mask[i]=(rgb[3*i]+rgb[3*i+1]+rgb[3*i+2]+1)/3;
        return mask;
    }
};
#else
struct Reference {
    FT_Library library=nullptr;
    FT_Face cjk=nullptr,western=nullptr;

    Reference() {
        check(!FT_Init_FreeType(&library),"FreeType initialization");
        FT_New_Face(library,"/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc",2,&cjk);
        FT_New_Face(library,"/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",0,&western);
    }

    ~Reference() {
        if (cjk) FT_Done_Face(cjk);
        if (western) FT_Done_Face(western);
        FT_Done_FreeType(library);
    }

    test_png::Bytes coverage(std::wstring_view text,float em,int width,int height) const {
        const auto face=text==chinese?cjk:western;
        check(!FT_Set_Char_Size(face,0,std::lround(em*64),72,72),"FreeType reference size");
        const int baseline=int(face->size->metrics.ascender>>6);
        test_png::Bytes mask(size_t(width)*height);
        FT_Pos pen=0;
        for (const auto ch:text) {
            check(FT_Get_Char_Index(face,ch)!=0 && !FT_Load_Char(face,ch,FT_LOAD_RENDER),"Missing reference glyph");
            const auto slot=face->glyph;
            const auto& bitmap=slot->bitmap;
            const int left=int(std::lround(pen/64.0))+slot->bitmap_left;
            const int top=baseline-slot->bitmap_top;
            for (unsigned y=0;y<bitmap.rows;++y) for (unsigned x=0;x<bitmap.width;++x) {
                const int col=left+int(x),row=top+int(y);
                if (col<0 || row<0 || col>=width || row>=height) continue;
                auto& value=mask[row*width+col];
                value=std::max(value,bitmap.buffer[y*bitmap.pitch+x]);
            }
#ifdef SUNFLECK_TEST_HARFBUZZ
            // hb-ft accumulates fractional advances before rounding each origin.
            pen+=std::lround(slot->linearHoriAdvance/1024.0);
#else
            pen+=slot->advance.x;
#endif
        }
        return mask;
    }
};
#endif

void verify(sunfleck::App& app,const Reference& reference,unsigned dpi) {
    const auto px=[&](int dip){return int((dip*dpi+48)/96);};
    check(ui_host_resize(app.nativeHandle(),px(784),px(68+44*std::size(samples)),dpi)==UI_OK,"Resize text page");
    app.poll(0);
    uint32_t width=0,height=0;
    const auto* pixels=ui_host_pixels(app.nativeHandle(),&width,&height);
    const auto path="text-rendering-"+std::to_string(dpi)+".png";
    check(pixels && test_png::save_png(path.c_str(),pixels,width,height),"Cannot save "+path);
    for (const auto& [id,size,latin_only]:samples) {
        const auto context=path+" row "+id;
        const layout::Rect button=app.findFleckNode((std::string("button")+id).c_str()).nativeHandle()->bounds;
        const layout::Rect block=app.findFleckNode((std::string("block")+id).c_str()).nativeHandle()->bounds;
        // Compare the same line box, excluding the button border and padding.
        const int w=px(300);
        TextFormatScope font(app.findFleckNode((std::string("button")+id).c_str()).nativeHandle()->resolved_font);
        const int bx=button.left+px(4),by=button.top+(button.bottom-button.top-text_line_height(dpi))/2;
        const int tx=block.left,ty=block.top+px(4);
        const int h=std::min(px(30), button.bottom-px(4)-by);
        check(bx>=0 && tx>=0 && by>=0 && ty>=0 && std::max(bx,tx)+w<=int(width) &&
              std::max(by,ty)+h<=int(height),context+" outside image");
        const float em=(size?size:14)*dpi/96.f;
        // DirectWrite may group the Latin suffix with the Han run. Check that
        // suffix across controls and use a separate Latin row for default hinting.
        const int prefix=latin_only?0:int(em*chinese.size());
        const int ref_width=latin_only?w:prefix;
        const auto mask=reference.coverage(latin_only?latin:chinese,em,ref_width,h);
        int dark=0,partial=0;
        for (int y=0;y<h;++y) for (int x=0;x<w;++x) {
            const int a=255-pixels[4*((by+y)*width+bx+x)];
            const int b=255-pixels[4*((ty+y)*width+tx+x)];
            if (a!=b) throw std::runtime_error(context+" ToggleButton/TextBlock mismatch at "+std::to_string(x)+","+std::to_string(y));
            if (!mask.empty() && x<ref_width) {
                const int expected=mask[y*ref_width+x];
                if (std::abs(a-expected)>2) {
                    const auto glyph=x<prefix?utf8_text::encode(chinese.substr(size_t(x/em),1)):"Latin";
                    throw std::runtime_error(context+" glyph "+glyph+" at "+std::to_string(x)+","+std::to_string(y)+
                        " expected "+std::to_string(expected)+" got "+std::to_string(a));
                }
            }
            if (x>=prefix) {
                dark+=a>=128;
                partial+=a>0 && a<255;
            }
        }
        check(dark>20 && partial>20,context+" missing Latin text or antialiasing");
    }
}
}

int main() {
    try {
        Reference reference;
#ifndef _WIN32
        if (!reference.cjk || !reference.western) {
            std::cout<<"Text rendering requires fonts-noto-cjk and fonts-dejavu-core\n";
            return 77;
        }
#endif
        sunfleck::App app(UI_SOFTWARE,true);
        ui_theme theme{};
        check(ui_theme_init(&theme,0,0)==UI_OK,"Initialize theme");
        theme.gap=8;
        theme.colors[UI_THEME_TEXT]=0;
        theme.colors[UI_THEME_BACKGROUND]=theme.colors[UI_THEME_CARD]=0xffffff;
        app.setTheme(theme);
        app.loadFleck(page());
        app.openWindow();
        for (unsigned dpi:{96u,120u,144u,192u}) verify(app,reference,dpi);
    } catch (const std::exception& error) {
        std::cerr<<error.what()<<'\n';
        return 1;
    }
}
