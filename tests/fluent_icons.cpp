#include <sunfleck/ui.hpp>
#include "../src/fluent_icons.h"
#include "../src/theme.h"
#include "../src/ui_tree.h"
#include "png.h"
#include <algorithm>
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {
void require(bool value, const char* message)
{
    if (!value) throw std::runtime_error(message);
}

void masks()
{
    const auto names = fluent_icons::names();
    require(names.size() >= 100 && std::is_sorted(names.begin(), names.end()) &&
            std::adjacent_find(names.begin(), names.end()) == names.end() &&
            !fluent_icons::contains("stop") && !fluent_icons::contains(""), "Catalog and exact names");
    fluent_icons::Cache cache;
    require(cache.mask("Unknown", 20, 20).empty() &&
            cache.mask("Stop", 32, 20).empty() && cache.mask("Stop", 20, 0).empty() &&
            cache.mask("Stop", 20, 161).empty() && cache.rasterizations() == 0, "Invalid masks are not cached");
    for (unsigned dip : {16, 20}) {
        for (auto name : names) {
            require(fluent_icons::contains(name), "Catalog entry missing");
            const auto mask = cache.mask(name, dip, dip);
            const auto misses = cache.rasterizations();
            require(mask.size() == dip*dip && std::any_of(mask.begin(), mask.end(),
                [](auto a){ return a > 0 && a < 255; }), "Nonempty antialiased mask");
            require(mask.data() == cache.mask(name, dip, dip).data() && cache.rasterizations() == misses,
                    "Repeated lookup should reuse coverage");
        }
        for (unsigned dpi : {48, 96, 120, 144, 192, 768}) {
            const auto side = (dip*dpi+48)/96;
            const auto mask = cache.mask("Stop", dip, side);
            require(mask.size() == side*side && !mask[(side/2)*side+side/2] &&
                    std::any_of(mask.begin(), mask.end(), [](auto a){ return a > 0; }), "Stop counter at target DPI");
        }
    }
    // At 17 pixels the inner contour's top and bottom fall exactly on
    // sample centers. The middle column covers 7, 1, 2 and 7 eighths.
    const auto odd = cache.mask("Stop",16,17);
    require(odd[2*17+8] == 223 && odd[3*17+8] == 32 &&
            odd[13*17+8] == 64 && odd[14*17+8] == 223,
            "Contour endpoints use half-open sample intervals");
    const auto compact = cache.mask("Stop",16,20);
    const auto normal = cache.mask("Stop",20,20);
    require(!std::equal(compact.begin(),compact.end(),normal.begin()), "Different native paths at equal device size");
    fluent_icons::Cache bounded;
    const auto first = bounded.mask("Save",20,20);
    const std::vector<uint8_t> saved(first.begin(),first.end());
    for (unsigned i = 1; i <= fluent_icons::Cache::capacity; ++i) bounded.mask("Save",20,20+i);
    const auto again = bounded.mask("Save",20,20);
    require(std::equal(saved.begin(),saved.end(),again.begin()) &&
            bounded.rasterizations() == fluent_icons::Cache::capacity + 2, "Regenerate evicted coverage");
    require(!fluent_icons::current_cache().rasterizations(), "Catalog reads and isolated caches should not warm the UI thread");
}

void buttons(const char* preview, bool compact)
{
    const int dip = compact ? 16 : 20;
    const auto before = fluent_icons::current_cache().rasterizations();
    sunfleck::App app(UI_SOFTWARE,true);
    auto* host = app.nativeHandle();
    app.loadFleck(R"(<Window xmlns="urn:sunfleck:v1">
      <StackPanel Padding="12" Spacing="8">
        <StackPanel Orientation="Horizontal" Padding="0" Spacing="8">
          <Button Content="New" Icon="New" Appearance="Primary" Width="124"/>
          <Button Content="Save" Icon="Save" Appearance="Secondary" Width="124"/>
          <Button Content="Edit" Icon="Edit" Width="124"/>
          <Button Content="Delete" Icon="Delete" Appearance="Danger" Width="124"/>
        </StackPanel>
        <StackPanel Orientation="Horizontal" Padding="0" Spacing="8">
          <Button Content="Play" Icon="Play" Width="124"/>
          <Button Id="stop" Content="Stop" Icon="Stop" Width="124"/>
          <Button Content="Refresh" Icon="Refresh" Appearance="Subtle" Width="124"/>
          <ToggleButton Text="Pin" Icon="Pin" Width="124" Value="true"/>
        </StackPanel>
        <StackPanel Orientation="Horizontal" Padding="0" Spacing="8">
          <Button Id="solo" Icon="Stop" AccessibleName="Stop"/>
          <ToggleButton Id="toggle" Icon="Pin" AccessibleName="Pin"/>
          <Button Icon="More" AccessibleName="More" IsEnabled="false"/>
          <Button Id="rtl" Content="Back" Icon="Back" FlowDirection="RightToLeft" Width="124"/>
          <Icon Id="standalone" Source="Settings" VerticalAlignment="Center" Foreground="#C04020"/>
          <Icon Source="Calendar" VerticalAlignment="Center"/>
          <Icon Source="Search" VerticalAlignment="Center"/>
          <Button Content="Help" Icon="Help" Appearance="Transparent"/>
        </StackPanel>
      </StackPanel></Window>)");
    require(fluent_icons::current_cache().rasterizations() == before, "Loading Fleck must not rasterize icons");
    app.openWindow();
    const auto node = [&](const char* id) { return app.findFleckNode(id).nativeHandle(); };
    for (int dpi : {96, 120, 144, 192}) {
        const auto px = [&](int value){return (value*dpi+48)/96;};
        require(ui_host_resize(host, px(576), px(compact ? 156 : 180), dpi) == UI_OK, "Resize preview");
        for (bool dark : {false,true}) {
            require(ui_app_set_builtin_theme(host,UI_BUILTIN_FLUENT_2,dark,compact) == UI_OK, "Fluent palette");
            const auto misses = fluent_icons::current_cache().rasterizations();
            app.poll(0);
            uint32_t width = 0, height = 0;
            const auto* pixels = ui_host_pixels(host,&width,&height);
            require(pixels && (!dark || misses == fluent_icons::current_cache().rasterizations()),
                    "Changing theme must reuse masks");
            for (const char* id : {"solo", "toggle"}) {
                const auto square = node(id)->visible;
                require(square.right-square.left == px(compact ? 28 : 36) && square.bottom-square.top == square.right-square.left,
                        "Icon-only command is square");
            }
            const auto mark = node("standalone")->visible;
            require(mark.right-mark.left == px(dip) && mark.bottom-mark.top == px(dip), "Natural Icon dimensions");
            const auto button = node("stop")->visible, text = node("stop")->text_bounds;
            const int left = text.left-px(compact ? 4 : 6)-px(dip);
            require(text.right > text.left && std::abs(left+text.right-button.left-button.right)<=2,
                    "Center icon, spacing and text as a group");
            const auto rtl = node("rtl")->visible, rtl_text = node("rtl")->text_bounds;
            require(std::abs(rtl_text.left+rtl_text.right+px(dip)+px(compact ? 4 : 6)-rtl.left-rtl.right)<=2,
                    "RTL places the icon at the leading right edge");
            const int top = button.top+(button.bottom-button.top-px(dip))/2;
            require(mark.left >= 0 && mark.top >= 0 && mark.right <= int(width) && mark.bottom <= int(height) &&
                    left >= 0 && top >= 0 && left+px(dip) <= int(width) && top+px(dip) <= int(height),
                    "Images fit in the viewport");
            const auto tint = theme_rgb(builtin_palette(UI_BUILTIN_FLUENT_2,dark,compact).colors[UI_THEME_TEXT]);
            const auto pixel = [&](int x,int y){return pixels+4*(width*y+x);};
            const auto center = pixel(left+px(dip)/2,top+px(dip)/2);
            const int distance = std::abs(int(center[0])-tint[0]);
            bool tinted = false, painted = false;
            for (int y = 0; y < px(dip); ++y) {
                for (int x = 0; x < px(dip); ++x) {
                    painted |= 2*std::abs(int(pixel(left+x,top+y)[0])-tint[0]) < distance;
                    const auto* p = pixel(mark.left+x,mark.top+y);
                    tinted |= p[0] > p[1]+75 && p[1] > p[2];
                }
            }
            require(tinted && painted, "Icon uses Foreground and Button.Icon shares the active text tint");
            if (preview && dpi == 192) {
                const auto file = std::string(preview)+"-"+std::to_string(dip)+(dark ? "-dark.png" : "-light.png");
                require(test_png::save_png(file.c_str(),pixels,width,height), "Write preview PNG");
            }
        }
    }
}

void resources()
{
    sunfleck::App app(UI_SOFTWARE,true);
    auto* host = app.nativeHandle();
    app.loadFleck(R"(<Window xmlns="urn:sunfleck:v1">
        <Window.Resources><ResourceDictionary>
          <ResourceDictionary.MergedDictionaries><ResourceDictionary Source="sunfleck:Standard"/></ResourceDictionary.MergedDictionaries>
        </ResourceDictionary></Window.Resources>
        <StackPanel Orientation="Horizontal">
          <Icon Id="standalone" Source="app:Brand" VerticalAlignment="Center"/>
          <Button Id="brand" Icon="app:Brand" AccessibleName="Brand"/>
          <Button Id="dynamic" Content="Configuration"/>
          <Button Id="primary" Style="SfAction" Content="Configuration"/>
        </StackPanel>
      </Window>)");
    const auto node = [&](const char* id){return app.findFleckNode(id).nativeHandle();};
    const auto extent = [&](const char* id){const auto b=node(id)->bounds; return b.right-b.left;};
    app.openWindow();
    require(ui_host_resize(host,800,96,96)==UI_OK,"Viewport");
    for (const uint8_t red : {111,217}) {
        const uint8_t brand[]{red,17,81,255};
        require(ui_app_register_image_rgba(host,"app:Brand",brand,1,1)==UI_OK,"Register or replace application artwork");
        app.poll(0);
        uint32_t width = 0, height = 0;
        const auto* pixels = ui_host_pixels(host,&width,&height);
        for (const auto* id : {"standalone","brand"}) {
            const auto box = node(id)->visible;
            const auto* p = pixels+4*(width*((box.top+box.bottom)/2)+(box.left+box.right)/2);
            require(std::equal(brand,brand+4,p), "Application artwork keeps its own color");
        }
    }
    for (const char* id : {"dynamic","primary"}) {
        const auto old = extent(id);
        ui_binding_value symbol{UI_VALUE_STRING};
        symbol.string = "Save";
        require(ui_node_set_property(node(id),UI_PROPERTY_ICON,&symbol)==UI_OK, "Set Icon");
        app.poll(0);
        require(extent(id)>=old+25,"Adding an icon invalidates native and templated measures");
        symbol.string = "Unknown";
        require(ui_node_set_property(node(id),UI_PROPERTY_ICON,&symbol)!=UI_OK && node(id)->icon_name=="Save",
                "Reject unknown names without corrupting the previous value");
        require(ui_node_clear_property(node(id),UI_PROPERTY_ICON)==UI_OK, "Clear Icon");
        app.poll(0);
        require(extent(id)==old, "Remove icon and gap together");
    }
    ui_binding_value symbol{UI_VALUE_STRING};
    symbol.string = "app:";
    require(ui_node_set_property(node("standalone"),UI_PROPERTY_SOURCE,&symbol)!=UI_OK, "Missing application key");
    // Legacy UI_ICON accepts pixels and reserves the same slot as UI_IMAGE.
    // Switching between this path and a named glyph must remeasure both ways.
    const uint8_t legacy[]{12,34,56,255};
    auto* standalone = node("standalone");
    require(ui_node_set_image_rgba(standalone,legacy,1,1)==UI_OK, "Set legacy Icon bitmap");
    app.poll(0);
    require(standalone->icon_name.empty() && extent("standalone")==40, "Restore legacy bitmap width");
    symbol.string = "Save";
    require(ui_node_set_property(standalone,UI_PROPERTY_SOURCE,&symbol)==UI_OK,"Replace bitmap with named icon");
    app.poll(0);
    require(extent("standalone")==20, "Restore named icon width");
}
}

int main(int argc, char** argv)
{
    try {
        masks();
        buttons(argc > 1 ? argv[1] : nullptr, false);
        buttons(argc > 1 ? argv[1] : nullptr, true);
        resources();
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
