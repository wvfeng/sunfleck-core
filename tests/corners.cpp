#include <sunfleck/ui.hpp>
#include "../src/ui_tree.h"
#include "../src/fleck.h"
#include <iostream>

static void check(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}
static ui_binding_value mode(ui_corner_mode m) {
    ui_binding_value v{}; v.kind = UI_VALUE_ENUM; v.integer = m; return v;
}
static void formula() {
    using sunfleck::resolve_corner_radius;
    for (auto [d, expected] : {std::pair{0.,12.}, {5.,7.}, {6.,6.}, {15.,6.}, {19.5,9.}, {24.,12.}, {30.,12.}})
        check(resolve_corner_radius(12,12,d,UI_CORNER_ADAPTIVE) == expected, "Adaptive intervals");
    check(resolve_corner_radius(12,4,18,UI_CORNER_CONCENTRIC) == 0, "Strict radius floor");
    check(resolve_corner_radius(0,4,0,UI_CORNER_ADAPTIVE) == 4, "No rounded parent");
    check(resolve_corner_radius(12,4,1,UI_CORNER_FIXED) == 4, "Fixed");
}
static void policies(bool binary) {
    const std::string xml = R"(<Window xmlns="urn:sunfleck:v1" CornerMode="Fixed">
      <StackPanel>
        <Border Id="card" CornerRadius="16" Padding="4">
          <StackPanel Spacing="4" ChildCornerMode="Adaptive">
            <TextBox Id="first"/>
            <TextBox Id="middle" CornerRadius="0"/>
            <TextBox Id="last" CornerMode="Fixed"/>
          </StackPanel>
        </Border>
        <Border CornerRadius="16" BorderThickness="1" Padding="3"><TextBox Id="child"/></Border>
        <Border CornerRadius="16" Padding="4">
          <StackPanel ChildCornerMode="Adaptive" RenderTransform="1,0,0,1,6,0">
            <TextBox Id="shifted"/>
          </StackPanel>
        </Border>
        <Border CornerRadius="16" Padding="4" ChildCornerMode="Adaptive"><StackPanel><TextBox Id="deep"/></StackPanel></Border>
      </StackPanel>
    </Window>)";
    sunfleck::App app(UI_SOFTWARE,true);
    app.setCornerMode(UI_CORNER_ADAPTIVE);
    if (binary) {
        fleck::Page page; ui_fleck_diagnostic d{};
        check(fleck::parse(xml,page,d), d.message);
        auto bytes = fleck::compile_resource(page);
        check(ui_app_load_fleck_resource(app.nativeHandle(),bytes.data(),bytes.size(),&d)==UI_OK,d.message);
    } else app.loadFleck(xml);
    app.openWindow();
    auto first = app.findFleckNode("first"), last = app.findFleckNode("last"), child = app.findFleckNode("child");
    auto radius = [&](const char* id) { return app.findFleckNode(id).nativeHandle()->painted_corners.radius; };
    for (auto dpi : {96u, 144u, 192u}) {
        check(ui_host_resize(app.nativeHandle(),800,800,dpi)==UI_OK,"Resize");
        app.poll(0);
        check(radius("first")==corners::Radii{12,12,4,4},"First row corners");
        check(radius("middle")==corners::Radii{},"Explicit zero");
        check(radius("shifted")==corners::Radii{4,4,4,4},"Transformed stack excludes border geometry");
        check(radius("last")==corners::Radii{4,4,4,4},"Fixed control");
        check(radius("child")[0]==4 && radius("deep")[0]==4,"Window overrides app, scope ends");
    }
    const auto old = first.nativeHandle()->bounds;
    last.clearProperty(UI_PROPERTY_CORNER_MODE);
    child.setPropertyValue(UI_PROPERTY_CORNER_MODE,mode(UI_CORNER_CONCENTRIC));
    double r[]{0,1,2,3};
    ui_binding_value v{}; v.kind=UI_VALUE_CORNER_RADIUS; v.geometry=r;
    first.setPropertyValue(UI_PROPERTY_CORNER_RADIUS,v);
    app.poll(0);
    check(radius("first")==corners::Radii{0,1,2,3},"Local asymmetric corners");
    check(radius("last")==corners::Radii{4,4,12,12},"Last row after clear");
    check(radius("child")[0]==12,"Stroke counted once");
    first.clearProperty(UI_PROPERTY_CORNER_RADIUS);
    app.poll(0);
    check(radius("first")[0]==12 && first.nativeHandle()->bounds.left==old.left,"Clear and stable layout");
    check(first.propertyValue(UI_PROPERTY_CORNER_RADIUS).geometry[0]==0,"Do not write back");
    auto snapshot = app.debugSnapshot();
    check(snapshot.find(R"("policySource":"Parent.ChildCornerMode")")!=std::string::npos &&
          snapshot.find(R"("effectiveValue":[12,12,4,4])")!=std::string::npos,"Inspector");
}
static void theme() {
    sunfleck::App app(UI_SOFTWARE,true);
    app.loadFleck(R"(<Window xmlns="urn:sunfleck:v1"><StackPanel><Border Id="frame" Padding="4"><StackPanel Spacing="4">
      <Button Id="action" Content="Apply"/><TextBox Id="editor"/>
    </StackPanel></Border></StackPanel></Window>)");
    app.openWindow(); app.poll(0);
    auto node = app.findFleckNode("editor").nativeHandle();
    check(node->painted_corners.radius[3]==4, "Legacy default");
    const std::string xml=R"(<Theme Version="1" Base="Material3"><Resource Key="card_radius" Value="16"/><Resource Key="card.child_corner_mode" Value="Adaptive"/></Theme>)";
    ui_fleck_diagnostic d{};
    check(ui_app_load_theme(app.nativeHandle(),xml.c_str(),xml.size(),&d)==UI_OK,d.message);
    app.poll(0);
    check(app.findFleckNode("frame").nativeHandle()->painted_corners.radius[0]==16, "Theme frame radius");
    check(node->painted_corners.radius[3]==12, "Theme policy");
    auto button=app.findFleckNode("action").nativeHandle();
    check(button->painted_corners.radius[0]==(button->bounds.bottom-button->bounds.top)/2,"Preserve capsule");
    app.setCornerMode(UI_CORNER_FIXED); app.poll(0);
    check(node->painted_corners.radius[3]==8, "App overrides theme");
    app.setTheme(UI_BUILTIN_RADIX); app.poll(0);
    check(app.cornerMode()==UI_CORNER_FIXED && node->painted_corners.radius[3]==6, "Theme switch");
    check(app.findFleckNode("frame").nativeHandle()->painted_corners.radius[0]==0, "Plain border after theme switch");
    check(ui_app_load_theme(app.nativeHandle(),xml.c_str(),xml.size(),&d)==UI_OK,d.message);
    app.poll(0);
    check(node->painted_corners.radius[3]==8, "App policy retained on theme reload");
    app.setCornerMode(UI_CORNER_ADAPTIVE); app.poll(0);
    check(node->painted_corners.radius[3]==12, "App policy repaint");
    auto invalid=mode(UI_CORNER_FIXED); invalid.integer=4;
    check(ui_node_set_property(node,UI_PROPERTY_CORNER_MODE,&invalid)==UI_ERROR_INVALID_ARGUMENT,"Reject invalid mode");
}
static void popup_and_pixels() {
    sunfleck::App app(UI_SOFTWARE,true);
    const std::string xml=R"(<Theme Version="1" Base="SunfleckLite">
        <Resource Key="popup_radius" Value="16"/>
        <Resource Key="popup.child_corner_mode" Value="Adaptive"/>
    </Theme>)";
    ui_fleck_diagnostic d{};
    check(ui_app_load_theme(app.nativeHandle(),xml.data(),xml.size(),&d)==UI_OK,d.message);
    app.loadFleck(R"(<Window xmlns="urn:sunfleck:v1"><StackPanel>
        <Popup Id="menu" Value="1"><TextBox Id="top"/><TextBox Id="bottom"/></Popup>
    </StackPanel></Window>)");
    app.openWindow();
    check(ui_host_resize(app.nativeHandle(),640,360,96)==UI_OK,"Popup resize");
    app.poll(0);
    auto top=app.findFleckNode("top").nativeHandle(), bottom=app.findFleckNode("bottom").nativeHandle();
    check(top->painted_corners.radius == corners::Radii{11,11,4,4}, "Popup top edge");
    check(bottom->painted_corners.radius == corners::Radii{4,4,4,4}, "Preserve unequal popup offsets");
    const auto previous=bottom->bounds;
    app.setCornerMode(UI_CORNER_FIXED);
    app.poll(0);
    check(top->painted_corners.radius[0]==4 && previous.bottom==bottom->bounds.bottom, "Popup fixed layout");
    std::vector<FillRectCommand> commands;
    layout::Rect area{0,0,41,31};
    drawing::rounded(commands,area,area,{1,2,3,255},std::array<int,4>{12,0,0,12});
    std::vector<uint8_t> pixels;
    rasterize(pixels,41,31,commands);
    auto alpha=[&](int x,int y) { return pixels[4*(y*41+x)+3]; };
    check(!alpha(0,0) && alpha(40,0)==255 && alpha(40,30)==255 && !alpha(0,30), "Four corner coverage");
    for (int y=0;y<31;++y) check(alpha(20,y)==255,"No quadrant seam");

    ui_node input(nullptr,UI_TEXT_BOX);
    auto shape=builtin_themes[UI_BUILTIN_RADIX].shape;
    const auto palette=builtin_palette(UI_BUILTIN_RADIX,false,false);
    std::vector<ui_node*> interactive, scrollable;
    auto paint=[&](ui_corner_mode m) {
        input.corner_mode=m;
        commands.clear();
        render_tree(input,area,palette,shape,96,&input,true,false,nullptr,nullptr,commands,interactive,scrollable);
        rasterize(pixels,41,31,commands);
        return pixels;
    };
    const auto fixed=paint(UI_CORNER_FIXED);
    check(paint(UI_CORNER_INHERIT)==fixed, "Legacy focus pixels");
    const auto concentric=paint(UI_CORNER_CONCENTRIC);
    check(concentric!=fixed && paint(UI_CORNER_ADAPTIVE)==concentric, "Inset focus ring uses concentric corners");
}
static void frame_pixels() {
    FramePixels surface;
    std::vector<uint8_t> expected;
    for (auto order : {PixelOrder::Rgba, PixelOrder::Bgra}) {
        for (int width : {17, 17, 8, 39}) {
            std::vector<FillRectCommand> frame{{-1,-1,width,13,{15,25,200,255}}, {2,2,9,7,{251,4,11,128}}};
            const auto compare = [&] {
                rasterize(expected,width,13,frame,order);
                surface.render(width,13,frame,order);
                check(surface.size() == expected.size() && std::equal(expected.begin(),expected.end(),surface.data()),
                      "Frame clear and rectangle compositing must match the byte rasterizer");
            };
            compare();
            frame[0].color[3] = 112;
            compare();
            frame[0].color[3] = 255;
            frame[0].top = 1;
            compare();
            frame.clear();
            compare();
        }
    }
}

int main() {
    try { frame_pixels(); formula(); policies(false); policies(true); theme(); popup_and_pixels(); }
    catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
