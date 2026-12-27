#include <sunfleck/ui.hpp>
#include <sunfleck/property_model.hpp>
#include "../src/ui_tree.h"
#include "../src/fleck.h"
#include "../src/dock.h"
#include "../src/dwrite_text.h"
#include <iostream>
#include <cmath>
#include <limits>

static void require(bool value, const char* message) { if (!value) throw std::runtime_error(message); }
static void retired_node_kinds() {
    static_assert(UI_BUTTON == 6 && UI_WRAP_PANEL == 24 && UI_TOGGLE_BUTTON == 31);
    sunfleck::App app(UI_SOFTWARE,true);

    fleck::Page page;
    ui_fleck_diagnostic diagnostic{};
    require(fleck::parse("<Window xmlns='urn:sunfleck:v1'><ToggleButton Id='toggle'/></Window>",page,diagnostic),
            diagnostic.message);
    const auto valid = fleck::compile_resource(page);
    for (int slot : {5,23,29,30}) {
        const auto retired = static_cast<ui_node_kind>(slot);
        ui_node* node = nullptr;
        require(ui_node_create(app.nativeHandle(),retired,&node)==UI_ERROR_INVALID_ARGUMENT && !node,
                "Retired control cannot be created");
        page.root.kind = retired;
        const auto obsolete = fleck::compile_resource(page);
        require(ui_app_load_fleck_resource(app.nativeHandle(),obsolete.data(),obsolete.size(),&diagnostic)!=UI_OK,
                "Retired binary kind must not alias another control");
    }
    require(ui_app_load_fleck_resource(app.nativeHandle(),valid.data(),valid.size(),&diagnostic)==UI_OK,
            diagnostic.message);
    require(app.findFleckNode("toggle").nativeHandle()->kind==UI_TOGGLE_BUTTON,"ToggleButton keeps its kind");
}

static void compact_text_ink() {
    sunfleck::App app(UI_SOFTWARE,true);
    app.loadFleck("<Window xmlns='urn:sunfleck:v1'><StackPanel Padding='0' Spacing='0'>"
                  "<TextBlock Id='compact' Height='22' FontSize='14' Text='Agypq 68% 正在上传'/>"
                  "<TextBlock Id='reference' Height='48' FontSize='14' Text='Agypq 68% 正在上传'/>"
                  "<TextBlock Id='heading' Height='34' FontSize='21' FontWeight='SemiBold' Text='操作与输入 Agypq'/>"
                  "<TextBlock Id='large' Height='64' FontSize='21' FontWeight='SemiBold' Text='操作与输入 Agypq'/>"
                  "</StackPanel></Window>");
    app.openWindow();
    for (unsigned dpi : {96u,120u,144u,192u}) {
        require(ui_host_resize(app.nativeHandle(),640,420,dpi)==UI_OK,"Resize compact text");
        app.poll(0);
        uint32_t width=0, height=0;
        const auto* pixels=ui_host_pixels(app.nativeHandle(),&width,&height);
        require(pixels && width==640 && height==420,"Compact text raster");
        // Count occupied scanlines rather than comparing absolute positions or font-specific goldens.
        const auto ink_rows=[&](const char* id) {
            const auto box=app.findFleckNode(id).nativeHandle()->bounds;
            int rows=0;
            for (int y=box.top; y<box.bottom; ++y) {
                const auto* row=pixels+4*size_t(y)*width;
                const auto* blank=row+4*(box.right-1);
                for (int x=box.left; x<box.right; ++x) {
                    if (std::abs(int(row[4*x])-int(*blank))>8) {
                        ++rows;
                        break;
                    }
                }
            }
            return rows;
        };
        const auto reference=ink_rows("reference"), large=ink_rows("large");
        require(reference>0 && ink_rows("compact")==reference,"Compact body preserves descenders");
        require(large>0 && ink_rows("heading")==large,"Compact heading preserves descenders");
    }
}

static void control_options_and_rendering() {
    const char* document =
        "<Window xmlns='urn:sunfleck:v1'><StackPanel Spacing='0' Padding='0'>"
        "<Dialog Id='modal' OverlayOpacity='0.5'><Button Content='OK'/></Dialog>"
        "<SpinBox Id='step' Value='12' Width='150' Height='36'/>"
        "<InfoBar Id='notice' Severity='Success' Text='Done'/>"
        "<TextBlock Id='copy' IsTextSelectionEnabled='true' Text='copy me'/>"
        "<Line Id='segment' X1='8' Y1='40' X2='104' Y2='40' Stroke='#1277A1' Width='120' Height='48'/>"
        "</StackPanel></Window>";
    fleck::Page page;
    ui_fleck_diagnostic diagnostic{};
    require(fleck::parse(document,page,diagnostic),diagnostic.message);
    const auto binary=fleck::compile_resource(page);
    sunfleck::App app(UI_SOFTWARE,true);
    auto* host=app.nativeHandle();
    require(ui_app_load_fleck_resource(host,binary.data(),binary.size(),&diagnostic)==UI_OK,diagnostic.message);
    app.openWindow();
    require(ui_host_resize(host,480,360,96)==UI_OK,"Resize control samples");
    app.poll(0);
    const auto find=[&](const char* id){ return app.findFleckNode(id).nativeHandle(); };
    auto* modal=find("modal");
    auto* notice=find("notice");
    auto* line=find("segment");
    auto* step=find("step");
    require(modal->overlay_opacity==.5 && notice->severity==UI_INFO_SUCCESS && find("copy")->text_selectable,
            "Compiled control properties");
    require(line->line_coordinates[0]==8 && line->line_coordinates[3]==40,"Compiled endpoints");
    require(ui_dialog_set_overlay_opacity(modal,1.1)==UI_ERROR_INVALID_ARGUMENT &&
            ui_dialog_set_overlay_opacity(modal,-.1)==UI_ERROR_INVALID_ARGUMENT &&
            ui_line_set_coordinate(line,UI_LINE_X2,std::numeric_limits<double>::infinity())==UI_ERROR_INVALID_ARGUMENT &&
            ui_info_bar_set_severity(step,UI_INFO_ERROR)==UI_ERROR_INVALID_ARGUMENT,"Control validation");

    const auto adjust=[&](int offset,int expected) {
        const int x=step->bounds.left+offset, y=step->bounds.top+18;
        require(ui_host_pointer(host,UI_POINTER_DOWN,x,y)==UI_OK,"Stepper pointer down");
        require(ui_host_pointer(host,UI_POINTER_UP,x,y)==UI_OK,"Stepper pointer up");
        app.poll(0);
        require(step->value==unsigned(expected),"Stepper buttons and inert number");
    };
    adjust(20,11);
    adjust(75,11);
    adjust(130,12);
    const auto sample=[&](int x,int y) {
        app.poll(0);
        uint32_t width=0,height=0;
        const auto* rgba=ui_host_pixels(host,&width,&height);
        require(rgba && unsigned(x)<width && unsigned(y)<height,"Read rendered sample");
        return int(rgba[4*(width*y+x)]);
    };
    const int x=line->bounds.left+56, y=line->bounds.top+40;
    const int on_line=sample(x,y);
    require(ui_line_set_coordinate(line,UI_LINE_Y2,8)==UI_OK && sample(x,y)!=on_line,"Endpoint moves stroke");
    require(ui_node_set_value(modal,1)==UI_OK,"Show dialog");
    const int half=sample(60,280);
    require(ui_dialog_set_overlay_opacity(modal,0)==UI_OK,"Clear scrim");
    const int clear=sample(60,280);
    adjust(130,12);
    require(ui_dialog_set_overlay_opacity(modal,1)==UI_OK,"Restore theme scrim");
    const int full=sample(60,280);
    require(full!=clear && std::abs(2*half-clear-full)<=2,"Only scrim alpha changes");
    for (const auto* bad : {"<Dialog OverlayOpacity='1.2'/>","<Line X1='bad'/>","<InfoBar Severity='Other'/>",
                            "<TextBlock IsTextSelectionEnabled='wrong'/>"}) {
        fleck::Page invalid;
        const std::string source=std::string("<Window xmlns='urn:sunfleck:v1'>")+bad+"</Window>";
        require(!fleck::parse(source,invalid,diagnostic),"Reject invalid control option");
    }
}

static void hosted_combo_and_spinner() {
    sunfleck::App app(UI_SOFTWARE,true);
    app.loadFleck("<Window xmlns='urn:sunfleck:v1'><Grid>"
                  "<ComboBox Id='combo' Height='36' Width='200' VerticalAlignment='Center'>"
                  "<ListItem Text='A'/><ListItem Text='B'/><ListItem Id='last' Text='C'/></ComboBox>"
                  "<Spinner Id='spinner' Width='32' Height='32' VerticalAlignment='Top'/>"
                  "</Grid></Window>");
    auto* host=app.nativeHandle();
    app.openWindow();
    require(ui_host_resize(host,480,460,96)==UI_OK,"Resize hosted controls");
    require(ui_app_advance_animation_clock(host,0)==UI_OK,"Freeze animation clock");
    app.poll(0);
    app.poll(0);
    auto* spinner=app.findFleckNode("spinner").nativeHandle();
    const auto initial=spinner->value;
    require(ui_app_advance_animation_clock(host,100)==UI_OK,"Advance spinner");
    app.poll(0);
    require(spinner->value==(initial+1)%8,"Hosted spinner advances on each tick");
    require(ui_app_set_reduced_motion(host,1)==UI_OK,"Reduce motion");
    app.poll(0);
    require(ui_app_advance_animation_clock(host,100)==UI_OK,"Advance reduced motion");
    app.poll(0);
    require(spinner->value==0,"Reduced motion holds spinner still");
    auto* combo=app.findFleckNode("combo").nativeHandle();
    const auto field=combo->bounds;
    const auto click=[&](auto box) {
        const int x=(box.left+box.right)/2, y=(box.top+box.bottom)/2;
        require(ui_host_pointer(host,UI_POINTER_DOWN,x,y)==UI_OK,"Pointer down");
        require(ui_host_pointer(host,UI_POINTER_UP,x,y)==UI_OK,"Pointer up");
        app.poll(0);
    };
    click(field);
    const auto last=app.findFleckNode("last").nativeHandle()->visible;
    require(combo->bounds.top==field.top && combo->bounds.bottom==field.bottom,"Combo keeps field bounds");
    require(last.top>=field.bottom && last.bottom>last.top,"Dropdown fits the last option");
    click(last);
    require(combo->value==2,"Select last option");
}

static void grid_layers() {
    sunfleck::App app(UI_SOFTWARE,true);
    app.loadFleck("<Window xmlns='urn:sunfleck:v1'><Grid Id='layers' Padding='0'>"
                  "<ProgressBar Id='progress' Value='65'/><TextBlock Id='caption' Text='65%'/>"
                  "</Grid></Window>");
    app.openWindow();
    for (unsigned dpi : {96u,144u,192u}) {
        require(ui_host_resize(app.nativeHandle(),600,300,dpi)==UI_OK,"Layered Grid resize");
        app.poll(0);
        const auto grid = app.findFleckNode("layers").nativeHandle()->bounds;
        require(grid.right>grid.left && grid.bottom>grid.top,"Grid has visible bounds");
        for (const char* id : {"progress","caption"}) {
            const auto child = app.findFleckNode(id).nativeHandle()->bounds;
            require(child.left==grid.left && child.top==grid.top &&
                    child.right==grid.right && child.bottom==grid.bottom,"Default Grid layers share one cell");
        }
    }
}

static void grid_tracks() {
    const std::string xml = "<Window xmlns='urn:sunfleck:v1'><Grid Id='grid' RowDefinitions='20,*' ColumnDefinitions='Auto,2*,*' Padding='0' Spacing='2'><Border Id='auto' Width='30' Height='20'/><Border Id='span' Grid.Row='1' Grid.Column='1' Grid.ColumnSpan='2'/></Grid></Window>";
    fleck::Page page; ui_fleck_diagnostic diagnostic{};
    require(fleck::parse(xml,page,diagnostic),diagnostic.message);
    const auto resource = fleck::compile_resource(page);
    for (bool binary : {false,true}) {
        sunfleck::App app(UI_SOFTWARE,true);
        if (binary) require(ui_app_load_fleck_resource(app.nativeHandle(),resource.data(),resource.size(),&diagnostic)==UI_OK,diagnostic.message);
        else app.loadFleck(xml);
        app.openWindow();
        auto grid = app.findFleckNode("grid"), span = app.findFleckNode("span");
        for (unsigned dpi : {96u,144u,192u}) {
            require(ui_host_resize(app.nativeHandle(),600,300,dpi)==UI_OK,"Grid resize");
            app.poll(0);
            const auto bounds = grid.nativeHandle()->bounds, cell = span.nativeHandle()->bounds;
            require(cell.left==bounds.left+int(32*dpi/96) && cell.top==bounds.top+int(22*dpi/96) &&
                    cell.right==bounds.right && cell.bottom==bounds.bottom,"2D grid auto, star and span geometry");
        }
        grid.setGridTracks({{UI_GRID_STAR,1}},{{UI_GRID_PIXELS,16},{UI_GRID_STAR,1}});
        span.setGridCell(0,1);
        app.poll(0);
        require(span.nativeHandle()->bounds.left-grid.nativeHandle()->bounds.left==36,"Code updates remeasure Grid");
        const ui_grid_track invalid{UI_GRID_STAR,0};
        require(ui_grid_set_tracks(grid.nativeHandle(),nullptr,0,&invalid,1)==UI_ERROR_INVALID_ARGUMENT &&
                grid.nativeHandle()->grid.columns.size()==2,"Invalid tracks preserve both axes");
    }
}
static void content_tabs() {
    const std::string xml = R"(<Window xmlns="urn:sunfleck:v1" Width="900" Height="300">
      <StackPanel Spacing="0">
        <TabView Id="tabs" IsEqualWidth="false" Spacing="4">
          <TabItem Id="one" Text="详情"><Button Id="inside" Content="OK"/></TabItem>
          <TabItem Id="two" Text="Long configuration title" FontSize="22"/>
          <TabItem Id="gone" Text="Hidden" Visibility="Collapsed"/>
          <TabItem Id="three" Text="Logs" Width="52"/>
        </TabView>
        <TabView Id="old"><TabItem Id="x" Text="X"/><TabItem Id="y" Text="Long title"/></TabView>
      </StackPanel>
    </Window>)";
    fleck::Page page;
    ui_fleck_diagnostic diagnostic{};
    require(fleck::parse(xml,page,diagnostic),diagnostic.message);
    const auto compiled = fleck::compile_resource(page);
    for (bool binary : {false,true}) {
        sunfleck::App app(UI_SOFTWARE,true);
        if (binary) require(ui_app_load_fleck_resource(app.nativeHandle(),compiled.data(),compiled.size(),&diagnostic)==UI_OK,diagnostic.message);
        else app.loadFleck(xml);
        app.openWindow();
        auto tabs=app.findFleckNode("tabs");
        auto* a=app.findFleckNode("one").nativeHandle();
        auto* b=app.findFleckNode("two").nativeHandle();
        auto* c=app.findFleckNode("three").nativeHandle();
        const auto width=[](ui_node* n) { return n->visible.right-n->visible.left; };
        const auto resize=[&](int w,unsigned dpi) {
            require(ui_host_resize(app.nativeHandle(),w,480,dpi)==UI_OK,"Tab resize");
            app.poll(0);
        };
        for (unsigned dpi : {96u,120u,144u,192u}) {
            resize(1400,dpi);
            require(!tabs.nativeHandle()->equal_width && app.findFleckNode("old").nativeHandle()->equal_width &&
                std::abs(width(app.findFleckNode("x").nativeHandle())-width(app.findFleckNode("y").nativeHandle()))<=1,
                "TabView preserves equal headers by default");
            require(width(a)>0 && width(a)<width(b) && width(c)==int(52*dpi/96) &&
                c->bounds.right<tabs.nativeHandle()->bounds.right,"Content headers use intrinsic or explicit widths");
            const int original=width(a);
            resize(210*dpi/96,dpi);
            require(width(a)>0 && width(a)<=original+1 && width(b)>0 && width(c)==int(52*dpi/96) &&
                a->visible.right<=b->visible.left && b->visible.right<=c->visible.left &&
                c->visible.right<=tabs.nativeHandle()->bounds.right,"Narrow header slots stay ordered and clipped");
            require(app.findFleckNode("inside").nativeHandle()->bounds.top >= a->bounds.bottom,
                    "Large title leaves space for selected content");
            const int x=(b->visible.left+b->visible.right)/2, y=(b->visible.top+b->visible.bottom)/2;
            require(ui_host_pointer(app.nativeHandle(),UI_POINTER_DOWN,x,y)==UI_OK &&
                ui_host_pointer(app.nativeHandle(),UI_POINTER_UP,x,y)==UI_OK,"Tab click");
            app.poll(0);
            require(tabs.value()==1,"Clipped header invokes original tab");
            tabs.setValue(0);
            resize(1400,dpi);
            app.findFleckNode("one").setText("Details and properties"); app.poll(0);
            require(width(a)>original,"Relocalizing a tab updates the header cache");
            app.findFleckNode("one").setText("详情");
        }
        tabs.clearProperty(UI_PROPERTY_IS_EQUAL_WIDTH);
        app.poll(0);
        require(tabs.nativeHandle()->equal_width,"Tab reset restores type-specific default");
    }
}

static void shared_grid_sizes() {
    const std::string xml = "<Window xmlns='urn:sunfleck:v1'><StackPanel Spacing='0'>"
        "<Grid Id='first' ColumnDefinitions='Auto@Label,*' RowDefinitions='Auto@Field' Spacing='0'><Border Width='18' Height='10'/><Border Id='one' Grid.Column='1'/></Grid>"
        "<Grid Id='second' ColumnDefinitions='Auto@Label,*' RowDefinitions='Auto@Field' Spacing='0'><Border Id='wide' Width='42.5' Height='21'/><Border Id='two' Grid.Column='1'/></Grid>"
        "</StackPanel></Window>";
    fleck::Page page;
    ui_fleck_diagnostic diagnostic{};
    require(fleck::parse(xml, page, diagnostic), diagnostic.message);
    const auto resource = fleck::compile_resource(page);
    for (bool binary : {false, true}) {
        sunfleck::App app(UI_SOFTWARE, true);
        if (binary) require(ui_app_load_fleck_resource(app.nativeHandle(), resource.data(), resource.size(), &diagnostic) == UI_OK, diagnostic.message);
        else app.loadFleck(xml);
        app.openWindow();
        auto first = app.findFleckNode("first"), second = app.findFleckNode("second");
        auto one = app.findFleckNode("one"), two = app.findFleckNode("two");
        for (unsigned dpi : {96u,144u,192u}) {
            require(ui_host_resize(app.nativeHandle(),600,300,dpi) == UI_OK, "Shared grid resize");
            app.poll(0);
            auto bounds = one.nativeHandle()->layout_cache.arranged;
            require(bounds.left - first.nativeHandle()->bounds.left == 42.5*dpi/96 &&
                    bounds.left == two.nativeHandle()->layout_cache.arranged.left, "Shared column uses largest member");
            require(bounds.bottom - bounds.top == 21.*dpi/96, "Shared row uses largest member");
        }
        const auto rev = first.nativeHandle()->layout_cache.invalidations;
        const auto work = first.nativeHandle()->layout_cache.measures;
        one.setEnabled(false); app.poll(0);
        one.setEnabled(true); app.poll(0);
        require(first.nativeHandle()->layout_cache.invalidations==rev &&
            first.nativeHandle()->layout_cache.measures==work,"Appearance changes reuse shared Grid measurements");
        const auto snapshot = app.debugSnapshot();
        require(snapshot.find("\"constraintWidthPx\":")!=std::string::npos &&
                snapshot.find("\"naturalWidthPx\":")!=std::string::npos &&
                snapshot.find("\"slotPx\":[")!=std::string::npos &&
                first.nativeHandle()->layout_cache.measures==work, "Inspector must not cause measurement");
        app.findFleckNode("wide").setWidth(49);
        app.poll(0);
        require(one.nativeHandle()->bounds.left-first.nativeHandle()->bounds.left==98,"Changed member expands group");
        ui_binding_value hide{}; hide.kind=UI_VALUE_ENUM; hide.integer=UI_COLLAPSED;
        second.setPropertyValue(UI_PROPERTY_VISIBILITY,hide);
        app.poll(0);
        require(one.nativeHandle()->bounds.left-first.nativeHandle()->bounds.left==36,"Collapsed member releases space");
        second.clearProperty(UI_PROPERTY_VISIBILITY);
        app.poll(0);
        require(one.nativeHandle()->bounds.left-first.nativeHandle()->bounds.left==98,"Restored member rejoins group");
        second.setSharedSizeGroup(UI_HORIZONTAL, 0, "");
        app.poll(0);
        require(one.nativeHandle()->bounds.left-first.nativeHandle()->bounds.left == 36, "Removing member shrinks group");
    }
}

static void sibling_z_order() {
    sunfleck::App app(UI_SOFTWARE,true);
    app.loadFleck("<Window xmlns='urn:sunfleck:v1'><Grid><Button Id='a' Panel.ZIndex='2'/><Button Id='b' Panel.ZIndex='-1'/></Grid></Window>");
    app.openWindow();
    auto a = app.findFleckNode("a"), b = app.findFleckNode("b");
    auto* root = a.nativeHandle()->parent;
    auto order = [&] {
        std::vector<FillRectCommand> commands;
        std::vector<ui_node*> hits, scroll;
        render_tree(*root,{0,0,200,100},builtin_palette(UI_BUILTIN_FLUENT_2,false,false),
            builtin_themes[UI_BUILTIN_FLUENT_2].shape,96,nullptr,false,false,nullptr,nullptr,commands,hits,scroll);
        return hits;
    };
    const auto hits = order();
    require(hits.size()==2 && hits.back()==a.nativeHandle(),"Higher Z sibling receives the top hit");
    const auto bounds = a.nativeHandle()->bounds;
    a.setZIndex(-1);
    require(order().back()==b.nativeHandle(),"Equal Z preserves declaration order");
    require(root->children.front()==a.nativeHandle() && a.nativeHandle()->bounds.left==bounds.left &&
            a.nativeHandle()->bounds.top==bounds.top,"Z order preserves logical children and slots");
}

static void visual_content() {
    const std::string xml = "<Window xmlns='urn:sunfleck:v1'><StackPanel><ContentControl Padding='2'><ContentPresenter><Button Id='action'><StackPanel Orientation='Horizontal'><Border Id='icon' Width='16' Height='16'/><Label Text='Save'/></StackPanel></Button></ContentPresenter></ContentControl></StackPanel></Window>";
    fleck::Page page;
    ui_fleck_diagnostic diagnostic{};
    require(fleck::parse(xml, page, diagnostic), diagnostic.message);
    const auto resource = fleck::compile_resource(page);
    for (bool binary : {false, true}) {
        sunfleck::App app(UI_SOFTWARE, true);
        if (binary) require(ui_app_load_fleck_resource(app.nativeHandle(), resource.data(), resource.size(), &diagnostic) == UI_OK, diagnostic.message);
        else app.loadFleck(xml);
        app.openWindow();
        app.poll(0);
        const auto button = app.findFleckNode("action"), icon = app.findFleckNode("icon");
        require(icon.nativeHandle()->visible.right - icon.nativeHandle()->visible.left == 16 &&
                icon.nativeHandle()->visible.left >= button.nativeHandle()->visible.left, "Button presents visual content");
        try {
            app.refreshFleck("<Window xmlns='urn:sunfleck:v1'><Button><Border/><Label/></Button></Window>");
            require(false, "Multiple visual children accepted");
        } catch (const sunfleck::Error&) {}
        require(app.findFleckNode("action").nativeHandle() == button.nativeHandle(), "Invalid content refresh preserves live tree");
    }
}

static void overflow_clip() {
    sunfleck::App app(UI_SOFTWARE, true);
    app.loadFleck("<Window xmlns='urn:sunfleck:v1'><Canvas><Canvas Id='parent' Width='30' Height='30' ClipToBounds='false'><Button Id='button' Canvas.Left='40' Width='32' Height='18'/></Canvas></Canvas></Window>");
    app.openWindow();
    auto parent = app.findFleckNode("parent"), button = app.findFleckNode("button");
    auto paint = [&] {
        std::vector<FillRectCommand> commands;
        std::vector<ui_node*> hits, scroll;
        render_tree(*parent.nativeHandle()->parent, {0,0,100,80}, builtin_palette(UI_BUILTIN_FLUENT_2,false,false),
            builtin_themes[UI_BUILTIN_FLUENT_2].shape,96,nullptr,false,false,nullptr,nullptr,commands,hits,scroll);
        return std::find(hits.begin(), hits.end(), button.nativeHandle()) != hits.end();
    };
    require(paint() && button.nativeHandle()->visible.right > parent.nativeHandle()->bounds.right, "Overflow hit and paint extend beyond Canvas");
    ui_binding_value clip{};
    clip.kind = UI_VALUE_BOOL;
    clip.integer = 1;
    require(ui_node_set_property(parent.nativeHandle(), UI_PROPERTY_CLIP_TO_BOUNDS, &clip) == UI_OK, "Enable local clipping");
    require(!paint(), "Clipped child has no interactive entry");
}

static void canvas_offsets() {
    const std::string xml = "<Window xmlns='urn:sunfleck:v1'><Canvas Id='canvas' Padding='4'><Border Id='box' Canvas.Left='-1.5' Canvas.Top='10.25' Width='20' Height='12'/></Canvas></Window>";
    fleck::Page page;
    ui_fleck_diagnostic diagnostic{};
    require(fleck::parse(xml, page, diagnostic), diagnostic.message);
    const auto resource = fleck::compile_resource(page);
    for (bool binary : {false, true}) {
        sunfleck::App app(UI_SOFTWARE, true);
        if (binary) require(ui_app_load_fleck_resource(app.nativeHandle(), resource.data(), resource.size(), &diagnostic) == UI_OK, diagnostic.message);
        else app.loadFleck(xml);
        app.openWindow();
        auto canvas = app.findFleckNode("canvas"), box = app.findFleckNode("box");
        for (unsigned dpi : {96u, 144u, 192u}) {
            require(ui_host_resize(app.nativeHandle(), 300, 200, dpi) == UI_OK, "Canvas resize");
            app.poll(0);
            const auto parent = canvas.nativeHandle()->layout_cache.arranged;
            const auto child = box.nativeHandle()->layout_cache.arranged;
            require(child.left-parent.left == 2.5*dpi/96 && child.top-parent.top == 14.25*dpi/96, "Canvas fractional coordinates at DPI");
        }
        box.setCanvasPosition(11, 5);
        app.poll(0);
        require(box.nativeHandle()->bounds.left-canvas.nativeHandle()->bounds.left == 30, "Changing Canvas.Left rearranges child");
        require(ui_node_set_canvas_position(box.nativeHandle(), 1, std::numeric_limits<double>::infinity()) == UI_ERROR_INVALID_ARGUMENT &&
                box.nativeHandle()->canvas_left == 11, "Invalid Canvas.Top preserves both coordinates");
    }
}

static void panel_orientation() {
    const std::string xml = "<Window xmlns='urn:sunfleck:v1'><StackPanel Id='row' Orientation='Horizontal' Spacing='2' Padding='0'>"
        "<WrapPanel Id='wrap' Orientation='Vertical' Height='32' Spacing='2' Padding='0'>"
        "<Border Width='7' Height='15'/><Border Width='9' Height='15'/><Border Id='third' Width='12' Height='15'/>"
        "</WrapPanel><Separator Id='line' Orientation='Vertical'/></StackPanel></Window>";
    fleck::Page page;
    ui_fleck_diagnostic diagnostic{};
    require(fleck::parse(xml, page, diagnostic), diagnostic.message);
    const auto resource = fleck::compile_resource(page);
    for (bool binary : {false, true}) {
        sunfleck::App app(UI_SOFTWARE, true);
        if (binary) require(ui_app_load_fleck_resource(app.nativeHandle(), resource.data(), resource.size(), &diagnostic) == UI_OK, diagnostic.message);
        else app.loadFleck(xml);
        app.openWindow();
        require(ui_host_resize(app.nativeHandle(), 250, 200, 96) == UI_OK, "Orientation resize");
        app.poll(0);
        auto row = app.findFleckNode("row");
        auto wrap = app.findFleckNode("wrap");
        auto line = app.findFleckNode("line");
        const auto bounds = wrap.nativeHandle()->bounds;
        require(bounds.right - bounds.left == 23, "Vertical wrap desired width includes second column");
        const auto third = app.findFleckNode("third").nativeHandle()->bounds;
        require(third.left == bounds.left + 11 && third.top == bounds.top, "Vertical wrap starts second column");
        require(line.nativeHandle()->bounds.left == bounds.right + 2 && line.nativeHandle()->vertical(), "Horizontal stack advances by desired width");
        row.setOrientation(UI_VERTICAL);
        line.setOrientation(UI_HORIZONTAL);
        app.poll(0);
        require(line.nativeHandle()->bounds.top == wrap.nativeHandle()->bounds.bottom + 2 && !line.nativeHandle()->vertical(), "Changing orientation rearranges descendants");
    }
}

static void rgba_stretch() {
    sunfleck::App app(UI_SOFTWARE,true);
    app.loadFleck("<Window xmlns='urn:sunfleck:v1'><Image Id='img' Stretch='Fill'/></Window>");
    auto img = app.findFleckNode("img");
    const uint8_t source[] = {255,0,0,128,0,0,255,0};
    img.setImageRgba(source,2,1);
    auto draw = [&] {
        std::vector<FillRectCommand> commands;
        std::vector<ui_node*> hits, scroll;
        render_tree(*img.nativeHandle(),{0,0,40,40},builtin_palette(UI_BUILTIN_FLUENT_2,false,false),builtin_themes[0].shape,96,nullptr,false,false,nullptr,nullptr,commands,hits,scroll);
        std::vector<uint8_t> pixels;
        rasterize(pixels,40,40,commands);
        return pixels;
    };
    auto pixels = draw();
    require(pixels[0] == 128 && pixels[3] == 128 && pixels[4*25+3] == 0, "Fill preserves straight RGBA image alpha");
    img.setStretch(UI_STRETCH_UNIFORM);
    pixels = draw();
    require(pixels[3] == 0 && pixels[4*(40*10)+3] == 128, "Uniform centers aspect-preserving RGBA data");
}

static void drawing_objects() {
    const std::string xml="<Window xmlns='urn:sunfleck:v1'><Canvas Id='root'>"
        "<Rectangle Width='20' Height='12'><Rectangle.Fill><LinearGradientBrush EndPoint='1,0'>"
        "<GradientStop Offset='0' Color='#FF0000'/><GradientStop Offset='1' Color='#0000FF'/>"
        "</LinearGradientBrush></Rectangle.Fill><Rectangle.OpacityMask><SolidColorBrush Color='#80000000'/></Rectangle.OpacityMask></Rectangle>"
        "<Path Canvas.Left='20' Width='12' Height='12' Fill='#00FF00' Data='M0,0 L10,0 L0,10 Z'/>"
        "<Ellipse Canvas.Top='16' Width='10' Height='10'><Ellipse.Fill><ImageBrush Width='1' Height='1' Rgba='ffff00ff'/></Ellipse.Fill>"
        "<Ellipse.Effect><DropShadowEffect Offset='8,0' Radius='0' Color='#FF0000'/></Ellipse.Effect></Ellipse>"
        "<Border Canvas.Left='25' Canvas.Top='20' Width='8' Height='6' Background='#FFFFFF'><Border.Effect><BlurEffect Radius='3'/></Border.Effect></Border>"
        "</Canvas></Window>";
    fleck::Page page; ui_fleck_diagnostic d{};
    require(fleck::parse(xml,page,d),d.message);
    auto resource=fleck::compile_resource(page);
    for(bool binary:{false,true}) {
        sunfleck::App app(UI_SOFTWARE,true);
        if(binary) require(ui_app_load_fleck_resource(app.nativeHandle(),resource.data(),resource.size(),&d)==UI_OK,d.message);
        else app.loadFleck(xml);
        std::vector<FillRectCommand> commands;
        std::vector<ui_node*> hits,scroll;
        render_tree(*app.findFleckNode("root").nativeHandle(),{0,0,40,32},builtin_palette(UI_BUILTIN_FLUENT_2,false,false),
                    builtin_themes[0].shape,96,nullptr,false,false,nullptr,nullptr,commands,hits,scroll);
        std::vector<uint8_t> pixels;
        rasterize(pixels,40,32,commands);
        const auto pixel=[&](int x,int y){return pixels.data()+4*(size_t(y)*40+x);};
        require(pixel(2,4)[0]>pixel(2,4)[2] && pixel(17,4)[2]>pixel(17,4)[0] && pixel(10,4)[3]==128,"Gradient and mask");
        require(pixel(22,2)[1]==255 && pixel(29,9)[3]==0,"Path uses figure coverage");
        require(pixel(5,21)[1]==255 && pixel(14,21)[0]==255 && pixel(14,21)[1]==0,"ImageBrush and shadow offset");
        require(pixel(24,23)[3]>0 && pixel(24,23)[3]<pixel(28,23)[3],"Blur extends beyond source edge");
    }
}

static void layout_transform() {
    sunfleck::App app(UI_SOFTWARE,true);
    app.loadFleck("<Window xmlns='urn:sunfleck:v1'><StackPanel Spacing='0'><Border Id='shape' Width='30' Height='10'><Border.LayoutTransform><RotateTransform Angle='90'/></Border.LayoutTransform></Border><Button Id='next' Height='10'/></StackPanel></Window>");
    auto shape = app.findFleckNode("shape"), next = app.findFleckNode("next");
    app.openWindow();
    for (unsigned dpi : {96u,144u,192u}) {
        require(ui_host_resize(app.nativeHandle(),400,300,dpi)==UI_OK,"LayoutTransform DPI");
        app.poll(0);
        auto rect = shape.nativeHandle()->bounds;
        require(rect.right-rect.left == int(10*dpi/96) && rect.bottom-rect.top == int(30*dpi/96) &&
                next.nativeHandle()->bounds.top == rect.bottom,"LayoutTransform reserves rotated extent");
    }
}

static void render_transform() {
    sunfleck::App app(UI_SOFTWARE,true);
    app.loadFleck("<Window xmlns='urn:sunfleck:v1'><Canvas Id='root'><Border Id='shape' Width='10' Height='6' Background='#00FF00'><Border.RenderTransform><TransformGroup><MatrixTransform Matrix='1,0,1,1,0,0'/><TranslateTransform X='5' Y='4'/></TransformGroup></Border.RenderTransform></Border></Canvas></Window>");
    auto shape = app.findFleckNode("shape");
    std::vector<FillRectCommand> commands;
    std::vector<ui_node*> hits, scroll;
    render_tree(*app.findFleckNode("root").nativeHandle(),{0,0,30,20},builtin_palette(UI_BUILTIN_FLUENT_2,false,false),
                builtin_themes[0].shape,96,nullptr,false,false,nullptr,nullptr,commands,hits,scroll);
    std::vector<uint8_t> pixels;
    rasterize(pixels,30,20,commands);
    require(pixels[4*(8*30+12)+1] == 255 && pixels[4*(8*30+6)+3] == 0,"Shear preserves polygon coverage");
    const auto window = shape.toWindow({2,3}), local = shape.fromWindow(window);
    require(window.x == 10 && window.y == 7 && local.x == 2 && local.y == 3,"Transform maps both coordinate directions");
    shape.setRenderTransform({0,0,0,1,0,0});
    commands.clear();
    render_tree(*app.findFleckNode("root").nativeHandle(),{0,0,30,20},builtin_palette(UI_BUILTIN_FLUENT_2,false,false),
                builtin_themes[0].shape,96,nullptr,false,false,nullptr,nullptr,commands,hits,scroll);
    ui_point point{};
    require(ui_node_from_window(shape.nativeHandle(),window,&point) == UI_ERROR_INVALID_STATE,"Singular transform has no inverse");
}

static void transformed_clip_and_popup() {
    sunfleck::App app(UI_SOFTWARE,true);
    app.loadFleck("<Window xmlns='urn:sunfleck:v1'><Canvas Id='root'>"
        "<Canvas Canvas.Left='12' Canvas.Top='10' Width='20' Height='12' ClipToBounds='true'>"
        "<Canvas.RenderTransform><MatrixTransform Matrix='1,0,1,1,0,0'/></Canvas.RenderTransform>"
        "<Border Id='anchor' Width='35' Height='12' Background='#00FF00'>"
        "<Border.RenderTransform><TranslateTransform X='4'/></Border.RenderTransform></Border>"
        "</Canvas><Popup Id='popup' Anchor='anchor'><TextBlock Text='tip'/></Popup></Canvas></Window>");
    auto* popup = app.findFleckNode("popup").nativeHandle();
    popup->value = 1;
    std::vector<FillRectCommand> commands;
    std::vector<ui_node*> hits, scroll;
    render_tree(*app.findFleckNode("root").nativeHandle(),{0,0,100,100},builtin_palette(UI_BUILTIN_FLUENT_2,false,false),
                builtin_themes[0].shape,96,nullptr,false,false,nullptr,nullptr,commands,hits,scroll);
    std::vector<uint8_t> pixels;
    rasterize(pixels,100,100,commands);
    const auto green = [&](int x,int y) { return pixels[4*(100*y+x)+1] == 255; };
    require(green(28,18) && !green(18,18) && !green(42,18),
            "Inner translation respects the sheared ancestor clip");
    auto* anchor = app.findFleckNode("anchor").nativeHandle();
    require(popup->bounds.top == anchor->visible.bottom && popup->bounds.left == anchor->visible.left,
            "Popup follows transformed and clipped anchor bounds");
}

static void subtree_opacity() {
    sunfleck::App app(UI_SOFTWARE,true);
    app.loadFleck("<Window xmlns='urn:sunfleck:v1'><Canvas Id='root' Opacity='0.5'><Border Width='30' Height='20' Background='#FF0000'/><Border Canvas.Left='10' Width='30' Height='20' Background='#0000FF'/></Canvas></Window>");
    auto* node = app.findFleckNode("root").nativeHandle();
    std::vector<FillRectCommand> commands;
    std::vector<ui_node*> hits, scroll;
    render_tree(*node,{0,0,40,20},builtin_palette(UI_BUILTIN_FLUENT_2,false,false),builtin_themes[0].shape,96,nullptr,false,false,nullptr,nullptr,commands,hits,scroll);
    std::vector<uint8_t> pixels;
    rasterize(pixels,40,20,commands);
    const auto* overlap = pixels.data()+4*(10*40+15);
    require(overlap[0] == 0 && overlap[2] == 128 && overlap[3] == 128, "Opacity composites overlapping children once");
}

static void viewbox_scale() {
    sunfleck::App app(UI_SOFTWARE,true);
    app.loadFleck("<Window xmlns='urn:sunfleck:v1'><Viewbox Id='view' Width='120' Height='90'><Canvas Width='40' Height='20'><Button Id='button' Canvas.Left='4' Canvas.Top='2' Width='16' Height='10'/></Canvas></Viewbox></Window>");
    app.openWindow();
    auto view = app.findFleckNode("view"), button = app.findFleckNode("button");
    for (unsigned dpi : {96u,192u}) {
        require(ui_host_resize(app.nativeHandle(),400,300,dpi) == UI_OK, "Viewbox DPI");
        app.poll(0);
        auto outer = view.nativeHandle()->bounds, inner = button.nativeHandle()->visible;
        require(inner.left-outer.left == 12*int(dpi)/96 && inner.top-outer.top == 21*int(dpi)/96 &&
                inner.right-inner.left == 48*int(dpi)/96, "Viewbox centers and scales painted hit geometry");
    }
}

static void custom_panel() {
    sunfleck::App app(UI_SOFTWARE,true);
    app.loadFleck("<Window xmlns='urn:sunfleck:v1'><StackPanel><Panel Id='panel'><Border Id='child' Width='10' Height='5'/></Panel></StackPanel></Window>");
    auto panel = app.findFleckNode("panel"), child = app.findFleckNode("child");
    struct Context { ui_node* node; int releases = 0; ui_result reentry = UI_OK; } context{panel.nativeHandle()};
    ui_panel_callbacks callbacks{sizeof(callbacks),1};
    callbacks.context = &context;
    callbacks.measure = [](void*,ui_size,const ui_size* children,uint32_t count,ui_size* desired) {
        if (count != 1 || children[0].width != 10) return UI_ERROR_INVALID_ARGUMENT;
        *desired = {40,27}; return UI_OK;
    };
    callbacks.arrange = [](void* raw,ui_size,const ui_size*,uint32_t count,ui_layout_rect* slots) {
        if (count != 1) return UI_ERROR_INVALID_ARGUMENT;
        auto& c = *static_cast<Context*>(raw);
        c.reentry = ui_node_set_z_index(c.node,9);
        slots[0] = {4.5,7,10,5};
        return UI_OK;
    };
    callbacks.release = [](void* raw) { ++static_cast<Context*>(raw)->releases; };
    panel.setPanelCallbacks(&callbacks);
    app.openWindow();
    for (unsigned dpi : {96u,144u,192u}) {
        require(ui_host_resize(app.nativeHandle(),250,200,dpi) == UI_OK, "Panel DPI");
        app.poll(0);
        const auto parent = panel.nativeHandle()->layout_cache.arranged, slot = child.nativeHandle()->layout_cache.arranged;
        require(slot.left-parent.left == 4.5*dpi/96 && slot.top-parent.top == 7.*dpi/96 &&
                parent.bottom-parent.top == 27.*dpi/96, "Panel callback coordinates remain logical pixels");
    }
    require(context.reentry == UI_ERROR_INVALID_STATE, "Panel rejects mutation during arrangement");
    panel.setPanelCallbacks(nullptr);
    require(context.releases == 1, "Panel releases registration once");
}

static void two_axis_scroll() {
    sunfleck::App app(UI_SOFTWARE,true);
    app.loadFleck("<Window xmlns='urn:sunfleck:v1'><ScrollView Id='scroll' Width='100' Height='80' HorizontalScrollBarVisibility='Auto'><Canvas Width='200' Height='180'><Button Id='target' Canvas.Left='160' Canvas.Top='140' Width='30' Height='25'/></Canvas></ScrollView></Window>");
    app.openWindow();
    require(ui_host_resize(app.nativeHandle(), 320, 200, 96) == UI_OK, "Resize hosted scroll viewport");
    app.poll(0);
    auto scroll = app.findFleckNode("scroll"), target = app.findFleckNode("target");
    auto* view = scroll.nativeHandle();
    require(view->horizontal_limit > 100 && view->scroll_limit > 100, "Both scrollbars reserve viewport space");
    const int x = view->visible.left + 20, y = view->visible.top + 20;
    require(ui_host_scroll(app.nativeHandle(), x, y, 40) == UI_OK &&
            view->offset == 40 && view->horizontal_offset == 0, "Hosted wheel scrolls the vertical axis");
    require(ui_host_scroll(app.nativeHandle(), x, y, -80) == UI_OK &&
            view->offset == 0, "Hosted wheel clamps the offset at the top");
    target.bringIntoView(); app.poll(0);
    require(view->horizontal_offset > 0 && view->offset > 0 &&
            target.nativeHandle()->visible.right == target.nativeHandle()->bounds.right &&
            target.nativeHandle()->visible.bottom == target.nativeHandle()->bounds.bottom, "BringIntoView reveals both axes");
    scroll.scrollTo(54.25,60.5);
    for (unsigned dpi : {144u,120u,192u,96u}) {
        double left = 0, top = 0;
        require(ui_host_resize(app.nativeHandle(), 640, 400, dpi) == UI_OK, "Move viewport to a different DPI");
        require(ui_scroll_get_offset(view,&left,&top)==UI_OK && left==54.25 && top==60.5,
                "Logical scroll offsets stay valid before layout");
        app.poll(0);
        require(ui_scroll_get_offset(view,&left,&top)==UI_OK && left==54.25 && top==60.5 &&
                view->horizontal_offset==54.25*dpi/96 && view->offset==60.5*dpi/96,
                "Both axes preserve fractional logical offsets across DPI changes");
    }
    scroll.setScrollPolicies(UI_SCROLL_HIDDEN,UI_SCROLL_DISABLED);
    scroll.scrollTo(55.5,60); app.poll(0);
    require(view->offset == 0 && view->horizontal_offset == 55.5 && view->horizontal_bar.right == 0, "Hidden axis scrolls and disabled axis resets");

    sunfleck::App nested(UI_SOFTWARE,true);
    nested.loadFleck("<Window xmlns='urn:sunfleck:v1'><ScrollView Height='85'><Canvas Height='400'>"
                  "<ScrollView Canvas.Top='240' Width='100' Height='68'><Canvas Height='250'>"
                  "<Border Canvas.Top='192' Width='75' Height='45' ClipToBounds='true'>"
                  "<Button Id='deep' Width='30' Height='25'/></Border></Canvas></ScrollView>"
                  "</Canvas></ScrollView></Window>");
    nested.openWindow(); nested.poll(0);
    auto deep = nested.findFleckNode("deep");
    deep.bringIntoView(); nested.poll(0);
    const auto visible = deep.nativeHandle()->visible;
    require(visible.right-visible.left == 30 && visible.bottom-visible.top == 25,
            "BringIntoView arranges a clipped target inside an offscreen nested viewport");
}

static void glass_navigation_appearance() {
    sunfleck::App app(UI_SOFTWARE, true);
    app.loadFleck("<Window xmlns='urn:sunfleck:v1'><NavigationView Id='navigation'>"
                  "<TabItem Id='first' Text='First'/><TabItem Id='second' Text='Second'/></NavigationView></Window>");
    auto& nav = *app.findFleckNode("navigation").nativeHandle();
    const auto* first = app.findFleckNode("first").nativeHandle();
    const auto* second = app.findFleckNode("second").nativeHandle();
    const auto shape = builtin_themes[UI_BUILTIN_LIQUID_GLASS].shape;
    for (bool dark : {false, true}) {
        for (unsigned dpi : {96u, 144u}) {
            const auto palette = builtin_palette(UI_BUILTIN_LIQUID_GLASS, dark, dpi == 144);
            const int width = 420, height = 240, rail = 120 * dpi / 96;
            const layout::Rect viewport{0, 0, width, height};
            const FillRectCommand backdrop{0, 0, width, height, theme_rgb(palette.colors[UI_THEME_BACKGROUND])};
            std::vector<FillRectCommand> reference{backdrop};
            drawing::glass(reference, {0, 0, rail, height}, viewport, theme_rgb(palette.colors[UI_THEME_PANEL]),
                theme_rgb(palette.colors[UI_THEME_DIVIDER]), dpi, (shape.popup_radius * dpi + 48) / 96);
            std::vector<uint8_t> glass_pixels;
            rasterize(glass_pixels, width, height, reference);
            for (const auto* hovered : {static_cast<const ui_node*>(nullptr), second}) {
                std::vector<FillRectCommand> commands{backdrop};
                std::vector<ui_node*> hits, scroll;
                render_tree(nav, viewport, palette, shape, dpi, hovered, hovered != nullptr, false,
                    hovered, nullptr, commands, hits, scroll);
                std::vector<uint8_t> pixels;
                rasterize(pixels, width, height, commands);
                const auto shows_glass = [&](int x, int y) {
                    const auto offset = (y * width + x) * 4;
                    return std::equal(pixels.data() + offset, pixels.data() + offset + 4, glass_pixels.data() + offset);
                };
                for (const auto* row : {first, second}) {
                    const auto bounds = row->bounds;
                    const int center = (bounds.top + bounds.bottom) / 2;
                    require(shows_glass(1, center) && shows_glass(rail - 2, center), "Navigation rows leave the glass rim visible");
                    require(shows_glass(rail - 22, center) == (row == second && !hovered),
                            "Idle row shows glass, and selected or hovered items have a visible highlight");
                }
                const int highlight_right = first->bounds.right - int(6 * dpi / 96);
                const int highlight_top = first->bounds.top + int((3 * dpi + 48) / 96);
                const int shoulder = highlight_right - int(6 * dpi / 96) - 1;
                const auto color = theme_rgb(palette.colors[UI_THEME_SELECTED]);
                const auto offset = ((highlight_top + 1) * width + shoulder) * 4;
                require(shows_glass(highlight_right - 1, highlight_top) &&
                        std::equal(color.begin(), color.end(), pixels.data() + offset),
                        "Glass navigation highlight has small rounded corners");
            }
        }
    }
}

static void scrollbar_theme_appearance() {
    sunfleck::App app(UI_SOFTWARE, true);
    app.loadFleck("<Window xmlns='urn:sunfleck:v1'><ScrollView Id='scroll' HorizontalScrollBarVisibility='Auto'>"
                  "<Canvas Width='240' Height='220'/></ScrollView></Window>");
    auto& view = *app.findFleckNode("scroll").nativeHandle();
    for (unsigned id = 0; id < UI_BUILTIN_THEME_COUNT; ++id) {
        const auto theme = static_cast<ui_builtin_theme>(id);
        const auto track_token = theme == UI_BUILTIN_FLUENT_2 || theme == UI_BUILTIN_SUNFLECK_LITE
            ? UI_THEME_CONTROL : UI_THEME_PANEL;
        const auto pressed_token = theme == UI_BUILTIN_FLUENT_2 ? UI_THEME_TEXT : UI_THEME_PRIMARY;
        const bool translucent = theme == UI_BUILTIN_LIQUID_GLASS;
        for (bool dark : {false, true}) {
            const auto palette = builtin_palette(theme, dark, false);
            auto track = theme_rgb(palette.colors[track_token]);
            auto thumb = theme_rgb(palette.colors[UI_THEME_DIVIDER]);
            if (translucent) { track[3] = 160; thumb[3] = 224; }
            const auto pressed = theme_rgb(palette.colors[pressed_token]);
            for (int drag_axis : {-1, 0, 1}) {
                view.dragging = drag_axis >= 0;
                view.dragging_horizontal = drag_axis == 1;
                std::vector<FillRectCommand> commands;
                std::vector<ui_node*> hits, scroll;
                render_tree(view, {0, 0, 120, 100}, palette, builtin_themes[theme].shape, 96,
                    nullptr, false, false, nullptr, nullptr, commands, hits, scroll);
                const auto painted = [&](int x, int y, const auto& color) {
                    const auto command = std::find_if(commands.rbegin(), commands.rend(), [&](const auto& c) {
                        return c.left <= x && x < c.right && c.top <= y && y < c.bottom;
                    });
                    return command != commands.rend() && command->color == color;
                };
                const auto vertical = view.scrollbar, horizontal = view.horizontal_bar;
                const auto v_thumb = view.scrollbar_thumb, h_thumb = view.horizontal_thumb;
                const int x = (vertical.left + vertical.right) / 2, y = (horizontal.top + horizontal.bottom) / 2;
                require(painted(x, vertical.bottom - 8, track) && painted(horizontal.right - 8, y, track),
                        "Both scrollbar tracks use the selected theme");
                require(painted(x, (v_thumb.top + v_thumb.bottom) / 2, drag_axis == 0 ? pressed : thumb) &&
                        painted((h_thumb.left + h_thumb.right) / 2, y, drag_axis == 1 ? pressed : thumb),
                        "Both scrollbar thumbs use themed colors and only the dragged axis is pressed");
            }
        }
    }
}

static void fractional_scroll() {
    for (unsigned dpi : {96u,144u,192u}) {
        ui_node root{nullptr,UI_SCROLL_VIEW}, child{nullptr,UI_TEXT_BLOCK};
        root.spacing=0;root.children={&child};child.parent=&root;child.height=70.25;
        auto style=builtin_palette(UI_BUILTIN_FLUENT_2,false,false);
        const int height=50*dpi/96;
        auto draw=[&] {
            std::vector<FillRectCommand> commands;
            std::vector<ui_node*> interactive,scrollable;
            render_tree(root,{0,0,200,height},style,builtin_themes[UI_BUILTIN_FLUENT_2].shape,
                dpi,nullptr,false,false,nullptr,nullptr,commands,interactive,scrollable);
        };
        draw();
        const double limit=20.25*dpi/96.0;
        require(std::abs(root.scroll_limit-limit)<1e-9,"Scroll extent retains fractional layout at every DPI");
        root.offset=0.125;draw();
        require(root.offset==0.125,"Subpixel scroll offset survives rendering");
        root.offset=1000;draw();
        require(root.offset==limit,"Scroll clamps to exact content edge without ceil overscroll");
        require(child.bounds.bottom==height,"Final child edge meets viewport at maximum scroll");
        require(root.scrollbar_thumb.bottom==root.scrollbar.bottom,"Thumb reaches final track edge");
        child.height=50;draw();
        require(root.scroll_limit==0 && root.scrollbar.bottom==0,"Exactly fitting content has no trailing theme gap");
        child.height=10;draw();
        require(root.offset==0 && root.scroll_limit==0,"Shrinking content clears fractional scroll state");
    }
}
static void fractional_dock_minimum() {
    const std::string xml="<Window xmlns='urn:sunfleck:v1'><DockHost Id='dock'><DockSplit Value='1'><DockGroup><DockDocument Id='first' MinWidth='64.25' MinHeight='70.125'/></DockGroup><DockGroup><DockDocument Id='second'/></DockGroup></DockSplit></DockHost></Window>";
    fleck::Page page; ui_fleck_diagnostic error{};
    require(fleck::parse(xml,page,error),"Fractional Dock minimum parse");
    const auto resource=fleck::compile_resource(page);
    for (bool binary:{false,true}) {
        sunfleck::App app(UI_SOFTWARE,true);
        if (binary) require(ui_app_load_fleck_resource(app.nativeHandle(),resource.data(),resource.size(),&error)==UI_OK,"Fractional Dock resource");
        else app.loadFleck(xml);
        app.openWindow();
        auto doc=app.findFleckNode("first");
        auto* dock=app.findFleckNode("dock").nativeHandle()->workspace;
        auto* item=docking::find(*dock,"first");
        require(item->min_width==64.25 && item->min_height==70.125,"Dock preserves typed minima from XML and resource");
        for (unsigned dpi:{96u,144u,192u}) {
            require(ui_host_resize(app.nativeHandle(),800,600,dpi)==UI_OK,"Dock minimum DPI"); app.poll(0);
            const auto group=dock->views.at(0).groups.at(docking::group_of(dock->layout,"first"));
            require(group.right-group.left==int(std::ceil(64.25*dpi/96.0)),"Dock minimum rounds once after DPI scaling");
        }
        doc.setMinWidth(65.125); doc.setMinHeight(71.375); app.poll(0);
        require(item->min_width==65.125 && item->min_height==71.375,"Dock property updates preserve fractional minima");
        const auto group=dock->views.at(0).groups.at(docking::group_of(dock->layout,"first"));
        require(group.right-group.left==131,"Updated Dock minimum reaches rendered split boundary");
        app.refreshFleck(xml); app.poll(0);
        dock=app.findFleckNode("dock").nativeHandle()->workspace;
        require(docking::find(*dock,"first")->min_width==64.25,"Transactional refresh restores fractional declaration");
    }
}
static void unbounded_measurement() {
    const double infinity=std::numeric_limits<double>::infinity();
    auto style=builtin_palette(UI_BUILTIN_FLUENT_2,false,false);
    auto shape=builtin_themes[0].shape;
    sunfleck::App app(UI_SOFTWARE,true);
    for (const char* container:{"StackPanel","Flex","Grid","WrapPanel","DockPanel","Border","SplitView"}) {
        app.loadFleck("<Window xmlns='urn:sunfleck:v1'><"+std::string(container)+" Id='root' Padding='1.25' Spacing='0.5'><TextBlock Id='text' FontSize='24' Text='Long content needs a genuine unbounded constraint rather than an allocated star track.'/></"+container+"></Window>");
        auto* root=app.findFleckNode("root").nativeHandle();
        const auto measure=[&](double width,unsigned dpi=96) { return measure_tree_height(*root,width,style,shape,dpi); };
        const double unbounded=measure(infinity);
        require(std::isfinite(unbounded) && unbounded>0,"Unbounded container returns finite desired height");
        const double narrow=measure(55.5);
        require(std::isfinite(narrow) && narrow>=unbounded,"Bounded constraint does not reduce wrapped desired height");
        require(measure(infinity)==unbounded,"Changing constraint restores cached unbounded result");
        auto* text=app.findFleckNode("text").nativeHandle();
        app.findFleckNode("text").setMaxWidth(40.25);
        const double capped=measure(infinity);
        require(capped>unbounded,"Explicit maximum still wraps text inside an unbounded container");
        app.findFleckNode("text").setMaxWidth(infinity);
        require(measure(infinity)==unbounded,"Clearing finite maximum invalidates ancestor measurements");
        require(std::isfinite(measure(0)) && std::isfinite(measure(infinity,192)),"Zero and high-DPI unbounded constraints remain finite");
        text->visibility=UI_COLLAPSED;
        require(measure(infinity)<=unbounded,"Collapsed content does not retain old desired height");
    }
}
static void fractional_metrics() {
    const std::string xml="<Window xmlns='urn:sunfleck:v1'><StackPanel Id='root' Spacing='0.25' Padding='1.125'><Border Id='one' Height='10.5'/><Border Id='two' Height='10.5'/></StackPanel></Window>";
    fleck::Page page; ui_fleck_diagnostic error{};
    require(fleck::parse(xml,page,error),"Fractional metrics parse");
    const auto resource=fleck::compile_resource(page);
    for (bool binary:{false,true}) {
        sunfleck::App app(UI_SOFTWARE,true);
        if (binary) require(ui_app_load_fleck_resource(app.nativeHandle(),resource.data(),resource.size(),&error)==UI_OK,"Fractional metrics resource");
        else app.loadFleck(xml);
        app.openWindow();
        for (unsigned dpi:{96u,144u,192u}) {
            require(ui_host_resize(app.nativeHandle(),600,400,dpi)==UI_OK,"Metrics DPI resize"); app.poll(0);
            const auto root=app.findFleckNode("root").nativeHandle()->layout_cache.arranged;
            const auto one=app.findFleckNode("one").nativeHandle()->layout_cache.arranged;
            const auto two=app.findFleckNode("two").nativeHandle()->layout_cache.arranged;
            const double scale=dpi/96.;
            require(one.left-root.left==1.125*scale && one.top-root.top==1.125*scale,"Padding retains fractional DPI geometry");
            require(two.top-one.bottom==.25*scale,"Spacing retains fractional DPI geometry");
        }
        auto root=app.findFleckNode("root");
        ui_binding_value value{}; value.kind=UI_VALUE_DOUBLE; value.number=2.625;
        root.setPropertyValue(UI_PROPERTY_SPACING,value);
        require(root.propertyValue(UI_PROPERTY_PADDING).number==1.125,"Single metric preserves other fractional value");
        app.refreshFleck("<Window xmlns='urn:sunfleck:v1'><StackPanel Id='theme' Spacing='Theme'/></Window>");
        require(app.findFleckNode("theme").propertyValue(UI_PROPERTY_SPACING).number==-1,"Explicit Theme spacing");
    }
    for (const char* value:{"-0.5","-1","NaN","Infinity","10000000.25"}) {
        require(!fleck::parse("<Window xmlns='urn:sunfleck:v1'><StackPanel Spacing='"+std::string(value)+"'/></Window>",page,error),"Illegal spacing literal rejected");
    }
    auto previous=resource; previous[5]=14;
    sunfleck::App incompatible(UI_SOFTWARE,true);
    require(ui_app_load_fleck_resource(incompatible.nativeHandle(),previous.data(),previous.size(),&error)==UI_ERROR_VERSION_MISMATCH,
        "Integer metric resource version is rejected before decoding new doubles");
}
static void width_contract() {
    const std::string xml="<Window xmlns='urn:sunfleck:v1'><StackPanel Spacing='0'><Flex Id='row' Width='300' Height='40' Spacing='0'><Border Id='fixed' Width='40.25' Weight='99'/><Border Id='grow' MinWidth='60.5' Weight='1'/><Border Id='other' Weight='1'/></Flex><DockHost Id='dock' Width='200' Height='123.5'><DockGroup><DockDocument Id='doc' MinWidth='5000.25'/></DockGroup></DockHost></StackPanel></Window>";
    fleck::Page page; ui_fleck_diagnostic error{};
    require(fleck::parse(xml,page,error),"Width migration XML");
    const auto resource=fleck::compile_resource(page);
    for (bool binary:{false,true}) {
        sunfleck::App app(UI_SOFTWARE,true);
        if (binary) require(ui_app_load_fleck_resource(app.nativeHandle(),resource.data(),resource.size(),&error)==UI_OK,"Width migration resource");
        else app.loadFleck(xml);
        app.openWindow(); app.poll(0);
        const auto width=[&](const char* id) { const auto& r=app.findFleckNode(id).nativeHandle()->layout_cache.arranged; return r.right-r.left; };
        require(width("fixed")==40.25,"Explicit Width fixes a Flex track even with nonzero Weight");
        require(width("grow")==160.125 && width("other")==99.625,"MinWidth supplies a Flex basis while Weight distributes extra space");
        const auto dock=app.findFleckNode("dock");
        require(dock.height()==123.5 && dock.width()==200,"DockHost has independent Width and Height");
        require(app.findFleckNode("doc").minWidth()==5000.25,"Large fractional Dock minimum survives resource encoding");
        ui_property_id removed=0;
        require(ui_node_resolve_property(dock.nativeHandle(),"PreferredWidth",&removed)!=UI_OK,"Removed property cannot resolve as a built-in");
        const auto root=app.fleckRoot().nativeHandle();
        try { app.refreshFleck("<Window xmlns='urn:sunfleck:v1'><Border PreferredWidth='80'/></Window>"); require(false,"Removed attribute accepted"); }
        catch (const sunfleck::Error&) {}
        require(app.fleckRoot().nativeHandle()==root && app.findFleckNode("fixed").width()==40.25,"Removed attribute diagnoses without replacing active page");
    }
}
static void fractional_edges() {
    ui_node root{nullptr,UI_STACK_PANEL}; root.spacing=0;
    std::vector<ui_node> items;
    items.reserve(100);
    for (unsigned i=0;i<100;++i) {
        auto& item=items.emplace_back(nullptr,UI_TEXT_BLOCK);
        item.parent=&root; item.height=1; root.children.push_back(&item);
    }
    auto style=builtin_palette(UI_BUILTIN_FLUENT_2,false,false);
    std::vector<FillRectCommand> commands; std::vector<ui_node*> interactive,scrollable;
    render_tree(root,{0,0,400,400},style,builtin_themes[0].shape,144,nullptr,false,false,nullptr,nullptr,commands,interactive,scrollable);
    require(items.back().bounds.bottom==150,"Fractional heights accumulate before rounding, without per-child DPI drift");
    require(items[1].layout_cache.arranged.top==1.5,"Arrangement cache retains subpixel origin");
    for (size_t i=1;i<items.size();++i) require(items[i-1].bounds.bottom==items[i].bounds.top,"Shared edges have no gaps or overlaps after rounding");
    ui_node outer{nullptr,UI_BORDER},inner{nullptr,UI_BORDER},child{nullptr,UI_BUTTON};
    outer.children={&inner}; inner.parent=&outer; inner.children={&child}; child.parent=&inner;
    outer.border.thickness.fill(.25); inner.border.thickness.fill(.25);
    commands.clear();
    render_tree(outer,{0,0,100,100},style,builtin_themes[0].shape,144,nullptr,false,false,nullptr,nullptr,commands,interactive,scrollable);
    require(child.layout_cache.arranged.left==.75 && child.bounds.left==1,"Nested borders retain fractional insets until painting");
    require(!interactive.empty() && child.visible.left==child.bounds.left,"Input geometry uses the same rounded painted boundary");
}
static void fractional_margin() {
    const std::string xml="<Window xmlns='urn:sunfleck:v1'><StackPanel Id='root' Spacing='0'><Border Id='box' Height='12.25' Width='Auto' MinWidth='0.5' MaxWidth='Infinity' MinHeight='1.5' MaxHeight='Infinity' Margin='0.25,0.5,0.75,1.25' Background='#224466'/><Border Id='next' Height='12'/></StackPanel></Window>";
    fleck::Page parsed; ui_fleck_diagnostic diagnostic{};
    require(fleck::parse(xml,parsed,diagnostic),"Fractional Margin XML parses");
    auto resource=fleck::compile_resource(parsed);
    for (bool binary:{false,true}) {
        sunfleck::App app(UI_SOFTWARE,true);
        if (binary) require(ui_app_load_fleck_resource(app.nativeHandle(),resource.data(),resource.size(),&diagnostic)==UI_OK,"Fractional Margin resource loads");
        else app.loadFleck(xml);
        app.openWindow(); app.poll(0);
        auto box=app.findFleckNode("box");
        require(box.height()==12.25 && box.width()==-1 && std::isinf(box.maxWidth()) && box.minHeight()==1.5,"Length values survive XML and resource loading");
        require(box.lengthValue(UI_PROPERTY_WIDTH).unit==UI_LENGTH_AUTO && box.lengthValue(UI_PROPERTY_MAX_HEIGHT).unit==UI_LENGTH_INFINITY,"Size getter preserves explicit Auto/Infinity units");
        int32_t legacy_height=777;
        require(ui_node_get_height(box.nativeHandle(),&legacy_height)==UI_ERROR_INVALID_STATE && legacy_height==777,"Legacy integer getter never truncates fractional height");
        require(box.margin().left==.25 && box.margin().bottom==1.25,"C++ Thickness preserves fractional components");
        require(ui_host_resize(app.nativeHandle(),600,400,144)==UI_OK,"Fractional Margin DPI"); app.poll(0);
        const auto& root=app.findFleckNode("root").nativeHandle()->layout_cache.arranged;
        const auto& rect=box.nativeHandle()->layout_cache.arranged;
        require(rect.left-root.left==.375 && rect.top-root.top==.75,"Margin scales without truncating each component");
        require(rect.bottom-rect.top==18.375,"Fractional explicit height is retained through DPI scaling");
        ui_property_descriptor description{};description.struct_size=sizeof(description);description.version=1;
        require(ui_property_describe(UI_BORDER,UI_PROPERTY_MARGIN,&description)==UI_OK && description.kind==UI_VALUE_THICKNESS && (description.flags&UI_PROPERTY_ANIMATABLE),"Margin has typed, animatable metadata");
        const double animated[]={2.5,3.5,4.5,5.5};
        ui_binding_value value{};value.kind=UI_VALUE_THICKNESS;value.geometry=animated;
        require(ui_node_set_property_layer(box.nativeHandle(),UI_PROPERTY_MARGIN,UI_PRECEDENCE_ANIMATION,&value)==UI_OK,"Margin animation layer");
        box.setMargin({-1.25,2.25,3.25,4.25});
        require(box.margin().left==2.5,"Animation preserves visible value over updated Margin base");
        require(ui_node_clear_property_layer(box.nativeHandle(),UI_PROPERTY_MARGIN,UI_PRECEDENCE_ANIMATION)==UI_OK && box.margin().left==-1.25,"Removing animation restores current base Thickness");
        try {box.setMargin({std::numeric_limits<double>::quiet_NaN(),0,0,0});require(false,"NaN Margin accepted");} catch(const sunfleck::Error&) {}
        require(box.margin().left==-1.25,"Invalid Margin preserves existing effective value");
        double extent=40.125;
        sunfleck::PropertyModel lengths(app); lengths.property("Extent",[&]{return extent;});
        lengths.bind(box,UI_PROPERTY_WIDTH,"Extent",UI_BIND_ONE_WAY);
        require(box.width()==extent,"Scalar double source converts to a typed pixel length");
        extent=42.375; lengths.notify("Extent"); require(box.width()==extent,"Fractional length binding updates");
        try { box.setWidth(std::numeric_limits<double>::quiet_NaN()); require(false,"NaN length accepted"); } catch(const sunfleck::Error&) {}
        require(box.width()==extent,"Invalid length leaves active binding and effective value intact");
        box.setWidth(ui_length{0,UI_LENGTH_AUTO});
        require(box.lengthValue(UI_PROPERTY_WIDTH).unit==UI_LENGTH_AUTO,"Typed C++ Auto setter");
        const auto stale=resource; resource[5]=12;
        sunfleck::App old_resource_app(UI_SOFTWARE,true);
        require(ui_app_load_fleck_resource(old_resource_app.nativeHandle(),resource.data(),resource.size(),&diagnostic)==UI_ERROR_VERSION_MISMATCH,"Pre-Thickness resources are explicitly rejected");
        resource=stale;
    }
}
static void incremental_layout() {
    ui_node root{nullptr, UI_STACK_PANEL}, first{nullptr, UI_BUTTON}, second{nullptr, UI_BUTTON};
    root.children = {&first, &second}; first.parent = second.parent = &root;
    first.text = L"First"; second.text = L"Second";
    first.layout.horizontal = 1; first.layout.horizontal_set = true;
    auto style = builtin_palette(UI_BUILTIN_FLUENT_2, false, false);
    auto shape = builtin_themes[0].shape;
    std::vector<FillRectCommand> commands;
    std::vector<ui_node*> interactive, scrollable;
    unsigned dpi = 96;
    layout::Rect area{0, 0, 400, 300};
    const auto draw = [&] {
        commands.clear();
        render_tree(root, area, style, shape, dpi, nullptr, false, false,
            &first, nullptr, commands, interactive, scrollable);
    };
    draw();
    auto first_measure = first.layout_cache.measures, second_measure = second.layout_cache.measures;
    auto first_arrange = first.layout_cache.arranges;
    const auto first_bounds = first.bounds;
    draw();
    require(first.layout_cache.measures == first_measure && second.layout_cache.measures == second_measure &&
        first.layout_cache.arranges == first_arrange, "Unchanged frame reuses measurement and arrangement");
    first.enabled = false; style.colors[UI_THEME_PRIMARY] ^= 0xffffff;
    draw();
    require(first.layout_cache.measures == first_measure && first.layout_cache.arranges == first_arrange &&
        interactive.size() == 1 && interactive.front() == &second, "Appearance/input updates preserve layout and rebuild hit targets");
    first.layout.horizontal = 3; first.layout.horizontal_set = true;
    draw();
    require(first.layout_cache.measures == first_measure && first.layout_cache.arranges > first_arrange &&
        first.bounds.left > first_bounds.left, "Alignment only recomputes arrangement");
    first.text = L"A much longer first button label";
    draw();
    require(first.layout_cache.measures > first_measure && second.layout_cache.measures == second_measure,
        "Content invalidates its ancestor path without measuring an unchanged sibling");
    auto old_second_top = second.bounds.top;
    first.height = 80;
    draw();
    require(second.bounds.top > old_second_top && second.layout_cache.measures == second_measure,
        "Changed desired size rearranges sibling using its cached measurement");
    auto current = second.layout_cache.measures;
    dpi = 144; draw();
    require(second.layout_cache.measures > current, "DPI change invalidates cached dimensions");
    current = second.layout_cache.measures; style.control_height += 4; draw();
    require(second.layout_cache.measures > current, "Theme metrics invalidate cached dimensions");
    current = second.layout_cache.measures; ++text_resource_revision; draw();
    require(second.layout_cache.measures > current, "Registered font change invalidates cached dimensions");
    current = second.layout_cache.measures; area.right += 50; draw();
    require(second.layout_cache.measures == current, "Window resize reuses unconstrained intrinsic dimensions");
    std::swap(root.children[0], root.children[1]); draw();
    require(second.bounds.top < first.bounds.top, "Child reordering updates arranged geometry");
    current = second.layout_cache.measures;
    invalidate_layout(second, UI_PROPERTY_AFFECTS_MEASURE); draw();
    require(second.layout_cache.measures > current, "Component metadata invalidates measurement without a built-in field change");
}

static void expander_chevrons() {
    auto palette = builtin_palette(UI_BUILTIN_FLUENT_2, false, false);
    palette.colors[UI_THEME_PANEL] = 0xffffff;
    palette.colors[UI_THEME_TEXT] = 0;
    constexpr struct { ui_expand_direction direction; int dx, dy; } cases[] = {
        {UI_EXPAND_DOWN, 0, 1}, {UI_EXPAND_UP, 0, -1}, {UI_EXPAND_LEFT, -1, 0}, {UI_EXPAND_RIGHT, 1, 0}
    };
    for (auto [direction, dx, dy] : cases) {
        for (bool expanded : {false, true}) {
            ui_node panel{nullptr, UI_EXPANDER};
            panel.header = L"Details";
            panel.expand_direction = direction;
            panel.expanded = expanded;
            std::vector<FillRectCommand> commands;
            std::vector<ui_node*> hits, scroll;
            render_tree(panel, {0, 0, 480, 240}, palette, builtin_themes[0].shape, 192,
                        nullptr, false, false, nullptr, nullptr, commands, hits, scroll);
            std::vector<uint8_t> pixels;
            rasterize(pixels, 480, 240, commands);
            const auto header = panel.expander_header_hit;
            const int x = header.left + 32, y = (header.top + header.bottom) / 2;
            // Compare opposite pixels across the center. Only the tip breaks symmetry on its axis.
            const auto ink = [&](int column, int row) {
                return pixels.at(4 * ((y + row) * 480 + x + column)) < 128;
            };
            const int horizontal = ink(3, 0) - ink(-4, 0);
            const int vertical = ink(0, 3) - ink(0, -4);
            require(horizontal == (expanded ? dx : 1) && vertical == (expanded ? dy : 0),
                    "Expander chevron points to the title when collapsed and to the content when expanded");
        }
    }
}

static void expander_layout_and_input() {
    sunfleck::App app(UI_SOFTWARE, true);
    app.loadFleck("<Window xmlns='urn:sunfleck:v1'><StackPanel Spacing='0'>"
        "<Expander Id='details' Header='Details' ExpandDirection='Up'>"
        "<Expander.Content><Button Id='content' Height='60'/></Expander.Content></Expander>"
        "<Label Id='below' Text='Below'/></StackPanel></Window>");
    const auto expander = app.findFleckNode("details");
    auto* header = expander.nativeHandle();
    auto* content = app.findFleckNode("content").nativeHandle();
    auto* below = app.findFleckNode("below").nativeHandle();
    bool expanded = false;
    sunfleck::PropertyModel model(app);
    model.property("Expanded", [&] { return expanded; }, [&](bool value) { expanded = value; });
    model.bind(expander, UI_PROPERTY_IS_EXPANDED, "Expanded");
    app.openWindow();
    app.poll(0);
    const auto collapsed_top = below->bounds.top;
    require(!content->is_visible() && !content->accepts_input(), "Collapsed Expander hides content and input");

    const int x = header->visible.left + 8, y = header->visible.top + 8;
    require(ui_host_pointer(app.nativeHandle(), UI_POINTER_DOWN, x, y) == UI_OK &&
            ui_host_pointer(app.nativeHandle(), UI_POINTER_UP, x, y) == UI_OK, "Expander header click");
    app.poll(0);
    require(expanded && content->bounds.bottom <= header->visible.top && below->bounds.top > collapsed_top,
        "Up Expander lays out content above the header and writes back IsExpanded");
    require(ui_host_key_event(app.nativeHandle(), UI_HOST_ACTIVATE, 0) == UI_OK, "Expander keyboard activation");
    app.poll(0);
    require(!expanded && below->bounds.top == collapsed_top && !content->is_visible(),
        "Expander collapse restores the original layout");
}

static void command_bar_overflow() {
    sunfleck::App app(UI_SOFTWARE,true);
    constexpr auto source = R"(<Window xmlns="urn:sunfleck:v1">
        <StackPanel Id="root" IsFocusScope="true" Spacing="4">
          <CommandBar Id="bar" Padding="4" Spacing="4" Text="更多命令">
            <Button Id="keep" Content="Save" Width="80" Overflow="Never"/>
            <Separator/>
            <Button Id="disabled" Content="Print" Width="80" IsEnabled="false"/>
            <ToggleButton Id="pin" Text="Pin" Width="80"/>
            <Button Id="last" Content="Last" Width="80" HorizontalAlignment="Right"/>
            <Button Id="extra" Content="Extra" Width="80" Overflow="Always"/>
          </CommandBar>
          <Button Id="after" Content="After"/>
          <CommandBar Id="equal" Spacing="0" IsEqualWidth="true">
            <Button Id="short" Content="S"/><Button Id="long" Content="A longer label"/>
          </CommandBar>
        </StackPanel></Window>)";
    fleck::Page page;
    ui_fleck_diagnostic diagnostic{};
    require(fleck::parse(source,page,diagnostic),diagnostic.message);
    const auto binary = fleck::compile_resource(page);
    auto* host = app.nativeHandle();
    require(ui_app_load_fleck_resource(host,binary.data(),binary.size(),&diagnostic)==UI_OK,diagnostic.message);
    app.openWindow();
    const auto get = [&](const char* id) { return app.findFleckNode(id).nativeHandle(); };
    auto* bar = get("bar");
    auto* pin = get("pin");
    auto* extra = get("extra");
    const auto resize = [&](unsigned width,unsigned height,unsigned dpi) {
        require(ui_host_resize(host,width*dpi/96,height*dpi/96,dpi)==UI_OK,"CommandBar resize");
        app.poll(0);
    };
    const auto key = [&](ui_host_key k) {
        require(ui_host_key_event(host,k,0)==UI_OK,"CommandBar keyboard");
        app.poll(0);
    };
    const auto focused = [&] {
        ui_node* result = nullptr;
        require(ui_node_get_logical_focus(get("root"),&result)==UI_OK,"CommandBar logical focus");
        return result;
    };
    const auto click = [&](layout::Rect r) {
        const int x = (r.left+r.right)/2, y = (r.top+r.bottom)/2;
        require(ui_host_pointer(host,UI_POINTER_DOWN,x,y)==UI_OK &&
                ui_host_pointer(host,UI_POINTER_UP,x,y)==UI_OK,"CommandBar pointer");
        app.poll(0);
    };
    int calls = 0;
    require(ui_node_set_action(extra,[](ui_node*,void* count){++*static_cast<int*>(count);},&calls)==UI_OK,
            "Overflow keeps original action target");
    for (unsigned dpi : {96u,120u,144u,192u}) {
        resize(760,420,dpi);
        require(!pin->in_overflow && extra->in_overflow && !extra->visible.right &&
                get("last")->bounds.left > pin->bounds.right+100 &&
                get("last")->bounds.right <= bar->viewport.left,"CommandBar trailing group and Always");
        const auto a=get("short")->bounds, b=get("long")->bounds;
        require(std::abs((a.right-a.left)-(b.right-b.left))<=1 && a.right==b.left,"Equal command slots");
        require(ui_node_focus(pin)==UI_OK,"Focus inline pin");
        resize(196,420,dpi);
        require(!get("keep")->in_overflow && pin->overflow_hidden() && focused()==bar,
                "Auto overflow redirects focus to More");
        require(ui_node_focus(pin)==UI_ERROR_INVALID_STATE,"Closed commands cannot receive focus");
        key(UI_HOST_DOWN);
        require(bar->expanded && focused()==pin && pin->visible.top>=bar->bounds.bottom-5*int(dpi)/96,
                "Open menu and skip disabled command");
        key(UI_HOST_DOWN);
        require(focused()==get("last"),"Arrow traverses original order");
        key(UI_HOST_END);
        require(focused()==extra,"End reaches last overflow command");
        key(UI_HOST_HOME);
        require(focused()==pin,"Home skips disabled overflow commands");
        key(UI_HOST_ESCAPE);
        require(!bar->expanded && focused()==bar && !pin->visible.right,"Escape restores More");
        key(UI_HOST_ACTIVATE);
        const auto previous=pin->value;
        key(UI_HOST_ACTIVATE);
        require(!bar->expanded && focused()==bar && pin->value!=previous,"Overflow toggle acts once");
        key(UI_HOST_TAB);
        require(focused()==get("after"),"Tab exits bar as one stop");
        click(bar->viewport);
        require(bar->expanded && extra->visible.right>extra->visible.left,"Click opens menu");
        click(extra->visible);
        require(!bar->expanded && calls==1,"Overflow action executes exactly once");
        calls=0;
        click(bar->viewport);
        click({0,0,2,2});
        require(!bar->expanded,"Outside press closes overflow");
    }
    resize(196,150,96);
    require(ui_node_focus(bar)==UI_OK,"Focus More");
    key(UI_HOST_UP);
    require(bar->scroll_limit>0 && focused()==extra && extra->visible.bottom>extra->visible.top &&
            bar->offset>0,"Menu scrolls to last keyboard target");
    require(ui_host_scroll(host,extra->visible.left+2,extra->visible.top+2,-1000)==UI_OK,
            "Scroll overflow surface");
    app.poll(0);
    require(bar->offset==0 && !extra->visible.right,"Wheel scroll reaches first command");
    key(UI_HOST_ESCAPE);
    resize(84,260,96);
    require(get("keep")->visible.right>get("keep")->visible.left &&
            get("keep")->visible.right<=bar->viewport.left && bar->viewport.right>bar->viewport.left,
            "Narrow bar preserves disjoint Never and More targets");
    resize(760,420,96);
    require(ui_node_focus(get("keep"))==UI_OK,"Focus first command");
    key(UI_HOST_RIGHT);
    require(focused()==pin,"Horizontal navigation skips disabled command and separator");
    key(UI_HOST_END);
    require(focused()==bar,"End reaches More");
    key(UI_HOST_HOME);
    require(focused()==get("keep"),"Home reaches first command");
    require(ui_node_focus(bar)==UI_OK,"Focus More before changing overflow policy");
    ui_binding_value mode{};
    mode.kind=UI_VALUE_STRING;
    mode.string="Auto";
    require(ui_node_set_property(extra,UI_PROPERTY_OVERFLOW,&mode)==UI_OK,"Change overflow policy");
    app.poll(0);
    require(!bar->viewport.right && !extra->in_overflow && focused()==get("keep"),
            "Unneeded More disappears and restores keyboard navigation");
    key(UI_HOST_LEFT);
    require(focused()==extra,"Left wraps through the trailing group");
}

static void command_defaults() {
    sunfleck::App app(UI_SOFTWARE,true);
    app.loadFleck(R"(<Window xmlns="urn:sunfleck:v1" Width="1280" Height="800">
        <Window.Resources><ResourceDictionary>
          <ResourceDictionary.MergedDictionaries><ResourceDictionary Source="sunfleck:Standard"/></ResourceDictionary.MergedDictionaries>
          <Style Key="Align" TargetType="Button"><Setter Property="TextAlignment" Value="Left"/></Style>
        </ResourceDictionary></Window.Resources>
        <StackPanel Spacing="2" Id="root">
          <Button Id="stop" Content="停"/>
          <ToggleButton Id="pin" Text="Pin"/>
          <Button Id="styled" Style="Align" Content="Left"/>
          <Button Id="primary" Style="SfAction" Content="Primary action"/>
          <Button Id="icon"><Image Stretch="Uniform"/></Button>
          <Button Id="group" Width="146"><StackPanel Id="row" Orientation="Horizontal"><Image Id="glyph"/>
            <Label Id="word" Text="停止"/></StackPanel></Button>
          <Button Id="stretch" HorizontalAlignment="Stretch" Content="Stretch"/>
          <Flex Width="686" Spacing="0"><Button Id="a" Content="A"/><Button Id="b" Content="Longer command"/></Flex>
          <StackPanel Orientation="Horizontal"><Button Content="查看日志"/>
            <Button Id="english" Content="Open configuration folder"/></StackPanel>
          <Button Id="pad" Padding="0" Content="Longer command"/>
          <ToggleButton Id="padToggle" Padding="3" Text="Longer command"/>
          <Button Id="cap" MaxWidth="76" Content="Longer command"/>
          <Button Id="min" MinWidth="108" Content="A"/>
          <Label Id="regular" Text="Label"/>
        </StackPanel></Window>)");
    auto node = [&](const char* id) { return app.findFleckNode(id); };
    auto bounds = [&](const char* id) { return node(id).nativeHandle()->bounds; };
    auto width = [&](const char* id) { auto b=bounds(id); return b.right-b.left; };
    auto alignment = [&](const char* id) { return node(id).propertyValue(UI_PROPERTY_TEXT_ALIGNMENT).integer; };
    require(alignment("stop")==UI_TEXT_ALIGN_CENTER && alignment("pin")==UI_TEXT_ALIGN_CENTER &&
            alignment("regular")==UI_TEXT_ALIGN_LEFT && alignment("styled")==UI_TEXT_ALIGN_LEFT,"Typed defaults and style");
    ui_binding_value right{}; right.kind=UI_VALUE_ENUM; right.integer=UI_TEXT_ALIGN_RIGHT;
    node("root").setPropertyValue(UI_PROPERTY_TEXT_ALIGNMENT,right);
    require(alignment("pin")==UI_TEXT_ALIGN_RIGHT && alignment("styled")==UI_TEXT_ALIGN_LEFT,"Explicit parent wins over fallback");
    node("root").clearProperty(UI_PROPERTY_TEXT_ALIGNMENT);
    node("pin").setPropertyValue(UI_PROPERTY_TEXT_ALIGNMENT,right);
    node("pin").clearProperty(UI_PROPERTY_TEXT_ALIGNMENT);
    ui_binding_value base{};
    require(ui_node_get_base_property(node("pin").nativeHandle(),UI_PROPERTY_TEXT_ALIGNMENT,&base)==UI_OK &&
            base.integer==UI_TEXT_ALIGN_CENTER && alignment("pin")==UI_TEXT_ALIGN_CENTER,"Clear restores center");
    app.openWindow();
    for (int theme=0;theme<UI_BUILTIN_THEME_COUNT;++theme) for (int dark:{0,1}) for (int compact:{0,1}) {
        require(ui_app_set_builtin_theme(app.nativeHandle(),ui_builtin_theme(theme),dark,compact)==UI_OK,"Palette");
        for (unsigned dpi:{96u,120u,144u,192u}) {
            const auto px=[&](int x){return int((x*dpi+48)/96);};
            require(ui_host_resize(app.nativeHandle(),px(1280),px(800),dpi)==UI_OK,"Resize command page");
            app.poll(0);
            require(width("stop")==px(compact?56:64) && width("pin")==width("stop"),"Density minimum");
            require(bounds("pin").bottom-bounds("pin").top==px(compact?28:36) &&
                    width("icon")==px(compact?28:36),"Density height and icon-only square");
            require(width("a")==px(343) && std::abs(width("b")-px(343))<=1 &&
                    width("stretch")>px(1000),"Flex remains equal and explicit Stretch fills");
            if (std::abs(width("padToggle")-width("pad")-px(6))>1 ||
                width("cap")!=px(76) || width("min")!=px(108)) {
                std::cerr<<"dpi "<<dpi<<" padding "<<width("padToggle")<<" vs "<<width("pad")
                         <<" cap "<<width("cap")<<" minimum "<<width("min")<<'\n';
                throw std::runtime_error("Padding once, min/max widths");
            }
#ifdef _WIN32
            const auto* english=node("english").nativeHandle();
            TextFormatScope scope(english->resolved_font);
            require(english->text_bounds.right-english->text_bounds.left >=
                    windows_text::measure_width(english->display_text(),dpi),"Auto width cannot trim a fractional advance");
#endif
            const auto group=bounds("group"), row=bounds("row");
            require(std::abs(row.left+row.right-group.left-group.right)<=2 &&
                    std::abs(row.top+row.bottom-group.top-group.bottom)<=2 &&
                    std::abs(bounds("word").left-bounds("glyph").right-px(compact?4:6))<=1,"Command row alignment and gap");
            const auto* primary=node("primary").nativeHandle();
            require(primary->layout_children.size()==1 &&
                    std::abs(primary->layout_cache.arranged.right-primary->layout_cache.arranged.left-
                        primary->layout_children.front()->layout_cache.natural_width)<1,"Template padding counted once");
        }
    }
    const auto narrow=width("stop");
    node("stop").setText("Stop this service"); app.poll(0);
    require(width("stop")>narrow,"Longer localization grows Auto");
    node("stop").setText("停"); app.poll(0);
    require(width("stop")==narrow,"Short localization restores Auto");
    const auto unpadded=width("pad");
    node("pad").clearProperty(UI_PROPERTY_PADDING); app.poll(0);
    require(width("pad")==unpadded+32,"Clearing explicit zero restores Compact inset at 2x");
}

static void keyboard_command_ink() {
    sunfleck::App app(UI_SOFTWARE,true);
    app.setTheme(UI_BUILTIN_FLUENT_2);
    app.loadFleck("<Window xmlns='urn:sunfleck:v1'><StackPanel Foreground='#FFFFFF'>"
                  "<ToggleButton Id='pin' Text='Pin' Width='146'/></StackPanel></Window>");
    app.openWindow();
    auto* host=app.nativeHandle();
    app.poll(0);
    require(ui_host_focus(host,1)==UI_OK && ui_host_key_event(host,UI_HOST_TAB,0)==UI_OK,"Focus toggle");
    app.poll(0);
    auto pin=app.findFleckNode("pin");
    const auto b=pin.nativeHandle()->bounds;
    const int cx=(b.left+b.right)/2;
    auto pixel=[&](int x,int y) {
        uint32_t width=0,height=0;
        const auto* frame=ui_host_pixels(host,&width,&height);
        require(frame && unsigned(x)<width && unsigned(y)<height,"Read focused command");
        return frame[4*(y*width+x)];
    };
    const auto face=pixel(cx,b.bottom-4);
    if (face>=80 || pixel(cx,b.top+2)<=220) {
        std::cerr<<"Toggle frame R="<<int(face)<<" inner stroke R="<<int(pixel(cx,b.top+2))<<'\n';
        throw std::runtime_error("Focus preserves the accent face and inner ring");
    }
    int ink=0;
    for (int y=b.top+6;y<b.bottom-6;++y)
        for (int x=cx-14;x<=cx+14;++x) ink+=pixel(x,y)>180;
    require(ink>10,"Explicit white foreground is legible at center");
    require(ui_host_key_event(host,UI_HOST_ACTIVATE,0)==UI_OK,"Toggle with keyboard");
    app.poll(0);
    require(pin.nativeHandle()->value && pixel(cx,b.bottom-4)>220,"Checked mark survives focus and inherited Foreground");
}

static void wrapped_host_cache() {
    const auto palette=builtin_palette(UI_BUILTIN_FLUENT_2,false,false);
    for (auto kind:{UI_INFO_BAR,UI_CONTENT_CONTROL,UI_CONTENT_PRESENTER}) {
        ui_node parent{nullptr,UI_STACK_PANEL}, host{nullptr,kind};
        parent.children={&host}; host.parent=&parent;
        host.text=L"A wrapped text paragraph with several words across the available space. This line must reflow.";
        auto height=[&](double width){return measure_tree_height(parent,width,palette,builtin_themes[0].shape,96);};
        const auto wide=height(640);
        require(height(140)>wide && height(640)==wide,"Text host caches include available width");
        const auto work=host.layout_cache.measures;
        require(height(640)==wide && host.layout_cache.measures==work,"Unchanged host reuses cached measurement");
    }
}

static void indexed_fleck_names() {
    const auto page = [](int count, const std::string& tail) {
        std::string xml = "<Window xmlns='urn:sunfleck:v1'><StackPanel><Label Id='caption' Anchor='target'/>";
        for (int i=0; i<count; ++i)
            xml += "<Border Id='row" + std::to_string(i) + "' Height='1'/>";
        return xml + tail + "</StackPanel></Window>";
    };
    sunfleck::App app(UI_SOFTWARE,true);
    const std::string target = "<TextBox Id='target'/>";
    app.loadFleck(page(30,target));
    app.openWindow();
    auto* input = app.findFleckNode("target").nativeHandle();
    for (int count : {31, 255, 29}) {
        app.refreshFleck(page(count,target));
        require(app.findFleckNode("target").nativeHandle()==input &&
                app.findFleckNode("caption").nativeHandle()->anchor==input, "Refresh preserves scoped anchor identity");
        for (const auto& invalid : {page(40,target+target),page(40,""),page(40,target+"<Border Id='row0'/>")}) {
            ui_fleck_diagnostic d{};
            require(ui_app_refresh_fleck(app.nativeHandle(),invalid.data(),invalid.size(),nullptr,&d)==UI_ERROR_INVALID_ARGUMENT &&
                    app.findFleckNode("caption").nativeHandle()->anchor==input, "Invalid named refresh preserves committed tree");
        }
    }
}

int main() {
    try {
        indexed_fleck_names();
        command_bar_overflow();
        command_defaults();
        keyboard_command_ink();
        wrapped_host_cache();
        retired_node_kinds();
        compact_text_ink();
        hosted_combo_and_spinner();
        control_options_and_rendering();
        grid_layers();
        grid_tracks();
        shared_grid_sizes();
        content_tabs();
        sibling_z_order();
        panel_orientation();
        canvas_offsets();
        overflow_clip();
        visual_content();
        expander_chevrons();
        expander_layout_and_input();
        fractional_scroll();
        two_axis_scroll();
        glass_navigation_appearance();
        scrollbar_theme_appearance();
        custom_panel();
        viewbox_scale();
        drawing_objects();
        layout_transform();
        render_transform();
        transformed_clip_and_popup();
        subtree_opacity();
        rgba_stretch();
        fractional_edges();
        fractional_margin();
        width_contract();
        fractional_metrics();
        unbounded_measurement();
        fractional_dock_minimum();
        incremental_layout();
        sunfleck::App app(UI_SOFTWARE, true);
        auto xml = [](std::string content) { return "<Window xmlns='urn:sunfleck:v1' Width='400' Height='300'>" + content + "</Window>"; };
        app.loadFleck(xml("<Grid Id='root' Height='200'><TextBlock Id='text' Width='100' Height='20' Margin='10,20,30,40' HorizontalAlignment='Center' VerticalAlignment='Bottom'/></Grid>"));
        app.openWindow(); app.poll(0);
        auto bounds = [&](const char* id) { return app.findFleckNode(id).nativeHandle()->bounds; };
        auto root = bounds("root"), text = bounds("text");
        require(text.left == root.left + 10 + (root.right - root.left - 40 - 100)/2, "Center alignment inside asymmetric margin");
        require(text.top == root.bottom - 40 - 20, "Bottom alignment");
        auto node = app.findFleckNode("text");
        node.setHorizontalAlignment("Stretch"); node.setVerticalAlignment("Stretch"); node.setWidth(-1); node.setHeight(-1);
        app.poll(0); text = bounds("text");
        require(text.left == root.left + 10 && text.right == root.right - 30 && text.top == root.top + 20 && text.bottom == root.bottom - 40, "Stretch inside margin");
        node.setMaxWidth(150); node.setMaxHeight(70); app.poll(0); text = bounds("text");
        require(text.right-text.left == 150 && text.bottom-text.top == 70, "Maximum constrains stretched size");
        node.setWidth(10); node.setMinWidth(50); node.setHeight(5); node.setMinHeight(25); app.poll(0); text = bounds("text");
        require(text.right-text.left == 50 && text.bottom-text.top == 25, "Minimum constrains explicit size");
        try { node.setMaxWidth(20); require(false, "Invalid min/max accepted"); } catch(const sunfleck::Error&) {}
        require(node.maxWidth()==150, "Invalid layout update mutated node");
        node.setMargin({-5, -6, -5, -6}); app.poll(0); text=bounds("text");
        require(text.left==root.left-5 && text.top==root.top-6, "Negative margins");

        int width=80; ui_thickness margin{4,4,4,4}; std::string alignment="Right";
        sunfleck::PropertyModel model(app);
        model.property("Width", [&]{return width;});
        model.property("Margin", [&]{return margin;});
        model.property("Alignment", [&]{return alignment;});
        model.bind(node, UI_PROPERTY_WIDTH, "Width", UI_BIND_ONE_WAY);
        model.bind(node, UI_PROPERTY_MARGIN, "Margin", UI_BIND_ONE_WAY);
        model.bind(node, UI_PROPERTY_HORIZONTAL_ALIGNMENT, "Alignment", UI_BIND_ONE_WAY);
        app.poll(0); text=bounds("text");
        require(text.right-text.left==80 && text.right==root.right-4, "Bound layout properties");
        require(ui_node_clear_binding(node.nativeHandle(), UI_PROPERTY_WIDTH)==UI_OK, "Layout binding clear");
        require(ui_node_clear_binding(node.nativeHandle(), UI_PROPERTY_HEIGHT)==UI_OK, "Existing height binding clear");

        app.refreshFleck(xml("<StackPanel Id='root' Spacing='5'><TextBlock Id='one' Height='10' Margin='1,2,3,4'/><TextBlock Id='two' Height='20' Margin='6,7'/></StackPanel>"));
        app.poll(0); root=bounds("root");
        require(bounds("one").top==root.top+2, "Stack top margin");
        require(bounds("two").top==bounds("one").bottom+4+5+7, "Margins participate in stack measurement");
        app.refreshFleck(xml("<Flex Id='root' Height='100' Spacing='5'><TextBlock Id='one' Width='60' Height='20' Margin='4' VerticalAlignment='Center'/><TextBlock Id='two' Width='80' Height='30' VerticalAlignment='Bottom'/></Flex>"));
        app.poll(0); root=bounds("root");
        require(bounds("two").left==root.left+68+5, "Fixed width participates in Flex tracks");
        require(bounds("one").top==root.top+40 && bounds("two").bottom==root.bottom, "Flex vertical alignment");
        require(ui_host_resize(app.nativeHandle(),800,600,192)==UI_OK,"DPI resize"); app.poll(0);
        require(bounds("one").right-bounds("one").left==120, "Width DPI scaling");
        require(ui_host_resize(app.nativeHandle(),400,300,96)==UI_OK,"Restore DPI");
        app.refreshFleck(xml("<StackPanel Id='root'><Button Id='one' Content='Legacy'/><Button Id='two' Content='Stretch' HorizontalAlignment='Stretch'/></StackPanel>")); app.poll(0);
        require(bounds("two").right==bounds("root").right && bounds("one").right<bounds("two").right, "Explicit Stretch overrides legacy button width");
        app.refreshFleck(xml("<StackPanel Spacing='7'><DockPanel Id='root' Spacing='0'><TextBlock Id='one' Dock='Left' Height='30'/><Slider Id='two' Dock='Right' Height='30'/></DockPanel><TextBlock Id='after' Height='20'/></StackPanel>")); app.poll(0);
        require(bounds("root").bottom-bounds("root").top==30, "DockPanel Auto height follows side-by-side children without a minimum floor");
        require(bounds("after").top==bounds("root").bottom+7, "DockPanel leaves no excess space before following sibling");
        app.findFleckNode("one").setHeight(12); app.findFleckNode("two").setHeight(18); app.poll(0);
        require(bounds("root").bottom-bounds("root").top==18, "DockPanel shrinks after child height changes");
        app.findFleckNode("root").setMinHeight(40); app.poll(0);
        require(bounds("root").bottom-bounds("root").top==40, "DockPanel respects explicit minimum height");
        app.refreshFleck(xml("<StackPanel><DockPanel Id='root' Spacing='3' Padding='2' HorizontalAlignment='Left'><TextBlock Dock='Left' Width='10' Height='80'/><TextBlock Dock='Top' Width='40' Height='20'/><TextBlock Dock='Bottom' Width='30' Height='10'/><TextBlock Width='25' Height='15' Margin='1,2'/></DockPanel></StackPanel>")); app.poll(0);
        require(bounds("root").bottom-bounds("root").top==84, "Earlier side dock height is not added to subsequent top/bottom heights");
        require(bounds("root").right-bounds("root").left==57, "DockPanel desired width respects dock order and padding");
        app.refreshFleck(xml("<StackPanel><DockPanel Id='root' Spacing='3' Padding='2'><TextBlock Dock='Top' Height='20'/><TextBlock Dock='Left' Height='50'/><TextBlock Dock='Bottom' Height='10'/><TextBlock Height='15' Margin='1,2'/></DockPanel></StackPanel>")); app.poll(0);
        require(bounds("root").bottom-bounds("root").top==77, "Top dock consumption precedes side dock height");
        require(ui_host_resize(app.nativeHandle(),800,600,192)==UI_OK,"Dock DPI resize"); app.poll(0);
        require(bounds("root").bottom-bounds("root").top==154, "DockPanel Auto measurement scales with DPI");
        require(ui_host_resize(app.nativeHandle(),400,300,96)==UI_OK,"Restore Dock DPI");
        app.refreshFleck(xml("<StackPanel><DockPanel Id='root' Padding='2'/></StackPanel>")); app.poll(0);
        require(bounds("root").bottom-bounds("root").top==4, "Empty DockPanel only requires padding");
        {
            sunfleck::App dockApp(UI_SOFTWARE, true);
            dockApp.loadFleck(xml("<DockHost Id='dock'><DockGroup><DockDocument Id='doc'/></DockGroup></DockHost>"));
            auto doc = dockApp.findFleckNode("doc"); doc.setMinWidth(180); doc.setMinHeight(90);
            auto* workspace = dockApp.findFleckNode("dock").nativeHandle()->workspace;
            require(workspace && workspace->items[0]->min_width == 180 && workspace->items[0]->min_height == 90, "Dock item constraints follow property changes");
        }

        app.refreshFleck(xml("<StackPanel><DockPanel Id='root' Spacing='0'><TextBlock Id='one' Text='70' Height='30'/><Slider Id='two' Height='30'/></DockPanel></StackPanel>")); app.poll(0);
        const int intrinsic = bounds("one").right-bounds("one").left;
#ifdef _WIN32
        require(intrinsic == int(std::lround(windows_text::measure_width(L"70",96))), "Dock TextBlock Auto width rounds measured text at the paint boundary");
#else
        require(intrinsic == text_width(L"70", 96), "Dock TextBlock Auto width equals measured text");
#endif
        require(bounds("two").left == bounds("one").right, "Dock consumes intrinsic text width");
        app.findFleckNode("one").setWidth(60); app.poll(0);
        require(bounds("one").right-bounds("one").left == 60 && bounds("two").left==bounds("one").right, "Explicit Width changes both text bounds and Dock slot");
        app.findFleckNode("one").setWidth(-1); app.poll(0);
        require(bounds("one").right-bounds("one").left == intrinsic, "Setting Width back to Auto restores text measurement");
        app.findFleckNode("one").setText("A longer label"); app.poll(0);
        require(bounds("one").right-bounds("one").left > intrinsic, "Content changes update intrinsic width");
        app.refreshFleck(xml("<StackPanel><WrapPanel><TextBlock Id='one' Text='70' Width='Auto'/></WrapPanel></StackPanel>")); app.poll(0);
        require(bounds("one").right-bounds("one").left == intrinsic, "WrapPanel uses TextBlock content width");

        for (const char* attrs : {"Weight='Auto'", "Width='-2'", "MaxWidth='10000001'", "MinWidth='100' MaxWidth='20'", "MinHeight='40' MaxHeight='10'", "Margin='1,2,3'", "Margin='x'", "Margin='10000001'", "HorizontalAlignment='Bottom'", "VerticalAlignment='Right'", "Width='{Binding W, Mode=TwoWay}'"}) {
            fleck::Page page; ui_fleck_diagnostic d{};
            require(!fleck::parse(xml(std::string("<TextBlock ")+attrs+"/>"),page,d),"Invalid layout accepted");
        }
        return 0;
    } catch (const std::exception& error) { std::cerr<<error.what()<<'\n'; return 1; }
}


