#include "ui_tree.h"
#include "components.h"
#include "adorner_layer.h"
#include "native_control_host.h"
#include "control_glyphs.h"
#include "fluent_icons.h"
#include "utf8_text.h"
#include <numeric>
#include "dwrite_text.h"
#include "dock.h"
#include <cmath>
#include <stdexcept>

void invalidate_layout(ui_node& node, uint32_t flags)
{
    if (flags & UI_PROPERTY_AFFECTS_MEASURE) {
        for (auto* current = &node; current; current = current->parent)
            current->layout_cache.invalidate_measure();
    } else if (flags & UI_PROPERTY_AFFECTS_ARRANGE) {
        node.layout_cache.arrange_valid = false;
    }
}

namespace {
using layout::Rect;
using layout::Box;
using Color = std::array<std::uint8_t, 4>;

Color tint(Color base, const Color& accent, int percent) {
    for (int i = 0; i < 3; ++i)
        base[i] = static_cast<uint8_t>((base[i] * (100 - percent) + accent[i] * percent + 50) / 100);
    return base;
}

double metric_width(const wchar_t* text,unsigned dpi) {
#ifdef _WIN32
    return windows_text::measure_width(text,dpi);
#else
    return text_width(text,dpi);
#endif
}
double metric_height(const wchar_t* text,unsigned dpi,double width) {
#ifdef _WIN32
    return windows_text::measure_height(text,dpi,width);
#else
    return text_height(text,dpi,std::isfinite(width) ? int(std::min(std::ceil(width),double(std::numeric_limits<int>::max()))) : std::numeric_limits<int>::max());
#endif
}
double metric_line_height(unsigned dpi) {
#ifdef _WIN32
    return windows_text::measure_line_height(dpi);
#else
    return text_line_height(dpi);
#endif
}

Rect intersect(Box a, Box b)
{
    return Box{std::max(a.left,b.left),std::max(a.top,b.top),std::min(a.right,b.right),std::min(a.bottom,b.bottom)};
}

Rect inset(Rect bounds, int padding)
{
    return {bounds.left + padding, bounds.top + padding,
            bounds.right - padding, bounds.bottom - padding};
}

Box inset(Box bounds, double padding)
{
    return {bounds.left+padding,bounds.top+padding,bounds.right-padding,bounds.bottom-padding};
}

bool empty(Rect rect)
{
    return rect.left >= rect.right || rect.top >= rect.bottom;
}

bool is_button(ui_node_kind kind)
{
    return kind == UI_BUTTON || kind == UI_TOGGLE_BUTTON;
}

void fill(std::vector<FillRectCommand>& commands, Box bounds, Rect clip, Color color)
{
    const auto visible = intersect(bounds, clip);
    if (!empty(visible)) {
        commands.push_back({visible.left, visible.top, visible.right, visible.bottom, color});
    }
}

// All controls and Dock decorations share the same antialiased coverage.
void rounded(std::vector<FillRectCommand>& commands, Rect area, Rect clip, Color color, int radius)
{
    drawing::rounded(commands, area, clip, color, radius);
}

void tree_chevron(std::vector<FillRectCommand>& commands, Rect area, Rect clip, Color color, ui_expand_direction direction)
{
    control_glyphs::StrokePoints points{{{0.25, 0.375}, {0.5, 0.625}, {0.75, 0.375}}};
    for (auto& [x, y] : points) {
        switch (direction) {
        case UI_EXPAND_UP: y = 1 - y; break;
        case UI_EXPAND_LEFT: std::swap(x, y); x = 1 - x; break;
        case UI_EXPAND_RIGHT: std::swap(x, y); break;
        default: break;
        }
    }
    control_glyphs::polyline(commands, area, clip, color, points, 1. / 24);
}

struct Painter {
    GalleryStyle style;
    ThemeShape shape;
    unsigned dpi;
    const ui_node* focus;
    bool keyboard_focus;
    bool caret_visible;
    const ui_node* hovered;
    const ui_node* pressed;
    std::vector<FillRectCommand>& commands;
    std::vector<ui_node*>& interactive;
    std::vector<ui_node*>& scrollable;
    std::vector<ui_node*> popups;
    std::vector<UiOverlay>* overlays = nullptr;
    std::vector<ui_node*>* paint_order = nullptr;
    const std::function<void(ui_node&)>* prepare_dock_content = nullptr;
    const ui_node* dock_surface = nullptr;
    drawing::CommandList* list = nullptr;
    adorners::Pass decorations;

    std::vector<ui_node*> shared_grids;
    const SharedGridSizes* shared = nullptr;

    static void collect_runs(const ui_node& node,uint32_t& start,std::vector<StyledRun>& runs) {
        if (node.visibility==UI_COLLAPSED) return;
        const auto& text=node.text_source ? node.text_source->value : node.text;
        if (!text.empty()) {
            auto format=text_format::effective(node);
            if (!node.is_visible()) { format.foreground_set=true; format.foreground=0; }
            runs.push_back({start,uint32_t(text.size()),std::move(format)}); start+=uint32_t(text.size());
        }
        for (const auto* child:node.children) collect_runs(*child,start,runs);
    }

    static bool button_row(const ui_node& node) {
        return node.kind == UI_STACK_PANEL && node.horizontal_stack() && node.parent &&
               node.parent->kind == UI_BUTTON && !node.parent->component;
    }

    static bool button_content(const ui_node& node) {
        return node.parent && ((node.parent->kind == UI_BUTTON && !node.parent->component) || button_row(*node.parent));
    }

    static bool presents_icon(const ui_node& node) {
        return node.presented_button && is_button(node.presented_button->kind) &&
            !node.presented_button->icon_name.empty() && node.children.empty();
    }

    double default_gap(const ui_node& node) const {
        return scaled(button_row(node) ? (style.control_height <= 28 ? 4 : 6) : style.gap);
    }

    double row_child_width(const ui_node& node, size_t index, double remaining) const {
        const auto& child = *node.layout_children[index];
        const double width = measure_width(child);
        if (!button_row(node) || index+1 != node.layout_children.size() || child.layout.width >= 0 ||
            (child.kind != UI_LABEL && child.kind != UI_TEXT_BLOCK)) return width;
        const auto& l = child.layout;
        return std::min(width,std::max({0.,remaining,scaled(l.min_width+l.margin[0]+l.margin[2])}));
    }

    bool prepare_layout(ui_node& node)
    {
        if (node.kind == UI_GRID) {
            const auto grouped = [](const auto& track) { return !track.group.empty(); };
            if (std::any_of(node.grid.columns.begin(), node.grid.columns.end(), grouped) ||
                std::any_of(node.grid.rows.begin(), node.grid.rows.end(), grouped)) shared_grids.push_back(&node);
        }
        text_format::resolve_for_layout(node);
        node.resolved_runs.clear();
        if (node.kind==UI_TEXT_BLOCK && !node.children.empty()) {
            uint32_t position=0; collect_runs(node,position,node.resolved_runs);
        }
        // Geometry of visible content in another Dock window belongs to that surface.
        // Visibility changes can retire geometry globally; normal paint clears only its own surface.
        if (!node.is_visible()) { node.visible = {}; node.bounds = {}; }
        node.layout_children.clear();
        if (node.kind != UI_EXPANDER || node.expanded) {
            for (auto* child : node.children) {
                // Headers and the closed ComboBox are laid out separately from page content and popup items.
                if (node.kind == UI_TAB_ITEM && node.realized_template && child == node.children.front()) continue;
                if (node.kind == UI_LIST_ITEM && child == node.selection_visual()) continue;
                if (child->visibility != UI_COLLAPSED) node.layout_children.push_back(child);
            }
        }
        auto& cache = node.layout_cache;
        auto& old = cache.inputs;
        const auto parent = node.parent ? node.parent->kind : UI_STACK_PANEL;
        const bool always_overflow = parent == UI_COMMAND_BAR && node.overflow_mode == "Always";
        // Value affects desired geometry only for selectors, splits and trees.
        const unsigned value = node.kind == UI_TAB_VIEW || node.kind == UI_NAVIGATION_VIEW ||
            node.kind == UI_SPLIT_VIEW || node.kind == UI_DOCK_SPLIT ? node.value : 0;
        const bool alignment_changed = old.layout.horizontal != node.layout.horizontal ||
            old.layout.vertical != node.layout.vertical || old.layout.horizontal_set != node.layout.horizontal_set ||
            old.parent_kind != parent;
        const auto& before = old.layout;
        const auto& after = node.layout;
        const bool dimensions_changed = before.width != after.width || before.min_width != after.min_width ||
            before.max_width != after.max_width || before.min_height != after.min_height ||
            before.max_height != after.max_height || before.margin != after.margin;
        const bool runs_changed=old.runs.size()!=node.resolved_runs.size() || !std::equal(old.runs.begin(),old.runs.end(),node.resolved_runs.begin(),[](const auto& a,const auto& b){return a.start==b.start && a.length==b.length && a.format.same_metrics(b.format);});
        // Changing glyphs preserves geometry. Adding or removing the slot
        // invalidates intrinsic widths, including template presenters.
        // Legacy UI_ICON bitmaps use the old image slot, even when switching
        // back and forth between a named glyph and a retained bitmap.
        const bool image_slot = (node.kind == UI_IMAGE && !node.image.rgb.empty()) ||
            !node.icon_name.empty() || presents_icon(node);
        bool changed = !cache.initialized || runs_changed || (old.layout.horizontal==0)!=(node.layout.horizontal==0) || !old.font.same_metrics(node.resolved_font) || dimensions_changed || old.text != node.display_text() ||
            old.equal_width != node.equal_width || old.always_overflow != always_overflow ||
            old.children != node.children || old.height != node.height || old.spacing != node.spacing ||
            old.border_thickness != node.border.thickness || old.padding != node.padding || old.weight != node.weight ||
            old.value != value || old.expanded != node.expanded || old.image != image_slot ||
            old.button_content != button_content(node) || old.component != bool(node.component) || old.kind != node.kind || old.visibility != node.visibility ||
            old.dock != node.dock || old.dpi != dpi || old.gap != style.gap || old.control_height != style.control_height ||
            old.toggle_height != shape.toggle.height || old.toggle_width != shape.toggle.width ||
            old.glass != shape.glass || old.font_revision != text_resource_revision;
        if (changed || alignment_changed) {
            old.equal_width = node.equal_width; old.always_overflow = always_overflow;
            old.font = node.resolved_font;
            old.runs = node.resolved_runs;
            old.border_thickness = node.border.thickness; old.layout = node.layout; old.text = node.display_text(); old.children = node.children;
            old.height = node.height; old.spacing = node.spacing; old.padding = node.padding;
            old.weight = node.weight; old.value = value;
            old.expanded = node.expanded; old.image = image_slot; old.component = bool(node.component); old.button_content = button_content(node);
            old.visibility = node.visibility; old.kind = node.kind; old.parent_kind = parent; old.dock = node.dock;
            old.dpi = dpi; old.gap = style.gap; old.control_height = style.control_height;
            old.toggle_height = shape.toggle.height; old.toggle_width = shape.toggle.width;
            old.glass = shape.glass; old.font_revision = text_resource_revision;
            cache.initialized = true;
        }
        for (auto* child : node.children) changed = prepare_layout(*child) || changed;
        cache.width_dependent_height=(!affine::trivial(node.layout_transform) && node.layout.width<0) || node.height<0 &&
            (node.kind == UI_VIEWBOX || node.kind == UI_EXPANDER || node.panel_callbacks ||
             ((node.kind==UI_TEXT_BLOCK || node.kind==UI_INFO_BAR || (content_host(node.kind) && node.layout_children.empty())) &&
              node.resolved_font.wrapping==UI_TEXT_WRAP) || node.wraps() ||
             (is_container(node.kind) && node.kind!=UI_SCROLL_VIEW && node.kind!=UI_LIST_VIEW && node.kind!=UI_DATA_GRID &&
              std::any_of(node.layout_children.begin(),node.layout_children.end(),[](const auto* child){return child->layout_cache.width_dependent_height;})));
        if (changed) {
            cache.invalidate_measure();
            if (node.kind == UI_TEXT_BLOCK && old.text.size() > TextPages::page_size) {
                node.text_pages = std::make_unique<TextPages>();
            } else {
                node.text_pages.reset();
            }
        }
        else if (alignment_changed) cache.arrange_valid = false;
        return changed;
    }

    bool dock_editor(const ui_node& node) const
    {
        if (!node.accepts_return) { return false; }
        const auto* surface = &node;
        while (surface != dock_surface && surface->parent &&
            (surface->parent->kind == UI_DOCK_DOCUMENT || surface->parent->kind == UI_DOCK_TOOL)) { surface = surface->parent; }
        return surface == dock_surface;
    }

    int px(int size) const
    {
        return size < 0 ? -int((uint64_t(-int64_t(size)) * dpi + 48) / 96) : int((uint64_t(size) * dpi + 48) / 96);
    }

    double scaled(double size) const { return size*dpi/96.0; }

    int gap() const
    {
        return px(style.gap);
    }

    struct ButtonMetrics {
        double minimum, x, y;
        Box inner(Box b) const {
            const double dx = std::min(x, (b.right-b.left)/2);
            const double dy = std::min(y, (b.bottom-b.top)/2);
            return {b.left+dx,b.top+dy,b.right-dx,b.bottom-dy};
        }
    };

    static bool has_padding(const ui_node& node) {
        const auto slot = node.property_slots.find(UI_PROPERTY_PADDING);
        return node.padding != 0 || node.local_properties.test(UI_PROPERTY_PADDING) ||
            (slot != node.property_slots.end() && !slot->second.values.empty());
    }

    ButtonMetrics button_metrics(const ui_node& node) const {
        const bool compact = style.control_height <= 28;
        const auto* child = node.layout_children.empty() ? nullptr : node.layout_children.front();
        const bool icon = (!node.icon_name.empty() && node.display_text().empty()) ||
            (child && (child->kind == UI_IMAGE || child->kind == UI_ICON));
        const bool specified = has_padding(node);
        const double x = icon ? (compact ? 6 : 8) : (compact ? 8 : 12);
        return {scaled(icon ? style.control_height : compact ? 56 : 64),
                scaled(specified ? node.padding : x), scaled(specified ? node.padding : compact ? 2 : 4)};
    }

    int icon_dip() const { return style.control_height <= 28 ? 16 : 20; }

    int indicator_width(const ui_node& node, int height) const {
        const int dip = node.kind == UI_SWITCH ? shape.toggle.width :
                        node.kind == UI_RADIO_BUTTON ? 20 : node.kind == UI_SPINNER ? 32 : 18;
        return control_metric(dip, dpi, node.height >= 0, height);
    }

    int indicator_padding(const ui_node& node) const {
        return node.kind == UI_CHECK_BOX && has_padding(node) ? int(std::round(scaled(node.padding))) : gap();
    }

    double label_width(const ui_node& node) const {
        auto& advance = node.layout_cache.command_text_width;
        if (advance < 0) advance = std::ceil(metric_width(node.display_text().c_str(), dpi));
        return advance;
    }

    int fit_indicator(const ui_node& node, int target, int available) const {
        const int width = std::min(target, available);
        if (node.height < 0 || node.display_text().empty()) return width;
        // Growing a mark in a narrow row must not swallow the label. Keep at
        // least the theme's normal mark and let the regular text trim apply.
        const int normal = indicator_width(node, px(36));
        if (width <= normal) return width;
        const int spare = available - 2 * indicator_padding(node) - gap();
        return std::clamp(spare - int(std::min(label_width(node), double(available))), normal, width);
    }

    double command_width(const ui_node& node) const {
        if (node.display_text().empty()) return px(icon_dip());
        return px(icon_dip()) + px(icon_dip() == 16 ? 4 : 6) + label_width(node);
    }

    double command_height(const ui_node& node) const {
        return std::max(double(px(icon_dip())), node.display_text().empty() ? 0. : metric_line_height(dpi));
    }

    double button_width(const ui_node& node) const {
        const auto m = button_metrics(node);
        // The template root already includes TemplateBinding Padding.
        if (node.component) return std::max(m.minimum, node.layout_children.empty() ? 0. : measure_width(*node.layout_children.front()));
        if (!node.icon_name.empty() && node.layout_children.empty())
            return std::max(m.minimum, command_width(node) + 2*m.x);
        // A single-line renderer trims even when only a fraction of a pixel
        // is missing. Round the intrinsic line up before placing it in a row.
        const double width = node.layout_children.empty() ? std::ceil(metric_width(node.display_text().c_str(), dpi))
                                                          : measure_width(*node.layout_children.front());
        return std::max(m.minimum, width + 2*m.x);
    }

    Color color(const ui_node& node, ui_theme_color token) const
    {
        const bool overridden = (node.theme_override_mask & (1u << token)) != 0;
        return theme_rgb(overridden ? node.theme_overrides[token] : style.colors[token]);
    }

    static std::pair<double,double> stretch_scale(ui_stretch mode, double sx, double sy) {
        if (mode == UI_STRETCH_NONE) return {1,1};
        if (mode == UI_STRETCH_FILL) return {sx,sy};
        const double scale = mode == UI_STRETCH_UNIFORM_TO_FILL ? std::max(sx,sy) : std::min(sx,sy);
        return {scale,scale};
    }

    void image(const GalleryImage& source, Rect area, Rect clip, int maximum, std::optional<ui_stretch> stretch = {}) {
        if (source.rgb.empty() || empty(area)) return;
        int left = area.left, top = area.top;
        double width, height;
        if (stretch) {
            const auto [sx,sy] = stretch_scale(*stretch,double(area.right-left)/source.width,double(area.bottom-top)/source.height);
            width = *stretch == UI_STRETCH_NONE ? scaled(source.width) : sx*source.width;
            height = *stretch == UI_STRETCH_NONE ? scaled(source.height) : sy*source.height;
            left += int(std::round((area.right-left-width)/2));
            top += int(std::round((area.bottom-top-height)/2));
        } else {
            const int size = std::min({px(maximum),area.right-left,area.bottom-top});
            const auto longest = std::max(source.width,source.height);
            width = std::max(1u,size*source.width/longest);
            height = std::max(1u,size*source.height/longest);
        }
        if (width <= 0 || height <= 0) return;
        const auto output = intersect(intersect(area,clip),Box{left,top,left+width,top+height});
        for (int y=output.top; y<output.bottom; ++y) {
            const auto row = std::min(source.height-1,unsigned((double(y)-top)*source.height/height));
            for (int x=output.left; x<output.right; ++x) {
                const auto col = std::min(source.width-1,unsigned((double(x)-left)*source.width/width));
                const auto i = (row*source.width+col)*source.channels;
                const uint8_t alpha = source.channels == 4 ? source.rgb[i+3] : 255;
                if (alpha) commands.push_back({x,y,x+1,y+1,{source.rgb[i],source.rgb[i+1],source.rgb[i+2],alpha},true});
            }
        }
    }

    void icon(std::string_view name, Rect area, Rect clip, Color ink, const ui_node* owner = nullptr,
              std::optional<ui_stretch> stretch = {}) {
        clip = intersect(area, clip);
        if (empty(clip)) return;
        const int w = area.right-area.left, h = area.bottom-area.top;
        int side = std::min({w, h, px(icon_dip())});
        if (stretch) {
            if (*stretch == UI_STRETCH_NONE) side = px(icon_dip());
            else if (*stretch == UI_STRETCH_UNIFORM_TO_FILL) side = std::max(w,h);
            else side = std::min(w,h);
        }
        const bool fill_area = stretch == UI_STRETCH_FILL;
        const int width = fill_area ? w : side, height = fill_area ? h : side;
        const int left = area.left+(w-width)/2, top = area.top+(h-height)/2;
        if (owner && name.starts_with("app:")) {
            const auto target = stretch ? area : Rect{left,top,left+width,top+height};
            image(resolved_icon_image(*owner),target,clip,icon_dip(),stretch.value_or(UI_STRETCH_UNIFORM));
            return;
        }
        const auto visible = intersect(clip,Box{left,top,left+width,top+height});
        if (empty(visible) || !ink[3]) return;
        const unsigned size = std::min<unsigned>(std::max(width,height), fluent_icons::Cache::max_side);
        const int dip = size == unsigned(px(16)) ? 16 : size == unsigned(px(20)) ? 20 : icon_dip();
        const auto mask = fluent_icons::current_cache().mask(name,dip,size);
        if (mask.empty()) return;
        // Reuse coverage at every tint. Emit one rectangle per constant
        // coverage run, without constructing an intermediate RGBA bitmap.
        const bool native_width = unsigned(width) == size;
        for (int y=visible.top; y<visible.bottom; ++y) {
            const auto row = (unsigned(height) == size ? unsigned(y-top) : uint64_t(y-top)*size/height)*size;
            int start = visible.left;
            uint8_t previous = 0;
            for (int x=visible.left; x<=visible.right; ++x) {
                const uint8_t alpha = x == visible.right ? 0 :
                    mask[row + (native_width ? unsigned(x-left) : uint64_t(x-left)*size/width)];
                if (alpha == previous) continue;
                if (previous) {
                    auto pixel = ink;
                    pixel[3] = uint8_t((unsigned(ink[3])*previous + 127)/255);
                    commands.push_back({start,y,x,y+1,pixel,true});
                }
                start = x;
                previous = alpha;
            }
        }
    }

    void command_content(ui_node& node, const ui_node& source, Rect area, Rect clip, Color foreground) {
        node.text_bounds = {};
        if (empty(area)) return;
        const int width = area.right-area.left;
        const int group = int(std::min(double(width),command_width(node)));
        const auto align = node.resolved_font.alignment;
        if (align == UI_TEXT_ALIGN_CENTER) area.left += (width-group)/2;
        if (align == UI_TEXT_ALIGN_RIGHT) area.left += width-group;
        area.right = area.left + group;
        const int side = std::min(group,px(icon_dip()));
        const int gap = px(icon_dip() == 16 ? 4 : 6);
        const bool rtl = node.resolved_font.flow == UI_FLOW_RIGHT_TO_LEFT;
        const int left = rtl ? area.right-side : area.left;
        icon(source.icon_name,{left,area.top,left+side,area.bottom},clip,foreground,&source);
        if (node.display_text().empty() || group <= side+gap) return;
        if (rtl) area.right -= side+gap;
        else area.left += side+gap;
        area.top += std::max(0, (area.bottom-area.top-text_line_height(dpi))/2);
        node.text_bounds = area;
        append_text(commands, area, intersect(area,clip), foreground, dpi, node.display_text().c_str(), true, nullptr, false);
    }

    double measure(const ui_node& node, double available_width = std::numeric_limits<double>::infinity()) const
    {
        TextFormatScope font_scope(node.resolved_font);
        auto& cache = node.layout_cache;
        const double constraint=cache.width_dependent_height ? available_width : 0;
        if (cache.height_valid && cache.height_constraint==constraint) { ++cache.measure_hits; return cache.height; }
        ++cache.measures;
        cache.height_constraint=constraint;
        cache.height = compute_measure(node,available_width);
        cache.height_valid = true;
        return cache.height;
    }

    ui_size layout_source_size(const ui_node& node,double available_width) const
    {
        const auto& l = node.layout;
        const auto& m = node.layout_transform;
        const double horizontal = std::abs(m.m11);
        const double intrinsic = natural_width(node);
        double width = l.width >= 0 ? scaled(l.width) : intrinsic;
        if (l.width < 0 && horizontal > 0 && std::isfinite(available_width)) {
            const double limit = std::max(0.,available_width-scaled(l.margin[0]+l.margin[2]))/horizontal;
            width = l.horizontal == 0 && m.m21 == 0 ? limit : std::min(intrinsic,limit);
        }
        width = std::clamp(width,scaled(l.min_width),scaled(l.max_width));
        const double height = node.height >= 0 ? scaled(node.height) : natural_height(node,width);
        return {width,std::clamp(height,scaled(l.min_height),scaled(l.max_height))};
    }

    double compute_measure(const ui_node& node, double available_width) const
    {
        if (node.visibility == UI_COLLAPSED) return 0;
        const auto& l = node.layout;
        if (!affine::trivial(node.layout_transform)) {
            const auto size = layout_source_size(node,available_width);
            return std::max(0.,std::abs(node.layout_transform.m12)*size.width +
                    std::abs(node.layout_transform.m22)*size.height + scaled(l.margin[1]+l.margin[3]));
        }
        double width=l.width>=0 ? scaled(l.width) : l.horizontal!=0 ? natural_width(node) :
            std::max(0.0,available_width-scaled(l.margin[0])-scaled(l.margin[2]));
        width=std::clamp(width,scaled(l.min_width),scaled(l.max_width));
        const double height = node.height >= 0 ? scaled(node.height) : natural_height(node,width);
        return std::max(0.0, std::clamp(height, scaled(l.min_height), scaled(l.max_height)) + scaled(l.margin[1]) + scaled(l.margin[3]));
    }

    double dock_extent(const ui_node& node, bool horizontal, double available_width = std::numeric_limits<double>::infinity()) const
    {
        const double spacing = node.spacing < 0 ? scaled(style.gap) : scaled(node.spacing);
        double consumed = 0, extent = 0;
        for (std::size_t i = 0; i < node.layout_children.size(); ++i) {
            const auto& child = *node.layout_children[i];
            const double child_width=measure_width(child);
            const bool side=child.dock==UI_DOCK_LEFT || child.dock==UI_DOCK_RIGHT;
            const double desired = horizontal ? child_width : measure(child,side && i+1<node.layout_children.size() ? child_width : available_width);
            const bool consumes_axis = horizontal
                ? child.dock == UI_DOCK_LEFT || child.dock == UI_DOCK_RIGHT
                : child.dock == UI_DOCK_TOP || child.dock == UI_DOCK_BOTTOM;
            // The final child fills the remainder, regardless of its Dock value.
            if (consumes_axis && i + 1 < node.layout_children.size()) {
                consumed += desired + spacing;
                extent = std::max(extent, consumed);
            } else {
                extent = std::max(extent, consumed + desired);
            }
            if (!horizontal && side && i+1<node.layout_children.size() && std::isfinite(available_width))
                available_width=std::max(0.0,available_width-child_width-spacing);
        }
        return extent + 2 * scaled(node.padding);
    }

    double natural_width(const ui_node& node) const
    {
        TextFormatScope font_scope(node.resolved_font);
        auto& cache = node.layout_cache;
        if (cache.natural_width_valid) { ++cache.measure_hits; return cache.natural_width; }
        ++cache.measures;
        cache.natural_width = compute_natural_width(node);
        cache.natural_width_valid = true;
        return cache.natural_width;
    }

    double border_inset(const ui_node& node, unsigned side) const { return node.border.thickness[side] * dpi / 96.0; }

    grid_layout::Axis resolve_tracks(const std::vector<grid_layout::Track>& tracks, std::vector<grid_layout::Demand> demands,
                                    double extent, double spacing, const std::map<std::string,double>* groups) const {
        if (!groups || groups->empty()) return grid_layout::resolve(tracks, std::move(demands), extent, spacing, dpi / 96.0);
        auto effective = tracks;
        for (auto& track : effective) {
            auto it = groups->find(track.group);
            if (it != groups->end()) { track.unit = grid_layout::Unit::pixels; track.value = it->second * 96 / dpi; }
        }
        return grid_layout::resolve(effective, std::move(demands), extent, spacing, dpi / 96.0);
    }

    void prepare_groups(ui_node& root) {
        if (shared_grids.empty()) {
            root.shared_sizes.reset();
            return;
        }
        // The root owns the size scope. Member order, revisions and collapsed
        // ancestors must all match before any previous size can be reused.
        const auto member = [](const ui_node* grid) {
            bool collapsed = false;
            for (auto* p = grid; p; p = p->parent)
                if (p->visibility == UI_COLLAPSED) { collapsed = true; break; }
            return SharedGridSizes::Member{grid, grid->layout_cache.invalidations, collapsed};
        };
        const auto& old = root.shared_sizes;
        if (old && std::equal(shared_grids.begin(), shared_grids.end(),
                old->members.begin(), old->members.end(),
                [&](const auto* grid, const auto& saved) { return member(grid) == saved; })) {
            shared = old.get();
            return;
        }
        auto next = std::make_unique<SharedGridSizes>();
        next->members.reserve(shared_grids.size());
        bool nested = false;
        for (auto* grid : shared_grids) {
            next->members.push_back(member(grid));
            for (auto* p = grid->parent; !nested && p; p = p->parent)
                if (p->kind == UI_GRID) nested = true;
        }
        shared = next.get();
        const double inf = std::numeric_limits<double>::infinity();
        const auto collect = [](const auto& tracks, const auto& axis, auto& groups) {
            for (size_t i = 0; i < tracks.size(); ++i)
                if (!tracks[i].group.empty()) {
                    auto& size = groups[tracks[i].group];
                    size = std::max(size, axis.ends[i] - axis.starts[i]);
                }
        };
        for (bool rows : {false, true}) {
            std::map<std::string,double> sizes;
            for (size_t i = 0; i < shared_grids.size(); ++i) {
                auto* grid = shared_grids[i];
                if (next->members[i].collapsed) continue;
                // A nested grid may have cached its intrinsic size in the
                // previous pass, before the outer column sizes were resolved.
                if (nested) invalidate_layout(*grid, UI_PROPERTY_AFFECTS_MEASURE);
                const auto& tracks = rows ? grid->grid.rows : grid->grid.columns;
                if (std::none_of(tracks.begin(), tracks.end(), [](const auto& t) { return !t.group.empty(); })) continue;
                const double gap = scaled(grid->spacing < 0 ? style.gap : grid->spacing);
                const auto columns = grid_columns(*grid, inf, gap);
                if (rows) collect(tracks, grid_rows(*grid, columns, inf, gap), sizes);
                else collect(tracks, columns, sizes);
            }
            (rows ? next->rows : next->columns) = std::move(sizes);
        }
        const auto changed = [](const auto& tracks, const auto& before, const auto& after) {
            for (const auto& track : tracks) {
                if (track.group.empty()) continue;
                const auto a = before.find(track.group), b = after.find(track.group);
                if (a == before.end() || b == after.end() || a->second != b->second) return true;
            }
            return false;
        };
        for (auto* grid : shared_grids) {
            if (!old || nested || changed(grid->grid.columns, old->columns, next->columns) ||
                changed(grid->grid.rows, old->rows, next->rows))
                invalidate_layout(*grid, UI_PROPERTY_AFFECTS_MEASURE);
        }
        for (auto& state : next->members) state.revision = state.identity->layout_cache.invalidations;
        root.shared_sizes = std::move(next);
    }

    grid_layout::Axis grid_columns(const ui_node& node, double width, double spacing) const {
        std::vector<grid_layout::Demand> demands;
        for (const auto* child : node.layout_children)
            demands.push_back({child->grid.cell.column, child->grid.cell.columns, measure_width(*child)});
        return resolve_tracks(node.grid.columns, std::move(demands), width, spacing, shared ? &shared->columns : nullptr);
    }

    grid_layout::Axis grid_rows(const ui_node& node, const grid_layout::Axis& columns, double height, double spacing) const {
        std::vector<grid_layout::Demand> demands;
        for (const auto* child : node.layout_children) {
            const auto& cell = child->grid.cell;
            const auto [left,right] = columns.range(cell.column, cell.columns);
            demands.push_back({cell.row, cell.rows, measure(*child,right-left)});
        }
        return resolve_tracks(node.grid.rows, std::move(demands), height, spacing, shared ? &shared->rows : nullptr);
    }

    double vertical_wrap(const ui_node& node, double height_limit, double spacing,
                         std::vector<Box>* slots) const
    {
        double x = 0, y = 0, column_width = 0;
        bool first_in_column = true;
        for (size_t i = 0; i < node.layout_children.size(); ++i) {
            const auto& child = *node.layout_children[i];
            const double width = measure_width(child);
            const double height = measure(child, width);
            if (!first_in_column && y + height > height_limit) {
                x += column_width + spacing;
                y = 0;
                column_width = 0;
            }
            if (slots) (*slots)[i] = {x, y, x + width, y + height};
            column_width = std::max(column_width, width);
            y += height + spacing;
            first_in_column = false;
        }
        return x + column_width;
    }

    struct PanelCallbackScope {
        ui_app* app;
        bool previous;
        explicit PanelCallbackScope(ui_app* owner) : app(owner), previous(panel_drawing(owner,true)) {}
        ~PanelCallbackScope() { panel_drawing(app,previous); }
    };

    std::vector<ui_size> panel_children(const ui_node& panel, double width) const {
        std::vector<ui_size> sizes;
        sizes.reserve(panel.layout_children.size());
        for (const auto* child : panel.layout_children) {
            const double w = measure_width(*child);
            sizes.push_back({w*96/dpi,measure(*child,std::min(w,width))*96/dpi});
        }
        return sizes;
    }

    ui_size panel_measure(const ui_node& node, double width) const {
        const double inset = 2*scaled(node.padding);
        double available_width = std::max(0.,width-inset);
        auto sizes = panel_children(node,available_width);
        ui_size desired{};
        const ui_size available{available_width*96/dpi, node.height < 0 ? node.layout.max_height : std::max(0.,node.height-2*node.padding)};
        PanelCallbackScope guard(node.owner);
        const auto& cb = *node.panel_callbacks;
        if (cb.measure(cb.context,available,sizes.data(),uint32_t(sizes.size()),&desired) == UI_OK &&
            std::isfinite(desired.width) && desired.width >= 0 && std::isfinite(desired.height) && desired.height >= 0)
            node.panel_desired = desired;
        return {scaled(node.panel_desired.width)+inset,scaled(node.panel_desired.height)+inset};
    }

    bool expander_horizontal(const ui_node& node) const
    {
        return node.expand_direction == UI_EXPAND_LEFT || node.expand_direction == UI_EXPAND_RIGHT;
    }

    double tab_height(const ui_node& host) const {
        double height = scaled(style.control_height);
        if (host.kind != UI_TAB_VIEW) return height;
        for (const auto* tab : host.layout_children) {
            TextFormatScope font(tab->resolved_font);
            const double h = tab->height >= 0 ? scaled(tab->height) :
                tab->realized_template && !tab->children.empty()
                    ? measure(*tab->children.front(), std::numeric_limits<double>::infinity())
                    : metric_line_height(dpi) + scaled(6);
            height = std::max(height, h + scaled(tab->layout.margin[1] + tab->layout.margin[3]));
        }
        return height;
    }

    double tab_width(const ui_node& tab) const {
        const auto& l = tab.layout;
        double width = scaled(l.width);
        if (l.width < 0) {
            if (tab.realized_template && !tab.children.empty()) width = measure_width(*tab.children.front());
            else {
                TextFormatScope font(tab.resolved_font);
                auto& advance = tab.layout_cache.command_text_width;
                if (advance < 0) advance = std::ceil(metric_width(tab.text.c_str(),dpi));
                width = advance + 2*scaled(std::max(8u,style.gap));
            }
        }
        return std::max(0.,std::clamp(width,scaled(l.min_width),scaled(l.max_width)) + scaled(l.margin[0]+l.margin[2]));
    }

    void tab_slots(const ui_node& host, Box rail, std::vector<Box>& slots) const {
        const size_t n = slots.size();
        if (!n) return;
        const double extent = std::max(0.,rail.right-rail.left);
        const double requested = scaled(host.spacing < 0 ? style.gap : host.spacing);
        const double gap = n == 1 ? 0 : std::min(requested,std::max(0.,(extent-scaled(32)*n)/(n-1)));
        std::vector<layout::FractionalTrack> tracks(n, {0,1});
        if (!host.equal_width) {
            const double budget = std::max(0.,extent-gap*(n-1));
            double total = 0, reserved = 0;
            for (size_t i = 0; i < n; ++i) {
                const auto& tab = *host.layout_children[i];
                const double w = tab_width(tab);
                tracks[i] = {w,0};
                total += w;
                reserved += tab.layout.width >= 0 ? w : std::min(w,scaled(tab.layout.min_width));
            }
            if (total > budget) {
                // Cap long titles first. Preserve explicit widths and minima
                // until even those cannot fit. A slot always clips its own ink.
                std::vector<double> flexible(n);
                for (size_t i = 0; i < n; ++i) {
                    const auto& tab = *host.layout_children[i];
                    const double floor = tab.layout.width >= 0 ? tracks[i].preferred :
                        std::min(tracks[i].preferred,scaled(tab.layout.min_width));
                    flexible[i] = tracks[i].preferred-floor;
                    tracks[i].preferred = floor;
                }
                if (reserved > budget) {
                    for (auto& track : tracks) track.preferred = budget/n;
                } else {
                    auto sorted = flexible;
                    std::sort(sorted.begin(),sorted.end());
                    double left = budget-reserved, cap = left/n;
                    for (size_t i = 0; i < n; ++i) {
                        cap = left/(n-i);
                        if (sorted[i] >= cap) break;
                        left -= sorted[i];
                    }
                    for (size_t i = 0; i < n; ++i) tracks[i].preferred += std::min(cap,flexible[i]);
                }
            }
        }
        layout::grid(rail,gap,tracks,slots);
    }

    double expander_header_width(const ui_node& node) const
    {
        return scaled(36) + metric_width(node.header.c_str(), dpi);
    }

    double expander_header_height(const ui_node& node) const
    {
        return std::max(scaled(style.control_height), metric_height(node.header.c_str(), dpi, scaled(100000)) + scaled(8));
    }

    double expander_gap(const ui_node& node) const
    {
        return scaled(node.spacing < 0 ? style.gap : node.spacing);
    }

    void expander(ui_node& node, Box area, Rect clip)
    {
        const auto inner = inset(area, scaled(node.padding));
        auto header = inner;
        auto content = inner;
        const bool horizontal = expander_horizontal(node);
        const double gap = expander_gap(node);
        const double width = std::min(inner.right - inner.left, expander_header_width(node));
        const double height = std::min(inner.bottom - inner.top, expander_header_height(node));
        switch (node.expand_direction) {
        case UI_EXPAND_UP:
            header.top = inner.bottom - height;
            content.bottom = header.top - gap;
            break;
        case UI_EXPAND_LEFT:
            header.left = inner.right - width;
            content.right = header.left - gap;
            break;
        case UI_EXPAND_RIGHT:
            header.right = inner.left + width;
            content.left = header.right + gap;
            break;
        default:
            header.bottom = inner.top + height;
            content.top = header.bottom + gap;
            break;
        }
        if (horizontal) header.bottom = header.top + height;
        node.expander_header_hit = intersect(header, clip);
        node.visible = node.expander_header_hit;
        if (!empty(node.visible)) leaf(node, header, node.visible);
        const auto content_clip = intersect(content, clip);
        if (node.expanded && !empty(content_clip)) {
            if (!node.layout_children.empty()) draw(*node.layout_children.front(), content, content_clip);
            else if (!node.display_text().empty())
                append_text(commands, content, content_clip, text_foreground(color(node, UI_THEME_TEXT)), dpi, node.display_text().c_str(), false);
        }
    }

    // A separator starts a group. Count nonempty groups independently on each
    // surface, so moving commands never leaves dangling or repeated dividers.
    struct CommandSlot {
        ui_node* command;
        size_t group;
        double width;
        bool trailing, overflow;
    };
    struct CommandStrip {
        std::vector<CommandSlot> slots;
        double used = 0;
        bool overflow = false;
    };
    CommandStrip command_strip(const ui_node& node, double available, double spacing) const {
        CommandStrip strip;
        strip.slots.reserve(node.layout_children.size());
        std::vector<size_t> counts(1);
        bool trailing = false;
        double widest = 0;
        for (auto* child : node.layout_children) {
            if (child->kind == UI_SEPARATOR) {
                if (child->visibility == UI_VISIBLE) counts.push_back(0);
                continue;
            }
            trailing |= child->layout.horizontal == 3;
            const bool overflow = child->overflow_mode == "Always";
            const double width = measure_width(*child);
            if (!overflow) widest = std::max(widest,width);
            strip.slots.push_back({child,counts.size()-1,width,trailing,overflow});
        }
        const double divider = scaled(8) + spacing;
        size_t groups = 0, main_count = 0;
        for (auto& slot : strip.slots) {
            if (slot.overflow) { strip.overflow = true; continue; }
            if (node.equal_width) slot.width = widest;
            if (counts[slot.group]++ == 0) {
                if (groups > 0) strip.used += divider;
                ++groups;
            }
            if (main_count++ > 0) strip.used += spacing;
            strip.used += slot.width;
        }
        // Reserve More once, then move Auto commands from the end in O(n).
        // Never commands keep their main-strip placement even under pressure.
        const double more = scaled(style.control_height);
        for (auto it = strip.slots.rbegin(); it != strip.slots.rend(); ++it) {
            if (strip.used + (strip.overflow ? more + spacing : 0) <= available) break;
            if (it->overflow || it->command->overflow_mode == "Never") continue;
            it->overflow = strip.overflow = true;
            strip.used -= it->width;
            if (--main_count > 0) strip.used -= spacing;
            if (--counts[it->group] == 0 && --groups > 0) strip.used -= divider;
        }
        strip.used = std::max(0.,strip.used);
        return strip;
    }

    double compute_natural_width(const ui_node& node) const
    {
        InlineTextScope runs_scope(node.resolved_runs);
        if (node.kind == UI_LINE && node.line_coordinates[2])
            return scaled(std::max({0.,node.line_coordinates[0].value_or(0),*node.line_coordinates[2]})+node.stroke_thickness);
        if (drawing::shape_kind(node.kind)) return node.geometry ? scaled(node.geometry->size.width+node.stroke_thickness) : 0;
        if (node.kind == UI_EXPANDER) {
            const double header = expander_header_width(node);
            const double padding = 2 * scaled(node.padding);
            if (!node.expanded || (node.layout_children.empty() && node.display_text().empty())) return header + padding;
            const double content = node.layout_children.empty() ? metric_width(node.display_text().c_str(), dpi) : measure_width(*node.layout_children.front());
            return padding + (expander_horizontal(node) ? header + expander_gap(node) + content : std::max(header, content));
        }
        if (node.kind == UI_VIEWBOX) return 2*scaled(node.padding) + (node.layout_children.empty() ? 0 : measure_width(*node.layout_children.front()));
        if (node.panel_callbacks) return panel_measure(node,std::numeric_limits<double>::infinity()).width;
        if (content_host(node.kind)) {
            if (presents_icon(node)) return command_width(node) + 2 * scaled(node.padding);
            const double content = node.layout_children.empty() ? metric_width(node.display_text().c_str(), dpi) : measure_width(*node.layout_children.front());
            return content + 2 * scaled(node.padding);
        }
        if (node.kind == UI_SEPARATOR && node.vertical()) return scaled(8);
        if (node.realized_template && node.parent && node.item_owner()->kind == UI_ITEMS_CONTROL && !node.layout_children.empty()) {
            return measure_width(*node.layout_children.front());
        }
        if (node.kind == UI_CANVAS) return 2 * scaled(node.padding);
        if (node.kind == UI_BORDER) return (node.layout_children.empty() ? 0 : measure_width(*node.layout_children.front())) +
            2 * scaled(node.padding) + border_inset(node, 0) + border_inset(node, 2);
        if (is_button(node.kind)) return button_width(node);
        if (node.kind == UI_TREE_ITEM && node.tree_header) {
            double width = scaled(28);
            if (node.tree_header->visibility != UI_COLLAPSED) width += measure_width(*node.tree_header);
            if (node.expanded) {
                for (const auto* child : node.layout_children)
                    if (child != node.tree_header) width = std::max(width, scaled(24) + measure_width(*child));
            }
            return width + 2 * scaled(node.padding);
        }
        if (node.component && !is_editor(node.kind)) return node.layout_children.empty() ? 0 : measure_width(*node.layout_children.front());
        if (node.kind == UI_DOCK_PANEL) return dock_extent(node, true);
        if (!is_container(node.kind)) {
            if (node.kind == UI_ICON && !node.icon_name.empty()) return scaled(icon_dip());
            if (node.kind == UI_IMAGE || node.kind == UI_ICON)
                return scaled(button_content(node) ? (style.control_height <= 28 ? 16 : 20) : 40);
            if (node.kind == UI_INFO_BAR) return metric_width(node.display_text().c_str(), dpi) + scaled(52);
#ifdef _WIN32
            if (node.kind == UI_TEXT_BOX && node.text.size() > TextPages::page_size)
                return std::max(scaled(96), TextPages::natural_width(node.text, dpi) +
                                scaled(node.is_clear_button_enabled ? 44 : 20));
#endif
            if (node.kind == UI_TEXT_BOX && (node.is_clear_button_enabled || !node.placeholder_text.empty())) {
                const auto& text = node.text.empty() ? node.placeholder_text : node.text;
                return std::max(scaled(96), metric_width(text.c_str(), dpi) + scaled(node.is_clear_button_enabled ? 44 : 20));
            }
            if (node.kind == UI_TEXT_BLOCK) {
                const auto& text = node.layout_cache.inputs.text;
                return node.text_pages ? TextPages::natural_width(text, dpi) : metric_width(text.c_str(), dpi);
            }
            if (node.kind == UI_LABEL)
                return button_content(node) ? std::ceil(metric_width(node.display_text().c_str(),dpi)) :
                    std::ceil(metric_width(node.display_text().c_str(), dpi)) + 2*gap();
            if (node.kind == UI_CHECK_BOX || node.kind == UI_RADIO_BUTTON ||
                node.kind == UI_SWITCH || node.kind == UI_SPINNER) {
                const auto height = std::clamp(node.height, node.layout.min_height, node.layout.max_height);
                const auto side = indicator_width(node, int(std::round(scaled(height))));
                if (node.kind == UI_SPINNER) return side;
                const auto& text = node.display_text();
                return std::max(scaled(96), side + 2*indicator_padding(node) +
                    (text.empty() ? 0. : gap() + label_width(node)));
            }
            return std::max(scaled(96), metric_width(node.display_text().c_str(), dpi) + scaled(20));
        }
        const double spacing = node.spacing < 0 ? default_gap(node) : scaled(node.spacing);
        if (node.kind == UI_TAB_VIEW && !node.equal_width) {
            double headers = 0, content = 0;
            for (const auto* tab : node.layout_children) {
                headers += (headers ? spacing : 0) + tab_width(*tab);
                content = std::max(content,measure_width(*tab));
            }
            return std::max(headers,content);
        }
        if (node.kind == UI_COMMAND_BAR) {
            const auto strip = command_strip(node,std::numeric_limits<double>::infinity(),spacing);
            return strip.used + 2*scaled(node.padding) +
                (strip.overflow ? scaled(style.control_height) + (strip.used ? spacing : 0) : 0);
        }
        if (node.kind == UI_GRID)
            return grid_columns(node,std::numeric_limits<double>::infinity(),spacing).ends.back() + 2*scaled(node.padding);
        if (node.wraps() && node.vertical()) {
            const double height = std::clamp(node.height >= 0 ? node.height : node.layout.max_height, node.layout.min_height, node.layout.max_height);
            const double inner_height = std::max(0.0, scaled(height - 2 * node.padding));
            return vertical_wrap(node, inner_height, spacing, nullptr) + 2 * scaled(node.padding);
        }
        const bool row = node.horizontal_stack() || node.kind == UI_FLEX || node.kind == UI_TOOL_BAR || node.kind == UI_MENU_BAR;
        double width = 0;
        for (const auto* child : node.layout_children) {
            width = row ? width + measure_width(*child) + spacing : std::max(width, measure_width(*child));
        }
        if (row && !node.layout_children.empty()) width -= spacing;
        if (node.kind == UI_PANEL) width += 2 * spacing;
        return width + 2 * scaled(node.padding);
    }

    double measure_width(const ui_node& node) const
    {
        TextFormatScope font_scope(node.resolved_font);
        auto& cache = node.layout_cache;
        if (cache.width_valid) { ++cache.measure_hits; return cache.width; }
        ++cache.measures;
        cache.width = compute_measure_width(node);
        cache.width_valid = true;
        return cache.width;
    }

    double compute_measure_width(const ui_node& node) const
    {
        if (node.visibility == UI_COLLAPSED) return 0;
        const auto& l = node.layout;
        if (!affine::trivial(node.layout_transform)) {
            const auto size = layout_source_size(node,std::numeric_limits<double>::infinity());
            return std::max(0.,std::abs(node.layout_transform.m11)*size.width +
                    std::abs(node.layout_transform.m21)*size.height + scaled(l.margin[0]+l.margin[2]));
        }
        return std::max(0.0, std::clamp(l.width >= 0 ? scaled(l.width) : natural_width(node), scaled(l.min_width), scaled(l.max_width)) + scaled(l.margin[0]) + scaled(l.margin[2]));
    }

    double natural_height(const ui_node& node, double width = std::numeric_limits<double>::infinity()) const
    {
        TextFormatScope font_scope(node.resolved_font);
        auto& cache = node.layout_cache;
        const bool wrap_text = node.kind == UI_TEXT_BLOCK && node.resolved_font.wrapping == UI_TEXT_WRAP;
        const double constraint = cache.width_dependent_height || wrap_text ? width : 0;
        if (cache.natural_height_valid && cache.natural_height_constraint==constraint) { ++cache.measure_hits; return cache.natural_height; }
        ++cache.measures;
        cache.natural_height_constraint=constraint;
        cache.natural_height = compute_natural_height(node,width);
        cache.natural_height_valid = true;
        return cache.natural_height;
    }

    double compute_natural_height(const ui_node& node, double width) const
    {
        InlineTextScope runs_scope(node.resolved_runs);
        if (node.kind == UI_LINE && node.line_coordinates[3])
            return scaled(std::max({0.,node.line_coordinates[1].value_or(0),*node.line_coordinates[3]})+node.stroke_thickness);
        if (drawing::shape_kind(node.kind)) return node.geometry ? scaled(node.geometry->size.height+node.stroke_thickness) : 0;
        if (node.kind == UI_EXPANDER) {
            const double header = expander_header_height(node);
            const double padding = 2 * scaled(node.padding);
            if (!node.expanded || (node.layout_children.empty() && node.display_text().empty())) return header + padding;
            const bool horizontal = expander_horizontal(node);
            const double available = std::max(0.0, width - padding - (horizontal ? expander_header_width(node) + expander_gap(node) : 0));
            const double content = node.layout_children.empty() ? metric_height(node.display_text().c_str(), dpi, available) : measure(*node.layout_children.front(), available);
            return padding + (horizontal ? std::max(header, content) : header + expander_gap(node) + content);
        }
        if (node.kind == UI_VIEWBOX) {
            const double padding = 2*scaled(node.padding);
            if (node.layout_children.empty()) return padding;
            const auto& child = *node.layout_children.front();
            const double w = measure_width(child);
            if (w <= 0) return padding;
            const double h = measure(child,w);
            return padding + (std::isfinite(width) ? std::max(0.,width-padding)*h/w : h);
        }
        if (node.panel_callbacks) return panel_measure(node,width).height;
        const auto remaining=[&](double inset) { return std::max(0.0,width-inset); };
        if (node.realized_template && node.parent && node.item_owner()->kind == UI_ITEMS_CONTROL && !node.layout_children.empty()) {
            return measure(*node.layout_children.front(), width);
        }
        if (node.kind == UI_CANVAS) return 2 * scaled(node.padding);
        if (node.kind == UI_BORDER) return (node.layout_children.empty() ? 0 : measure(*node.layout_children.front(),remaining(2*scaled(node.padding)+border_inset(node,0)+border_inset(node,2)))) +
            2 * scaled(node.padding) + border_inset(node, 1) + border_inset(node, 3);
        if (node.component && !is_editor(node.kind) && !node.tree_header)
            return node.layout_children.empty() ? 0 : measure(*node.layout_children.front(),width);
        if (is_button(node.kind)) {
            const auto m = button_metrics(node);
            if (!node.icon_name.empty() && node.layout_children.empty())
                return std::max(scaled(style.control_height), command_height(node) + 2*m.y);
            const double height = node.layout_children.empty() ? metric_line_height(dpi)
                : measure(*node.layout_children.front(), remaining(2*m.x));
            return std::max(scaled(style.control_height), height + 2*m.y);
        }
        if (content_host(node.kind)) {
            const double padding = scaled(node.padding);
            if (presents_icon(node)) return command_height(node) + 2 * padding;
            if (!node.layout_children.empty()) return measure(*node.layout_children.front(), remaining(2 * padding)) + 2 * padding;
            return (node.display_text().empty() ? 0 : metric_height(node.display_text().c_str(), dpi, remaining(2 * padding))) + 2 * padding;
        }
        if (node.kind == UI_DOCK_HOST) { return scaled(480); }
        if (node.kind == UI_COMMAND_BAR) {
            double row = scaled(style.control_height);
            for (const auto* child : node.layout_children) {
                if (child->kind != UI_SEPARATOR && child->overflow_mode != "Always")
                    row = std::max(row,measure(*child,measure_width(*child)));
            }
            return row + 2*scaled(node.padding);
        }
        if (node.kind == UI_DOCK_PANEL) { return dock_extent(node, false,remaining(2*scaled(node.padding))); }
        const auto view = node.is_items_presenter ? node.component_scope->host->kind : node.kind;
        const double spacing = node.spacing < 0
            ? (view == UI_TREE_VIEW || view == UI_TREE_ITEM ? 0 : default_gap(node)) : scaled(node.spacing);
        if (is_popup(node.kind)) {
            return 0;
        }
        if (view == UI_COMBO_BOX) {
            return std::max(scaled(style.control_height), metric_line_height(dpi) + scaled(8));
        }
        if (node.kind == UI_TAB_VIEW || node.kind == UI_NAVIGATION_VIEW) {
            const double header = tab_height(node);
            return node.value < node.children.size() && node.children[node.value]->visibility != UI_COLLAPSED
                ? header + spacing + measure(*node.children[node.value],width) : header;
        }
        if (!is_container(node.kind)) {
            if (node.kind == UI_SWITCH) {
                return scaled(std::max(static_cast<int>(style.control_height), shape.toggle.height + 4));
            }
            if (node.kind == UI_SEPARATOR) {
                return scaled(8);
            }
            if (node.kind == UI_ICON && !node.icon_name.empty()) return scaled(icon_dip());
            if (node.kind == UI_IMAGE || node.kind == UI_ICON)
                return scaled(button_content(node) ? (style.control_height <= 28 ? 16 : 20) : 40);
            if (node.kind == UI_LABEL && button_content(node)) return metric_line_height(dpi);
            if (node.kind == UI_TEXT_BLOCK) {
                const auto& text = node.layout_cache.inputs.text;
                node.layout_cache.paragraph_height = node.text_pages
                    ? node.text_pages->measure(text, dpi, width, std::numeric_limits<double>::infinity())
                    : metric_height(text.c_str(), dpi, width);
                if (button_content(node)) return node.layout_cache.paragraph_height;
                const auto text_height = scaled(8) + node.layout_cache.paragraph_height;
                return node.layout.min_height > 0 ? text_height : std::max(scaled(48), text_height);
            }
            if (node.kind == UI_INFO_BAR) {
                const double available = std::max(1.0, width - scaled(52));
                return std::max(scaled(42), metric_height(node.display_text().c_str(), dpi, available) + scaled(16));
            }
            if (node.accepts_return) {
                return std::max(scaled(48), metric_line_height(dpi) + scaled(8));
            }
            return std::max(scaled(style.control_height), metric_line_height(dpi) + scaled(8));
        }
        if (view == UI_TREE_VIEW) {
            double content = 0;
            for (const auto* child : node.layout_children) {
                content += measure(*child,remaining(2*scaled(node.padding))) + spacing;
            }
            return std::clamp(content, scaled(120), scaled(320));
        }
        if (view == UI_SCROLL_VIEW || view == UI_LIST_VIEW || view == UI_DATA_GRID) {
            return scaled(120);
        }
        if (node.kind == UI_TREE_ITEM && node.tree_header) {
            double height = scaled(std::min(style.control_height, 32u));
            if (node.tree_header->visibility != UI_COLLAPSED)
                height = std::max(height, measure(*node.tree_header,remaining(scaled(28))));
            if (node.expanded) {
                for (auto* child : node.layout_children)
                    if (child != node.tree_header) height += spacing + measure(*child,remaining(scaled(24)));
            }
            return height + 2 * scaled(node.padding);
        }
        double height = 0;
        const bool row = node.horizontal_stack() || node.kind == UI_FLEX ||
            node.kind == UI_SPLIT_VIEW || node.kind == UI_TOOL_BAR || node.kind == UI_MENU_BAR;
        const double padding = shape.glass && (node.kind == UI_TOOL_BAR || node.kind == UI_MENU_BAR)
            ? std::max(node.padding, 6.0) : node.padding;
        const double inner_width=remaining(2*scaled(padding)+(node.kind==UI_PANEL?2*spacing:0));
        std::vector<Box> slots(node.layout_children.size());
        const bool tracks=node.kind==UI_FLEX || node.kind==UI_TOOL_BAR || node.kind==UI_MENU_BAR;
        if (node.kind == UI_GRID) {
            const auto columns = grid_columns(node,inner_width,spacing);
            return grid_rows(node,columns,std::numeric_limits<double>::infinity(),spacing).ends.back() + 2*scaled(padding);
        }
        if (tracks) row_slots(node,{0,0,inner_width,0},spacing,slots);
        double wrap_x=0, wrap_y=0, wrap_line=0, row_remaining=inner_width;
        for (size_t i=0;i<node.layout_children.size();++i) {
            const auto* child=node.layout_children[i];
            double child_width=tracks ? slots[i].right-slots[i].left : inner_width;
            if (node.kind==UI_SPLIT_VIEW && std::isfinite(inner_width) && node.layout_children.size()>=2) {
                const double available=std::max(0.0,inner_width-spacing);
                child_width=i==0 ? available*int(node.value)/100 : available-available*int(node.value)/100;
            }
            if (node.horizontal_stack()) {
                child_width=row_child_width(node,i,row_remaining);
                row_remaining -= child_width+spacing;
            } else if (node.wraps()) child_width=measure_width(*child);
            const double child_height = measure(*child,child_width);
            height = row ? std::max(height, child_height) : height + child_height + spacing;
            if (node.wraps() && !node.vertical()) {
                if (wrap_x && std::isfinite(inner_width) && wrap_x+child_width>inner_width) { wrap_x=0; wrap_y+=wrap_line+spacing; wrap_line=0; }
                wrap_line=std::max(wrap_line,child_height); wrap_x+=child_width+spacing;
            }
        }
        if (!row && !node.layout_children.empty()) {
            height -= spacing;
        }
        if (node.kind == UI_PANEL) {
            height += 2 * spacing;
        }
        if (node.kind == UI_TREE_ITEM) {
            height = scaled(std::min(style.control_height, 32u)) +
                (node.expanded && !node.layout_children.empty() ? height + spacing : 0);
        }
        if (node.wraps() && !node.vertical()) {
            height = std::max(wrap_y+wrap_line, scaled(100));
        }
        return height + 2 * scaled(padding);
    }

    void row_slots(const ui_node& node,Box area,double spacing,std::vector<Box>& children) const {
        std::vector<layout::FractionalTrack> tracks;
        for (const auto* child:node.layout_children) {
            const auto& l=child->layout;
            const double basis=l.width>=0 || !std::isfinite(area.right-area.left) ? measure_width(*child) :
                std::max(0.0,scaled(l.min_width)+scaled(l.margin[0])+scaled(l.margin[2]));
            tracks.push_back({basis,l.width>=0 ? 0u : child->weight});
        }
        layout::flex(area,spacing,tracks,children);
    }

    void surface(Rect area, Rect clip, Color background, int radius)
    {
        rounded(commands, area, clip, background, px(radius));
    }

    void paint_scroll_bar(const ui_node& node, Box track, Box thumb, Rect clip, bool horizontal)
    {
        const auto& appearance = shape.scroll_bar;
        const bool pressed = node.dragging && node.dragging_horizontal == horizontal &&
            !(node.document && node.document->selecting) && !(node.table && node.table->resizing_column >= 0);
        const auto thickness = horizontal ? track.bottom-track.top : track.right-track.left;
        const auto padding = std::min(scaled(appearance.inset), thickness / 4);
        auto track_color = color(node, appearance.track);
        track_color[3] = appearance.track_opacity;
        surface(track, clip, track_color, appearance.radius);
        if (horizontal) {
            thumb.top += padding;
            thumb.bottom -= padding;
        } else {
            thumb.left += padding;
            thumb.right -= padding;
        }
        auto thumb_color = color(node, pressed ? appearance.pressed : appearance.thumb);
        if (!pressed) { thumb_color[3] = appearance.thumb_opacity; }
        surface(thumb, clip, thumb_color, appearance.radius);
    }

    using Pixels = std::array<int, 4>;
    ui_corner_mode window_mode = UI_CORNER_INHERIT;
    const ui_node* popup_owner = nullptr;
    Rect popup_bounds{};
    corners::Result popup_corners{};

    Pixels pixels(const corners::Radii& radii) const {
        Pixels result{};
        for (unsigned i = 0; i < 4; ++i) result[i] = int(std::round(scaled(radii[i])));
        return result;
    }

    static Pixels inset_radii(Pixels radii, int distance) {
        for (auto& radius : radii) radius = std::max(0, radius - distance);
        return radii;
    }

    corners::Result resolve(const ui_node& node, Rect area, double base, bool overlay = false) const {
        corners::Result result;
        result.base = base;
        result.radius.fill(base);
        const auto* parent = overlay ? nullptr : node.parent;
        const bool popup_child = parent && parent == popup_owner;
        const auto layer = node.property_slots.find(UI_PROPERTY_CORNER_RADIUS);
        const bool specified = node.local_properties.test(UI_PROPERTY_CORNER_RADIUS) ||
            (layer != node.property_slots.end() && layer->second.effective());
        const auto use = [&](ui_corner_mode mode, const char* source) {
            if (result.mode == UI_CORNER_INHERIT && mode != UI_CORNER_INHERIT) {
                result.mode = mode;
                result.source = source;
            }
        };
        if (specified && (!overlay || is_popup(node.kind))) {
            result.radius = node.border.radius;
            use(UI_CORNER_FIXED, "CornerRadius");
        }
        use(node.corner_mode, "CornerMode");
        if (parent) use(parent->child_corner_mode, "Parent.ChildCornerMode");
        use(window_mode, "Window");
        use(shape.app_corner_mode, "App");
        if (popup_child) use(shape.popup_child_mode, "Theme.popup.child_corner_mode");
        const bool framed_stack = parent && parent->kind == UI_STACK_PANEL &&
            parent->parent && parent->parent->kind == UI_BORDER &&
            affine::trivial(parent->layout_transform) && affine::trivial(parent->render_transform);
        if (framed_stack) use(shape.card_child_mode, "Theme.card.child_corner_mode");
        use(shape.corner_mode, "Theme.corner_mode");
        use(UI_CORNER_FIXED, "Default");

        const double unit = 96.0 / dpi;
        const double limit = std::max(0, std::min(area.right - area.left, area.bottom - area.top) / 2) * unit;
        // Keep independent pill buttons round even inside a tight card.
        if (is_button(node.kind) && base >= limit && result.mode != UI_CORNER_FIXED) {
            result.mode = UI_CORNER_FIXED;
            result.source = "Capsule";
        }
        // A layout-only stack can opt into its enclosing border's geometry.
        // Policy still comes from the direct parent, and never crosses a transform.
        const auto* frame = parent;
        if (!popup_child && framed_stack && (parent->child_corner_mode != UI_CORNER_INHERIT ||
                                            shape.card_child_mode != UI_CORNER_INHERIT)) {
            frame = parent->parent;
        }
        if (frame && (popup_child || frame->kind == UI_BORDER ||
                      frame->kind == UI_BUTTON) && affine::trivial(node.layout_transform) &&
                       affine::trivial(node.render_transform)) {
            const auto& outer = popup_child ? popup_corners : frame->painted_corners;
            const Rect bounds = popup_child ? popup_bounds : frame->bounds;
            result.has_parent = outer.source != nullptr;
            result.parent_radius = outer.radius;
            result.distances = {(area.left - bounds.left) * unit, (area.top - bounds.top) * unit,
                                (bounds.right - area.right) * unit, (bounds.bottom - area.bottom) * unit};
            if (result.has_parent && result.mode != UI_CORNER_FIXED) {
                for (unsigned i = 0; i < 4; ++i) {
                    const double x = result.distances[i == 0 || i == 3 ? 0 : 2];
                    const double y = result.distances[i < 2 ? 1 : 3];
                    // One physical pixel of tolerance for independent layout rounding.
                    if (std::min(x, y) >= 0 && std::abs(x - y) <= unit + 1e-6) {
                        result.radius[i] = ui_resolve_corner_radius(outer.radius[i], base, (x + y) / 2, result.mode);
                    }
                }
            }
        }
        if (node.kind == UI_BORDER && specified) {
            // Preserve Border's proportional fitting for asymmetric explicit corners.
            result.radius = border::fit(result.radius, (area.right - area.left) * unit, (area.bottom - area.top) * unit);
            return result;
        }
        for (auto& radius : result.radius) radius = std::min(radius, limit);
        return result;
    }

    void outlined(const ui_node& node, Rect area, Rect clip, Color background, Pixels radii) {
        const int stroke = px(1);
        auto edge = color(node, UI_THEME_DIVIDER);
        if (!node.is_enabled()) {
            if (!shape.high_contrast) edge = tint(edge, background, 54);
        } else if (&node == pressed || &node == hovered) {
            edge = &node == pressed ? color(node, UI_THEME_FOCUS) : color(node, UI_THEME_PRIMARY);
        }
        drawing::rounded(commands, area, clip, edge, radii);
        drawing::rounded(commands, inset(area, stroke), clip, background, inset_radii(radii, stroke));
    }

    void glass(const ui_node& node, Rect area, Rect clip) {
        drawing::glass(commands, area, clip, color(node, UI_THEME_PANEL), color(node, UI_THEME_DIVIDER), dpi, px(shape.popup_radius));
    }

    struct ButtonPaint {
        Color face, edge, ink, marker;
        bool filled = false;
    };

    // Resolve only at paint time. Changing a role, theme or pointer state never
    // changes the content slot, the keyboard target or the measured width.
    ButtonPaint button_paint(const ui_node& node, bool disabled) const {
        const auto token = [&](ui_theme_color role) {
            return shape.high_contrast ? theme_rgb(style.colors[role]) : color(node, role);
        };
        const auto role = node.appearance;
        const bool checked = node.kind == UI_TOGGLE_BUTTON && node.value;
        const bool quiet = role == "Subtle" || role == "Transparent";
        const auto text = token(UI_THEME_TEXT), line = token(UI_THEME_DIVIDER);
        const auto accent = token(UI_THEME_PRIMARY), on_accent = token(UI_THEME_ON_PRIMARY);
        if (disabled) {
            const auto control = token(UI_THEME_CONTROL);
            const auto muted = tint(text, control, 30);
            if (quiet && !checked && !shape.high_contrast) return {{}, {}, muted, muted};
            return {control, tint(control, line, 50), muted, muted};
        }
        const int amount = &node == pressed ? 12 : &node == hovered ? 6 : 0;
        if (shape.high_contrast) {
            // Respect the user's system highlight pair even for destructive actions.
            if (&node == pressed) return {on_accent, accent, accent, accent, true};
            if (amount || role == "Primary" || role == "Danger" || checked)
                return {accent, amount ? on_accent : accent, on_accent, on_accent, true};
            return {token(UI_THEME_CARD), line, text, accent};
        }
        const auto argb = node.resolved_font.foreground;
        const Color custom{uint8_t(argb >> 16), uint8_t(argb >> 8), uint8_t(argb), uint8_t(argb >> 24)};
        const bool specified = node.resolved_font.foreground_set;
        // Keep pre-1.3 commands that requested the accent ink through Foreground.
        const bool legacy = (role.empty() || role == "Default") && specified && custom == on_accent;
        if (role == "Primary" || role == "Danger" || legacy) {
            const bool dark = text[0] + text[1] + text[2] > 382;
            const auto face = role == "Danger" ? theme_rgb(dark ? 0xffb1aa : 0xb4232a) : accent;
            const auto ink = role == "Danger" ? theme_rgb(dark ? 0x3b080b : 0xffffff) : on_accent;
            const auto toward = ink[0] + ink[1] + ink[2] > 382 ? theme_rgb(0) : theme_rgb(0xffffff);
            const auto surface = tint(face, toward, amount);
            return {surface, surface, specified ? custom : ink, ink, true};
        }
        if (checked) {
            const auto face = node.value == 2 ? tint(token(UI_THEME_CONTROL), token(UI_THEME_SELECTED), 45) : token(UI_THEME_SELECTED);
            return {tint(face, text, amount), accent, specified ? custom : text, accent};
        }
        if (quiet) {
            const bool transparent = role == "Transparent";
            Color surface = text;
            surface[3] = transparent ? 0 : uint8_t(amount * 255 / 100);
            const auto ink = transparent ? tint(accent, text, amount * 4) : text;
            // An explicit Foreground pins the ink. Keep pointer feedback
            // without introducing an opaque surface behind transparent buttons.
            Color edge = accent;
            edge[3] = transparent && specified ? uint8_t(amount * 16) : 0;
            return {surface, edge, specified ? custom : ink, accent};
        }
        const bool secondary = role == "Secondary";
        const auto ink = secondary ? accent : text;
        return {tint(token(UI_THEME_CARD), ink, amount), secondary ? accent : line, specified ? custom : ink, accent};
    }

    Color control_ink(const ui_node& node, Color fallback) const {
        if (button_content(node)) {
            const auto& owner = button_row(*node.parent) ? *node.parent->parent : *node.parent;
            const bool disabled = !node.is_enabled() || owner.action_busy();
            const auto ink = button_paint(owner, disabled).ink;
            return disabled || shape.high_contrast ? ink : text_foreground(ink);
        }
        return text_foreground(fallback);
    }

    void leaf(ui_node& node, Box logical_area, Rect clip)
    {
        const Rect initial_area=logical_area;
        auto area=initial_area;
        TextFormatScope font_scope(node.resolved_font);
        InlineTextScope runs_scope(node.resolved_runs);
        const bool enabled = node.is_enabled();
        const bool show_focus = enabled && keyboard_focus && &node == focus;
        const bool over = enabled && &node == hovered;
        const bool down = enabled && &node == pressed;
        const Color ink = color(node, enabled ? UI_THEME_TEXT : UI_THEME_DIVIDER);
        const Color base = color(node, UI_THEME_CONTROL);
        const Color divider = color(node, UI_THEME_DIVIDER);
        const Color track = enabled || shape.high_contrast ? base : tint(base, divider, 11);
        const Color primary = color(node, UI_THEME_PRIMARY);
        const Color blue = enabled ? primary : divider;
        const Color on_accent = enabled ? color(node, UI_THEME_ON_PRIMARY) : base;
        const Color border_ink = enabled || shape.high_contrast ? divider : tint(base, divider, 54);
        const Color accent = shape.high_contrast ? blue : tint(blue, on_accent, down ? 18 : over ? 9 : 0);
        const Color selected = color(node, UI_THEME_SELECTED);
        const bool disabled_button = !node.is_enabled() || (node.action_busy() && (is_button(node.kind) || node.kind == UI_HYPERLINK));
        const bool glass_bar = shape.glass && node.parent && (node.parent->kind == UI_TOOL_BAR || node.parent->kind == UI_MENU_BAR);
        const bool glass_navigation_item = shape.glass && node.kind == UI_TAB_ITEM &&
            node.parent && node.parent->kind == UI_NAVIGATION_VIEW;
        Pixels radii{};
        if (corners::supported(node.kind) && node.kind != UI_CHECK_BOX) {
            node.painted_corners = resolve(node, area, is_button(node.kind) ? shape.button_radius : shape.input_radius);
            radii = pixels(node.painted_corners.radius);
        } else radii.fill(px(shape.input_radius));
        auto label = inset(area, gap());
        // Keep a complete text line in single-row controls at either density.
        label.top = area.top + std::max(0, (area.bottom - area.top - px(20)) / 2);
        label.bottom = area.bottom;
        if (node.accepts_return || node.kind == UI_INFO_BAR) {
            label.top = area.top + px(4);
            label.bottom = area.bottom - px(4);
        }
        if (is_interactive(node.kind) || (node.kind == UI_LABEL && node.anchor)) {
            if (node.is_enabled()) { interactive.push_back(&node); }
            if (show_focus && !(node.component && is_editor(node.kind)) && !is_button(node.kind) && node.kind != UI_SWITCH && node.kind != UI_CHECK_BOX &&
                node.kind != UI_RADIO_BUTTON && node.kind != UI_SLIDER && node.kind != UI_TREE_ITEM &&
                !glass_navigation_item && !dock_editor(node)) {
                if (!disabled_button) {
                    drawing::rounded(commands, area, clip, color(node, UI_THEME_FOCUS), radii);
                    area = inset(area, px(2));
                    if (node.painted_corners.mode == UI_CORNER_CONCENTRIC || node.painted_corners.mode == UI_CORNER_ADAPTIVE)
                        radii = inset_radii(radii, px(2));
                }
            }
        }
        if (node.kind == UI_TEXT_BLOCK) {
            const auto text_color = control_ink(node, ink);
            const auto& text = node.layout_cache.inputs.text;
            const bool selectable = node.text_selectable && node.is_enabled() && !text.empty();
            HostedEditor selection;
            selection.reveal = false;
            if (selectable) {
                interactive.push_back(&node);
                if (&node == focus) {
                    const auto [first, last] = node.selection(text.size());
                    selection.first = first;
                    selection.last = last;
                }
            }
            EditorGeometry geometry{node.text_stops, 0, false, &selection, blue, color(node, UI_THEME_ON_PRIMARY)};
            auto* editor = selectable ? &geometry : nullptr;
            // Fixed heights can skip measurement. Reserve the actual text (including fallback
            // fonts and wrapping) before adding padding, independently of the scroll clip.
            const double available = logical_area.bottom - logical_area.top;
            if (node.text_pages && node.height >= 0) {
                // Padding only needs to know whether the paragraph fits. Avoid
                // measuring every page of a clipped fixed-height document.
                node.layout_cache.paragraph_height = node.text_pages->measure(
                    text, dpi, logical_area.right - logical_area.left, available);
            } else {
                natural_height(node, logical_area.right - logical_area.left);
            }
            const double spare = available - node.layout_cache.paragraph_height;
            const double inset_y = std::clamp(std::floor(spare / 2), 0.0, scaled(4));
            const Box paragraph{logical_area.left, logical_area.top + inset_y,
                                logical_area.right, logical_area.bottom - inset_y};
            node.text_bounds = paragraph;
            if (node.text_pages) {
                node.text_pages->draw(text, dpi, paragraph, clip, commands, text_color, editor);
                return;
            }
#ifdef _WIN32
            windows_text::append(commands, intersect(paragraph, clip), clip, text_color, dpi, text.c_str(), false, editor, 0, &paragraph);
#else
            if (glass_bar && !selectable) {
                append_centered_text(commands, area, clip, ink, dpi, text.c_str());
            } else {
                append_text(commands, Rect(paragraph), clip, text_color, dpi, text.c_str(), false, editor, false);
            }
#endif
            return;
        }
        switch (node.kind) {
        case UI_BUTTON:
        case UI_TOGGLE_BUTTON: {
            const bool checked = node.kind == UI_TOGGLE_BUTTON && node.value;
            const bool focused = show_focus && !disabled_button;
            const auto paint = button_paint(node, disabled_button);
            const auto foreground = paint.ink;
            const auto ring = shape.high_contrast ? theme_rgb(style.colors[UI_THEME_FOCUS]) : color(node, UI_THEME_FOCUS);
            const auto outline = focused ? ring : paint.edge;
            const int stroke = px(focused ? 2 : 1);
            if (outline == paint.face) {
                if (paint.face[3]) drawing::rounded(commands, area, clip, paint.face, radii);
            } else if (paint.face[3] == 255) {
                drawing::rounded(commands, area, clip, outline, radii);
                drawing::rounded(commands, inset(area,stroke), clip, paint.face, inset_radii(radii,stroke));
            } else {
                if (paint.face[3]) drawing::rounded(commands, area, clip, paint.face, radii);
                if (outline[3]) drawing::rounded(commands, area, clip, outline, radii, stroke);
            }
            if (focused && paint.filled)
                drawing::rounded(commands, inset(area,stroke), clip, paint.marker, inset_radii(radii,stroke), px(1));
            // Keep the checked indicator independent of hover, focus and busy state.
            if (checked && area.bottom-area.top >= px(12) && area.right-area.left >= px(16)) {
                const auto cx = area.left + (area.right-area.left)/2;
                if (node.value == 2) {
                    rounded(commands, {cx-px(4),area.bottom-px(6),cx+px(4),area.bottom-px(3)}, clip, paint.marker, px(2));
                } else {
                    fill(commands, {cx-px(6),area.bottom-px(5),cx+px(6),area.bottom-px(3)}, clip, paint.marker);
                }
            }
            if (node.kind == UI_BUTTON && !node.layout_children.empty()) return;
            label = button_metrics(node).inner(logical_area);
            if (!node.icon_name.empty()) {
                command_content(node,node,label,clip,foreground);
                return;
            }
            label.top += std::max(0, (label.bottom-label.top-text_line_height(dpi))/2);
            node.text_bounds = label;
            append_text(commands, label, clip, foreground, dpi, node.display_text().c_str(), true, nullptr, false);
            return;
        }
        case UI_HYPERLINK:
            append_text(commands, label, clip, disabled_button ? ink : blue, dpi, node.text.c_str(), true);
            return;
        case UI_INFO_BAR: {
            auto status = blue;
            auto glyph = on_accent;
            if (enabled && !shape.high_contrast && node.severity != UI_INFO_INFORMATION) {
                // Adapt the semantic hues to the current palette, unless a theme
                // supplies exact colors. Pick contrasting ink for custom colors.
                constexpr std::uint32_t light[]{0x157755, 0xa45a05, 0xb62c42};
                constexpr std::uint32_t dark[]{0x60d7aa, 0xffbf60, 0xff9a9b};
                const auto index = node.severity - UI_INFO_SUCCESS;
                const auto override_color = shape.status_colors[index];
                const bool dark_surface = track[0] + track[1] + track[2] < 382;
                status = override_color <= 0xffffff ? theme_rgb(override_color)
                    : tint(theme_rgb((dark_surface ? dark : light)[index]), primary, 8);
                glyph = status[0] * 299 + status[1] * 587 + status[2] * 114 >= 135000
                    ? theme_rgb(0x121212) : theme_rgb(0xffffff);
            }
            const int radius = px(shape.input_radius);
            rounded(commands, area, clip, shape.high_contrast ? status : tint(track, status, 32), radius);
            rounded(commands, inset(area, px(1)), clip, shape.high_contrast ? track : tint(track, status, 9),
                    std::max(0, radius - px(1)));
            const int cx = area.left + px(20), cy = std::min(area.top + px(21), (area.top + area.bottom) / 2);
            const Rect badge{cx-px(9), cy-px(9), cx+px(9), cy+px(9)};
            rounded(commands, badge, clip, status, px(9));
            if (node.severity == UI_INFO_INFORMATION || node.severity == UI_INFO_WARNING) {
                const int sign = node.severity == UI_INFO_INFORMATION ? 1 : -1;
                const int dot = cy - sign*px(4), stem = cy + sign*px(2);
                rounded(commands, {cx-px(1),dot-px(1),cx+px(1),dot+px(1)}, clip, glyph, px(1));
                rounded(commands, {cx-px(1),stem-px(3),cx+px(1),stem+px(3)}, clip, glyph, px(1));
            } else if (node.severity == UI_INFO_SUCCESS) {
                control_glyphs::check(commands, badge, clip, glyph);
            } else {
                control_glyphs::cross(commands, inset(badge, px(4)), clip, glyph);
            }
            label = {area.left + px(40), area.top + px(10), area.right - px(12), area.bottom - px(4)};
            if (label.right > label.left)
                append_text(commands, label, clip, text_foreground(ink), dpi, node.text.c_str());
            return;
        }
        case UI_SPINNER: {
            const int row = area.bottom - area.top;
            const int size = std::min({area.right-area.left, row, indicator_width(node, row)});
            if (size < 4) return;
            const int cx = (area.left+area.right)/2, cy = (area.top+area.bottom)/2;
            const int r = std::max(1, size/10);
            const double orbit = size*0.5-r;
            for (int i = 0; i < 8; ++i) {
                const double angle = i * 0.7853981633974483;
                const int x = cx + int(std::round(orbit * std::sin(angle)));
                const int y = cy - int(std::round(orbit * std::cos(angle)));
                const int age = (node.value + 8 - i) % 8;
                const auto dot = tint(track, blue, 100 - age * 11);
                rounded(commands, {x-r, y-r, x+r, y+r}, clip, dot, r);
            }
            return;
        }
        case UI_SPIN_BOX: {
            outlined(node, area, clip, track, radii);
            const int third = (area.right - area.left) / 3;
            const int cy = (area.top + area.bottom) / 2;
            const int half = std::min({control_metric(6, dpi, node.height >= 0, area.bottom - area.top),
                                       third / 4, (area.bottom - area.top) / 4});
            const int pen = std::max(1, (half + 1) / 3);
            for (bool plus : {false,true}) {
                const int cx = plus ? area.right - third / 2 : area.left + third / 2;
                const int edge = plus ? area.right - third : area.left + third;
                const bool available = enabled && (plus ? node.value < node.maximum : node.value > node.minimum);
                const auto symbol = available ? accent : tint(track, ink, 35);
                const auto bounds = intersect(area,clip);
                fill(commands, {edge,cy-half*3/2,edge+px(1),cy+half*3/2},bounds,tint(track,ink,22));
                fill(commands, {cx-half,cy-pen/2,cx+half,cy-pen/2+pen},bounds,symbol);
                if (plus) fill(commands, {cx-pen/2,cy-half,cx-pen/2+pen,cy+half},bounds,symbol);
            }
            auto format = node.resolved_font;
            format.alignment = UI_TEXT_ALIGN_CENTER;
            TextFormatScope number_format(format);
            append_centered_text(commands, {area.left+third,area.top,area.right-third,area.bottom},
                                 clip, ink, dpi, std::to_wstring(node.value).c_str());
            return;
        }
        case UI_TEXT_BOX:
        case UI_PASSWORD_BOX: {
            const bool editing = &node == focus;
#ifdef _WIN32
            Box paragraph=inset(logical_area,scaled(style.gap));
            paragraph.top=logical_area.top+std::max(0.0,(logical_area.bottom-logical_area.top-scaled(20))/2);
            paragraph.bottom=logical_area.bottom;
            if (node.accepts_return) { paragraph.top=logical_area.top+scaled(4); paragraph.bottom=logical_area.bottom-scaled(4); }
            label=paragraph;
#endif
            node.clear_button_hit = {};
            if (node.is_clear_button_enabled && !node.read_only && !node.text.empty() && !node.hosted_editor.composing &&
                area.right-area.left >= px(52) && area.bottom-area.top >= px(20)) {
                const int side = std::min(px(32), area.bottom-area.top);
                const int top = node.accepts_return ? area.top : (area.top+area.bottom-side)/2;
                node.clear_button_hit = {area.right-side-px(2), top, area.right-px(2), top+side};
                label.right = node.clear_button_hit.left;
#ifdef _WIN32
                paragraph.right = label.right;
#endif
            }
            node.text_bounds = label;
            EditorGeometry geometry{node.text_stops, node.caret,
                editing && caret_visible && !node.select_all};
            auto* hosted = editing || !node.hosted_editor.reveal ? &node.hosted_editor : nullptr;
            geometry.trailing=node.caret_trailing;
            if (hosted && !hosted->composing) {
                const auto [first,last]=node.selection();
                hosted->active=editing; hosted->first=editing ? first : last; hosted->last=last; hosted->caret=node.caret;
            }
            const auto& displayed = hosted && hosted->composing ? hosted->draft : node.text;
            if (hosted) {
                geometry.hosted = hosted; geometry.index = hosted->caret;
                geometry.show = editing && (caret_visible || hosted->composing) && hosted->first == hosted->last;
                geometry.selection = blue; geometry.selected_text = color(node, UI_THEME_ON_PRIMARY);
            }
            // A root document editor is the group's surface. The group owns
            // its border and corners; nested editors retain their own outline.
            if (!node.component) {
                if (dock_editor(node)) { fill(commands, area, clip, track); }
                else { outlined(node, area, clip, track, radii); }
            }
            const auto button = node.clear_button_hit;
            if (button.right > button.left) {
                const int cx = (button.left + button.right)/2, cy = (button.top + button.bottom)/2;
                const bool active = node.clearing_text || over;
                const auto badge = active ? accent : tint(track, ink, 68);
                rounded(commands, {cx-px(8),cy-px(8),cx+px(8),cy+px(8)}, clip, badge, px(8));
                const int radius = px(5);
                control_glyphs::cross(commands, {cx-radius, cy-radius, cx+radius, cy+radius},
                                      clip, active ? on_accent : track);
                clip.right = std::min(clip.right, button.left);
            }
            if (displayed.empty() && !node.placeholder_text.empty() && !(hosted && hosted->composing))
                append_text(commands, label, clip, tint(track, text_foreground(ink), 66), dpi, node.placeholder_text.c_str(), true, nullptr, false);
            auto text_color = ink;
            if (&node == focus && node.select_all && !hosted) {
                fill(commands, label, clip, blue);
                text_color = color(node, UI_THEME_ON_PRIMARY);
            }
            if (node.kind == UI_PASSWORD_BOX) {
                const std::wstring mask(displayed.size(), L'\u2022');
#ifdef _WIN32
                windows_text::append(commands,label,clip,text_foreground(text_color),dpi,mask.c_str(),true,&geometry,0,&paragraph,true);
#else
                append_text(commands, label, clip, text_color, dpi, mask.c_str(), true, &geometry);
#endif
#ifdef _WIN32
                const auto boundaries = windows_text::clusters(displayed);
                std::erase_if(node.text_stops, [&](const auto& stop) {
                    return !std::binary_search(boundaries.begin(), boundaries.end(), stop.index);
                });
#endif
            } else {
#ifdef _WIN32
                if (displayed.size() > TextPages::page_size) {
                    auto format = active_text_format();
                    if (!node.accepts_return) format.wrapping = UI_TEXT_NO_WRAP;
                    TextFormatScope editor_font(format);
                    if (!node.editor_pages) node.editor_pages = std::make_unique<EditorPages>();
                    node.editor_pages->draw(displayed, dpi, paragraph, clip, commands, text_foreground(text_color), geometry);
                } else {
                    node.editor_pages.reset();
                    windows_text::append(commands,label,clip,text_foreground(text_color),dpi,displayed.c_str(),!node.accepts_return,&geometry,0,&paragraph,true);
                }
#else
                append_text(commands, label, clip, text_color, dpi, displayed.c_str(), !node.accepts_return, &geometry);
#endif
            }
            return;
        }
        case UI_EXPANDER: {
            const auto background = &node == pressed ? selected : &node == hovered ? track : color(node, UI_THEME_PANEL);
            drawing::rounded(commands, area, clip, background, radii);
            const int side = px(16);
            const int top = (area.top + area.bottom - side) / 2;
            const auto direction = node.expanded ? node.expand_direction : UI_EXPAND_RIGHT;
            tree_chevron(commands, {area.left + px(8), top, area.left + px(8) + side, top + side}, clip, ink, direction);
            label.left = area.left + px(30);
            append_text(commands, label, clip, text_foreground(ink), dpi, node.header.c_str(), true);
            return;
        }
        case UI_TREE_ITEM: {
            if (node.tree_selected || &node == hovered || &node == pressed) {
                drawing::rounded(commands, area, clip, node.tree_selected || &node == pressed ? selected : track, radii);
            }
            if (show_focus) {
                const int stroke = px(2);
                const auto ring = color(node, UI_THEME_FOCUS);
                fill(commands, {area.left, area.top, area.right, area.top + stroke}, clip, ring);
                fill(commands, {area.left, area.bottom - stroke, area.right, area.bottom}, clip, ring);
                fill(commands, {area.left, area.top, area.left + stroke, area.bottom}, clip, ring);
                fill(commands, {area.right - stroke, area.top, area.right, area.bottom}, clip, ring);
            }
            const int side = px(12);
            const int top = (area.top + area.bottom - side) / 2;
            if (node.item_count() > 0) {
                tree_chevron(commands, {area.left + px(8), top, area.left + px(8) + side, top + side},
                             clip, ink, node.expanded ? UI_EXPAND_DOWN : UI_EXPAND_RIGHT);
            }
            if (node.tree_header) return;
            label.left = area.left + px(28);
            append_text(commands, label, clip, ink, dpi, node.display_text().c_str(), true);
            return;
        }
        case UI_DATA_GRID_ROW: case UI_LIST_ITEM:
        case UI_TAB_ITEM: {
            const bool current = node.is_selected_item();
            if (glass_navigation_item) {
                // Leave the glass rim and its highlights visible around the row.
                const int side = std::min(px(6), (area.right - area.left) / 4);
                const int end = px(3);
                const Rect highlight{area.left + side, area.top + end, area.right - side, area.bottom - end};
                node.painted_corners = resolve(node, highlight, shape.navigation_item_radius);
                const auto radius = pixels(node.painted_corners.radius);
                if (current || &node == hovered || &node == pressed) {
                    auto coating = selected;
                    coating[3] = current ? 255 : &node == pressed ? 220 : 145;
                    drawing::rounded(commands, highlight, clip, coating, radius);
                }
                if (show_focus && node.is_enabled()) {
                    drawing::rounded(commands, highlight, clip, color(node, UI_THEME_FOCUS), radius, px(1));
                }
                label.left += side;
                label.right -= side;
            } else {
                drawing::rounded(commands, area, clip, current ? selected : track, radii);
            }
            if (node.kind == UI_TAB_ITEM) {
                if (!node.realized_template && label.right > label.left) {
                    label.top = initial_area.top + std::max(0,(initial_area.bottom-initial_area.top-text_line_height(dpi))/2);
                    append_text(commands,label,clip,ink,dpi,node.text.c_str(),true);
                }
            } else append_text(commands, label, clip, ink, dpi, node.text.c_str());
            return;
        }
        case UI_COMBO_BOX: {
            outlined(node, area, clip, track, radii);
            const int center_x = area.right - gap() - px(5);
            const int center_y = (area.top + area.bottom) / 2;
            const int half = px(10);
            tree_chevron(commands, {center_x-half, center_y-half, center_x+half, center_y+half},
                         intersect(area, clip), over || down || node.expanded ? accent : ink,
                         node.expanded ? UI_EXPAND_UP : UI_EXPAND_DOWN);
            label.right = center_x - px(8);
            const auto& items = node.item_panel().children;
            if (node.value < items.size() && items[node.value]->selection_visual()) return;
            const bool show_item = (!node.parent || node.parent->kind != UI_MENU_BAR) &&
                node.value < items.size() && items[node.value]->visibility != UI_COLLAPSED;
            const auto* caption = show_item ? items[node.value]->display_text().c_str() : node.display_text().c_str();
            if (glass_bar) append_centered_text(commands, {label.left, area.top, label.right, area.bottom}, clip, ink, dpi, caption);
            else append_text(commands, label, clip, ink, dpi, caption);
            return;
        }
        case UI_SWITCH: {
            const auto& toggle = shape.toggle;
            const int row = area.bottom - area.top;
            const int available = area.right - area.left;
            const int target_width = indicator_width(node, row);
            const int width = fit_indicator(node, target_width, available);
            if (row <= 0 || width <= 0) return;
            const auto metric = [&](int dip) {
                const int natural = control_metric(dip, dpi, node.height >= 0, row);
                return std::max(1, int((std::int64_t(natural) * width + target_width / 2) / target_width));
            };
            const int height = std::min(row, metric(toggle.height));
            const int left = area.left + std::min(gap(), (available - width) / 2);
            const int top = (area.top + area.bottom - height) / 2;
            const Rect bounds{left, top, left + width, top + height};
            if (show_focus) {
                rounded(commands, inset(bounds, -px(2)), clip, color(node, UI_THEME_FOCUS), height / 2 + px(2));
            }
            const int stroke = std::min(height / 2, metric(toggle.stroke));
            const auto background = node.value ? accent : down ? tint(selected, divider, 12) : over ? selected : track;
            if (!node.value) rounded(commands, bounds, clip, border_ink, height / 2);
            rounded(commands, node.value ? bounds : inset(bounds, stroke), clip, background,
                    std::max(0, height / 2 - (node.value ? 0 : stroke)));
            const int diameter = std::min(height, metric(down ? toggle.pressed_thumb :
                                          node.value ? toggle.on_thumb : toggle.off_thumb));
            const int thumb_top = top + (height - diameter) / 2;
            const int margin = std::min((width - diameter) / 2, std::max(stroke, (height - diameter) / 2));
            const int thumb_left = node.value ? bounds.right - margin - diameter : left + margin;
            const Color thumb = toggle.light_thumb && enabled && !shape.high_contrast
                ? theme_rgb(0xffffff) : node.value ? on_accent : border_ink;
            rounded(commands, {thumb_left, thumb_top, thumb_left + diameter, thumb_top + diameter},
                    clip, thumb, diameter / 2);
            label.left = bounds.right + gap();
            break;
        }
        case UI_CHECK_BOX:
        case UI_RADIO_BUTTON: {
            const bool radio = node.kind == UI_RADIO_BUTTON;
            const int height = area.bottom - area.top;
            const int width = area.right - area.left;
            const int side = std::min(height, fit_indicator(node, indicator_width(node, height), width));
            if (side <= 0) return;
            const int top = (area.top + area.bottom - side) / 2;
            const int padding = std::min(indicator_padding(node), (width - side) / 2);
            const int left = area.left + padding;
            const Rect indicator{left, top, left + side, top + side};
            if (radio) {
                radii.fill(side / 2);
            } else {
                node.painted_corners = resolve(node, indicator, side * 16. / dpi);
                radii = pixels(node.painted_corners.radius);
            }
            if (show_focus) {
                drawing::rounded(commands, inset(indicator, -px(2)), clip, color(node, UI_THEME_FOCUS),
                                 inset_radii(radii, -px(2)), px(2));
            }
            const auto background = down ? tint(selected, divider, 12) : over ? selected : track;
            const int border = radio ? std::max(1, (side + 5) / 10) : std::max(1, (side + 9) / 18);
            const auto edge = down || over ? accent : border_ink;
            if (radio) {
                drawing::rounded(commands, indicator, clip, node.value ? accent : edge, radii);
                drawing::rounded(commands, inset(indicator, border), clip, background, inset_radii(radii, border));
                if (node.value) rounded(commands, inset(indicator, side / 4), clip, accent, side / 2);
            } else {
                const auto role = node.appearance;
                const bool transparent = role == "Transparent" && !shape.high_contrast;
                const bool quiet = transparent || role == "Subtle" || role == "Secondary";
                const bool filled = node.value && (!quiet || shape.high_contrast);
                const bool danger = role == "Danger" && enabled && !shape.high_contrast;
                const auto danger_paint = danger ? button_paint(node, false) : ButtonPaint{};
                const auto selected_color = danger ? danger_paint.face : accent;
                const auto frame = node.value || danger || (enabled && role == "Primary") ? selected_color : edge;
                if (filled) {
                    drawing::rounded(commands, indicator, clip, selected_color, radii);
                } else if (transparent && !over && !down) {
                    drawing::rounded(commands, indicator, clip, frame, radii, border);
                } else {
                    const auto face = node.value && role == "Secondary" && enabled ? selected : background;
                    drawing::rounded(commands, indicator, clip, frame, radii);
                    drawing::rounded(commands, inset(indicator, border), clip, face, inset_radii(radii, border));
                }
                if (node.value) {
                    const auto mark = danger ? danger_paint.marker : filled ? on_accent : accent;
                    if (node.value == 1 && !node.icon_name.empty()) {
                        icon(node.icon_name, inset(indicator, side / 10), clip, mark, &node, UI_STRETCH_UNIFORM);
                    } else {
                        control_glyphs::check(commands, indicator, clip, mark, node.value == 2);
                    }
                }
            }
            label.left = indicator.right + gap();
            label.right = area.right - padding;
            break;
        }
        case UI_SLIDER:
        case UI_PROGRESS_BAR: {
            const bool slider = node.kind == UI_SLIDER;
            const int height = area.bottom - area.top;
            const int width = area.right - area.left;
            if (width < 2 || height < 2) return;
            const bool explicit_height = node.height >= 0;
            const int y = (area.top + area.bottom) / 2;
            const int half_track = std::clamp(control_metric(slider ? 2 : 3, dpi, explicit_height, height), 1, height / 2);
            const int padding = slider ? slider_padding(shape, style, dpi, explicit_height, width, height)
                                       : std::min(gap(), (width - 1) / 2);
            const Rect bar{area.left + padding, y - half_track, area.right - padding, y + half_track};
            const auto span = node.maximum - node.minimum;
            const auto fraction = !std::isfinite(span)
                ? (node.range_value() * .5 - node.minimum * .5) / (node.maximum * .5 - node.minimum * .5)
                : span > 0 ? (node.range_value() - node.minimum) / span : 0.;
            const int end = bar.left + int((bar.right - bar.left) * std::clamp(fraction, 0., 1.));
            const auto rail = shape.high_contrast ? divider : tint(track, divider, enabled ? 24 : 11);
            rounded(commands, bar, clip, rail, half_track);
            rounded(commands, {bar.left, bar.top, end, bar.bottom}, clip, accent, half_track);
            if (slider) {
                if (show_focus) {
                    drawing::rounded(commands, area, clip, color(node, UI_THEME_FOCUS),
                                     px(shape.input_radius), px(2));
                }
                const int radius = slider_radius(shape, dpi, explicit_height, width, height);
                const Rect thumb{end - radius, y - radius, end + radius, y + radius};
                if (show_focus || over || down || node.dragging) {
                    rounded(commands, inset(thumb, -px(2)), clip,
                            color(node, show_focus ? UI_THEME_FOCUS : UI_THEME_SELECTED), radius + px(2));
                }
                rounded(commands, thumb, clip, accent, radius);
                const int ring = std::max(1, control_metric(3, dpi, explicit_height, height));
                if (shape.slider_ring && radius > ring) {
                    rounded(commands, inset(thumb, ring), clip, on_accent, radius - ring);
                }
            }
            return;
        }
        case UI_SEPARATOR:
            if (node.vertical()) fill(commands,{area.left+px(3),area.top,area.left+px(4),area.bottom},clip,track);
            else fill(commands, {area.left, area.top + px(3), area.right, area.top + px(4)}, clip, track);
            return;
        case UI_IMAGE:
        case UI_ICON: {
            if (node.kind == UI_ICON && !node.icon_name.empty()) {
                auto stretch = node.stretch;
                if (!stretch && (node.layout.width >= 0 || node.height >= 0)) stretch = UI_STRETCH_UNIFORM;
                icon(node.icon_name,area,clip,control_ink(node,ink),&node,stretch);
                return;
            }
            image(resolved_image(node), area, clip, node.kind == UI_ICON ? 20 : 36, node.stretch);
            return;
        }
        default:
            break;
        }
        if (node.kind == UI_LABEL && button_content(node)) {
            area.top += std::max(0, (area.bottom - area.top - text_line_height(dpi)) / 2);
            node.text_bounds = area;
            append_text(commands, area, clip, control_ink(node, ink), dpi, node.display_text().c_str(), true, nullptr, false);
        } else if (node.kind == UI_LABEL && !glass_bar && label.right > label.left &&
                   (node.resolved_font.wrapping == UI_TEXT_NO_WRAP || !text_format::owner(node,UI_PROPERTY_TEXT_WRAPPING))) {
            label.top = area.top + std::max(0,(area.bottom-area.top-text_line_height(dpi))/2);
            node.text_bounds = label;
            append_text(commands,label,clip,ink,dpi,node.display_text().c_str(),true);
        } else if (glass_bar) { append_centered_text(commands, {label.left, area.top, label.right, area.bottom}, clip, ink, dpi, node.display_text().c_str()); }
        else { append_text(commands, label, clip, ink, dpi, node.display_text().c_str()); }
    }

    Box arrange(const ui_node& node, Box area) const
    {
        auto& cache = node.layout_cache;
        const auto& slot = cache.slot;
        if (cache.arrange_valid && slot.left == area.left && slot.top == area.top &&
            slot.right == area.right && slot.bottom == area.bottom) {
            ++cache.arrange_hits; return cache.arranged;
        }
        ++cache.arranges;
        cache.slot = area;
        cache.arranged = compute_arrange(node, area);
        cache.arrange_valid = true;
        return cache.arranged;
    }

    Box compute_arrange(const ui_node& node, Box area) const
    {
        const auto& l = node.layout;
        area.left += scaled(l.margin[0]); area.top += scaled(l.margin[1]);
        area.right = std::max(area.left, area.right - scaled(l.margin[2]));
        area.bottom = std::max(area.top, area.bottom - scaled(l.margin[3]));
        const auto align = [](double& start, double& end, double desired, unsigned alignment) {
            const double extra = std::max(0.0, end - start - desired);
            if (alignment == 2) start += extra / 2;
            if (alignment == 3) start += extra;
            end = start + desired;
        };
        double width = l.width >= 0 ? scaled(l.width) : l.horizontal == 0 ? area.right - area.left : natural_width(node);
        width = std::clamp(width, scaled(l.min_width), scaled(l.max_width));
        double height = node.height >= 0 ? scaled(node.height) : l.vertical == 0 ? area.bottom - area.top : natural_height(node,width);
        height = std::clamp(height, scaled(l.min_height), scaled(l.max_height));
        align(area.left, area.right, width, l.horizontal);
        align(area.top, area.bottom, height, l.vertical);
        if (is_button(node.kind) && l.width < 0 && l.horizontal == 0 && !l.horizontal_set) {
            const auto parent = node.parent ? node.parent->kind : UI_STACK_PANEL;
            if (parent == UI_STACK_PANEL || parent == UI_SCROLL_VIEW || parent == UI_PANEL ||
                parent == UI_TAB_ITEM || parent == UI_TREE_ITEM ||
                parent == UI_TOOL_BAR || is_popup(parent)) {
                area.right = area.left + std::clamp(std::min(area.right - area.left, natural_width(node)), scaled(l.min_width), scaled(l.max_width));
            }
        }
        return area;
    }

    void viewbox(ui_node& node, Box area, Rect clip) {
        if (node.layout_children.empty()) return;
        auto& child = *node.layout_children.front();
        area = inset(area,scaled(node.padding));
        const double width = measure_width(child), height = measure(child,width);
        if (width <= 0 || height <= 0) return;
        const auto [sx,sy] = stretch_scale(node.stretch.value_or(UI_STRETCH_UNIFORM),(area.right-area.left)/width,(area.bottom-area.top)/height);
        if (sx <= 0 || sy <= 0) return;
        const double left = area.left + ((area.right-area.left)-width*sx)/2;
        const double top = area.top + ((area.bottom-area.top)-height*sy)/2;
        transformed({sx,0,0,sy,left,top}, clip, [&](Rect source_clip) {
            draw(child,{0,0,width,height},source_clip);
        });
    }

    template<class Draw>
    void transformed(const ui_matrix& matrix, Rect clip, Draw draw_local) {
        const auto inverse = affine::inverse(matrix);
        if (!inverse) return;
        const auto source = affine::bounds(*inverse,clip);
        const Rect source_clip = Box{std::floor(source.left),std::floor(source.top),
                                     std::ceil(source.right),std::ceil(source.bottom)};
        std::vector<ui_node*> local_order;
        auto* saved_order = paint_order;
        if (!paint_order) paint_order = &local_order;
        const auto first_node = paint_order->size();
        const auto first_decoration = decorations.mark();
        const auto first_command = commands.size();
        if (list) {
            list->flush(commands);
            list->clip(clip);
            list->transform(matrix);
        }
        draw_local(source_clip);
        if (list) { list->flush(commands); list->restore(); list->restore(); }
        drawing::transform(commands,first_command,matrix,clip);
        decorations.transform(first_decoration,matrix,*inverse,clip);
        if (list) list->consumed(commands.size());
        const auto bounds = [&](Rect r) -> Rect {
            return empty(r) ? Rect{} : Rect(affine::bounds(matrix,r));
        };
        for (size_t i = first_node; i < paint_order->size(); ++i) {
            auto& n = *(*paint_order)[i];
            n.world_transform = affine::compose(n.world_transform,matrix);
            n.bounds = bounds(n.bounds);
            n.visible = intersect(bounds(n.visible),clip);
            n.text_bounds = bounds(n.text_bounds);
            n.scrollbar = bounds(n.scrollbar);
            n.scrollbar_thumb = bounds(n.scrollbar_thumb);
            n.horizontal_bar = bounds(n.horizontal_bar);
            n.horizontal_thumb = bounds(n.horizontal_thumb);
            n.viewport = bounds(n.viewport);
            auto caret = affine::map(matrix,n.hosted_editor.caret_x,n.hosted_editor.caret_y);
            n.hosted_editor.caret_x = int(std::round(caret.x));
            n.hosted_editor.caret_y = int(std::round(caret.y));
        }
        paint_order = saved_order;
    }

    void draw_cell_selection(const ui_node& row, Rect clip) {
        auto& grid = *row.item_owner();
        const auto& table = *grid.table;
        const auto& selection = *table.cell_selection;
        if (selection.rows.empty() || row.children.empty()) return;
        auto* cells = row.children.front();
        if (grid.item_template) {
            if (table.presenter >= cells->children.size()) return;
            cells = cells->children[table.presenter];
        }
        auto highlight = color(grid,UI_THEME_PRIMARY);
        highlight[3] = 64;
        for (uint32_t slot = 0; slot < cells->children.size() && slot < table.visible; ++slot) {
            const auto column = table.logical_column(slot);
            if (!selection.contains(row.collection_item_id,column) || table.columns[column].hidden()) continue;
            const auto* cell = cells->children[slot];
            const auto visible = intersect(clip,cell->visible);
            if (!cell->is_visible() || empty(visible)) continue;
            fill(commands,visible,visible,highlight);
            if (row.collection_item_id == selection.range.active_identity && column == selection.range.active_column)
                drawing::rounded(commands,cell->bounds,visible,color(grid,UI_THEME_FOCUS),0,px(1));
        }
    }

    void custom_content(const ui_node& node, Rect clip) {
        const auto visible = intersect(node.bounds, clip);
        if (empty(visible)) return;
        TextFormatScope font_scope(node.resolved_font);
        PanelCallbackScope guard(node.owner);
        if (node.render_callback) {
            const auto status = drawing::render_node(node, *node.render_callback, visible, dpi, commands);
            if (status != UI_OK) binding_app_error(node.owner, status);
        }
        if (node.adorners) decorations.paint(node,clip,dpi);
    }

    void draw(ui_node& node, Box area, Rect clip) {
        node.world_transform = affine::identity;
        const bool layout = !affine::trivial(node.layout_transform);
        const auto paint_layer = [&](Rect source_clip) {
            const auto start = commands.size();
            auto* recorder=list;
            const bool bitmap=node.effect.kind!=UI_EFFECT_NONE || node.brushes[UI_BRUSH_OPACITY_MASK] ||
                node.kind==UI_DOCK_HOST || drawing::shape_kind(node.kind) || node.kind==UI_IMAGE || node.kind==UI_ICON ||
                node.brushes[UI_BRUSH_BACKGROUND] || node.brushes[UI_BRUSH_OUTLINE];
            const bool glyphs=node.kind==UI_TEXT_BLOCK || is_editor(node.kind);
            if (recorder) {
                recorder->flush(commands);
                if (bitmap || glyphs) list=nullptr;
                if (!bitmap && node.opacity<1) recorder->layer(node.opacity);
            }
            draw_content(node,area,source_clip);
            if ((node.render_callback || node.adorners) && node.is_visible())
                custom_content(node, source_clip);
            if (recorder && !bitmap) {
                recorder->flush(commands,glyphs ? drawing::CommandKind::glyph_coverage : drawing::CommandKind::rectangles);
                if (node.opacity<1) recorder->restore();
            }
            drawing::effect_layer(commands,start,node.effect,node.brushes[UI_BRUSH_OPACITY_MASK].get(),
                                  node.bounds,source_clip,node.opacity,dpi/96.);
            list=recorder;
            if (recorder) {
                if (bitmap) recorder->flush(commands,drawing::CommandKind::image);
                recorder->consumed(commands.size());
            }
        };
        if (!layout && affine::trivial(node.render_transform)) {
            paint_layer(clip);
        } else {
            auto placement = affine::identity;
            if (layout) {
                const auto size = layout_source_size(node,area.right-area.left);
                const auto& l = node.layout;
                const double left = area.left+scaled(l.margin[0]), top = area.top+scaled(l.margin[1]);
                const auto target = affine::bounds(node.layout_transform,{0,0,size.width,size.height});
                const double spare_x = std::max(0.,area.right-scaled(l.margin[2])-left-target.right+target.left);
                const double spare_y = std::max(0.,area.bottom-scaled(l.margin[3])-top-target.bottom+target.top);
                placement = node.layout_transform;
                placement.offset_x += left-target.left + (l.horizontal==2 ? spare_x/2 : l.horizontal==3 ? spare_x : 0);
                placement.offset_y += top-target.top + (l.vertical==2 ? spare_y/2 : l.vertical==3 ? spare_y : 0);
                area = {-scaled(l.margin[0]),-scaled(l.margin[1]),size.width+scaled(l.margin[2]),size.height+scaled(l.margin[3])};
            }
            const Box box = arrange(node,area);
            const auto render = affine::around(node.render_transform,
                box.left + (box.right-box.left)*node.transform_origin.x,
                box.top + (box.bottom-box.top)*node.transform_origin.y,dpi/96.);
            const auto matrix = affine::compose(render,placement);
            if (!affine::inverse(matrix)) {
                node.world_transform = matrix;
                node.visible = {}; node.bounds = affine::bounds(matrix,box);
                return;
            }
            transformed(matrix,clip,paint_layer);
        }

    }

    void draw_content(ui_node& node, Box area, Rect clip, bool presented = false)
    {
        TextFormatScope font_scope(node.resolved_font);
        node.painted_corners.source = nullptr;
        if (node.visibility == UI_COLLAPSED) return;
        if (!node.is_visible()) { node.bounds = arrange(node,area); return; }
        if (is_popup(node.kind)) {
            node.bounds = area;
            node.visible = intersect(area, clip);
            node.local_hit = node.visible;
            // An anchored popup can occupy a zero-height slot at the very end of a panel.
            // draw_popups checks the anchor's actual visibility after layout.
            if (node.value && (node.anchor || (area.top >= clip.top && area.top < clip.bottom))) popups.push_back(&node);
            return;
        }
        if (!presented) area = arrange(node, area);
        node.bounds = area;
        node.visible = intersect(area, clip);
        node.local_hit = node.visible;
        node.horizontal_bar = {}; node.horizontal_thumb = {};
        node.scrollbar = {};
        node.scrollbar_thumb = {};
        const bool viewport = node.kind == UI_SCROLL_VIEW || node.kind == UI_LIST_VIEW ||
            node.kind == UI_TREE_VIEW || node.kind == UI_DATA_GRID;
        const bool clip_children = node.clip_to_bounds || viewport || !is_container(node.kind);
        if (clip_children && empty(node.visible)) return;
        if (!presented && paint_order && !empty(node.visible)) paint_order->push_back(&node);
#ifdef _WIN32
        if (node.native_control && node.accepts_input() && !empty(node.visible) && native_control::handle(node))
            interactive.push_back(&node);
#endif
        if (clip_children) clip = node.visible;
        // The frame places the viewport. Its native host still owns scrolling,
        // hit testing, virtual rows, popup state and editing transactions.
        if (node.is_items_presenter && node.component_scope->host->kind != UI_ITEMS_CONTROL) {
            draw_content(*node.component_scope->host, area, node.visible, true);
            return;
        }
        if (node.component && is_editor(node.kind)) {
            // Keep the same editor bounds and a single native interaction target.
            for (auto* frame : node.layout_children) draw(*frame, area, node.visible);
            leaf(node, area, node.visible);
            return;
        }
        // A component boundary contributes scope and behavior, while its visual root owns appearance.
        if (node.component && !presented && !node.tree_header) {
            if (!node.items_presenter && is_interactive(node.kind) && node.is_enabled() && !empty(node.visible)) interactive.push_back(&node);
            for (auto* child : node.layout_children) { draw(*child, area, clip); }
            return;
        }
        if (drawing::shape_kind(node.kind)) {
            drawing::paint_shape(node.kind,node.geometry.get(),node.brushes[UI_BRUSH_BACKGROUND].get(),
                node.brushes[UI_BRUSH_OUTLINE].get(),node.stroke_thickness,area,clip,dpi/96.,commands,node.line_coordinates);
            return;
        }
        if (node.kind == UI_BORDER) {
            const bool themed_stack = shape.card_child_mode != UI_CORNER_INHERIT &&
                !node.layout_children.empty() && node.layout_children.front()->kind == UI_STACK_PANEL;
            node.painted_corners = resolve(node, area, themed_stack ? shape.card_radius : 0);
            auto resolved = node.border;
            if (themed_stack || node.painted_corners.mode != UI_CORNER_FIXED)
                resolved.radius = node.painted_corners.radius;
            if (!node.brushes[UI_BRUSH_BACKGROUND] && !node.brushes[UI_BRUSH_OUTLINE]) {
                border::paint(resolved,area,clip,dpi,commands);
            } else {
                for (auto target : {UI_BRUSH_BACKGROUND, UI_BRUSH_OUTLINE}) {
                    auto style = resolved;
                    const auto& brush = node.brushes[target];
                    if (target == UI_BRUSH_BACKGROUND) {
                        style.brush = 0;
                        if (brush) style.background = 0xffffffff;
                    } else {
                        style.background = 0;
                        if (brush) style.brush = 0xffffffff;
                    }
                    const auto start = commands.size();
                    border::paint(style,area,clip,dpi,commands);
                    if (brush) drawing::shade(commands,start,*brush,area,dpi/96.);
                }
            }
            if (!node.layout_children.empty()) {
                auto content = inset(area, scaled(node.padding));
                content.left += border_inset(node, 0); content.top += border_inset(node, 1);
                content.right = std::max(content.left, content.right - border_inset(node, 2));
                content.bottom = std::max(content.top, content.bottom - border_inset(node, 3));
                draw(*node.layout_children.front(), content, clip);
            }
            return;
        }
        if (node.kind == UI_EXPANDER) { expander(node, area, clip); return; }
        if (node.kind == UI_COMMAND_BAR) { command_bar(node, area, clip); return; }
        if (has_content(node.kind)) {
            const bool button = node.kind == UI_BUTTON;
            auto content = button ? button_metrics(node).inner(area) : inset(area, scaled(node.padding));
            if (button) leaf(node, area, node.visible);
            if (!node.layout_children.empty()) {
                auto& child = *node.layout_children.front();
                if (button) {
                    // Center the entire visual, retaining explicit child alignment
                    // and explicit Stretch. Width includes the child's margins.
                    if (!child.layout.horizontal_set) {
                        const double desired = measure_width(child);
                        const double spare = std::max(0.,content.right-content.left-desired);
                        if (node.resolved_font.alignment == UI_TEXT_ALIGN_CENTER) content.left += spare/2;
                        if (node.resolved_font.alignment == UI_TEXT_ALIGN_RIGHT) content.left += spare;
                        content.right = std::min(content.right,content.left+desired);
                    }
                    if (!child.layout.vertical) {
                        const double spare = std::max(0.,content.bottom-content.top-measure(child,content.right-content.left));
                        content.top += spare/2;
                        content.bottom -= spare/2;
                    }
                }
                draw(child, content, button ? intersect(content,clip) : clip);
            } else if (presents_icon(node)) {
                command_content(node,*node.presented_button,content,clip,control_ink(node,color(node,UI_THEME_TEXT)));
            } else if (!button && !node.display_text().empty()) {
                if (node.presented_button && is_button(node.presented_button->kind)) {
                    const auto height = natural_height(node,content.right-content.left+2*scaled(node.padding));
                    content.top += std::max(0.,(area.bottom-area.top-height)/2);
                }
                append_text(commands, content, clip, text_foreground(color(node, UI_THEME_TEXT)), dpi, node.display_text().c_str(), false);
            }
            return;
        }
        if (node.realized_template && node.kind != UI_TREE_ITEM && !node.layout_children.empty()) {
            if (is_list_item_or_row(node.kind)) {
                node.painted_corners = resolve(node, area, shape.input_radius);
                drawing::rounded(commands,area,clip,color(node,node.is_selected_item() ? UI_THEME_SELECTED : UI_THEME_CONTROL),pixels(node.painted_corners.radius));
                if (node.is_enabled()) interactive.push_back(&node);
            }
            draw(*node.layout_children.front(),area,clip);
            if (node.kind == UI_DATA_GRID_ROW && node.item_owner() && node.item_owner()->table && node.item_owner()->table->cell_selection)
                draw_cell_selection(node,intersect(node.visible,clip));
            return;
        }
        if (node.kind == UI_VIEWBOX) { viewbox(node,area,clip); return; }
        if (node.kind == UI_DOCUMENT_VIEW) {
            if (node.scroll_dpi && node.scroll_dpi!=dpi) node.offset *= double(dpi)/node.scroll_dpi;
            node.scroll_dpi = dpi;
            document::paint(node, area, clip, style, dpi, commands);
            const double unit = 96. / dpi;
            const double width = (area.right-area.left)*unit;
            node.scrolling().metrics = {0,node.offset*unit,width,(area.bottom-area.top)*unit,
                                        width,node.document->height*unit,0,node.scroll_limit*unit};
            if (!empty(node.scrollbar)) {
                paint_scroll_bar(node, node.scrollbar, node.scrollbar_thumb, clip, false);
            }
            if (node.is_enabled()) interactive.push_back(&node);
            scrollable.push_back(&node);
            return;
        }
        if (node.kind == UI_DOCK_HOST && node.workspace) {
            docking::paint(*node.workspace, node.dock_window, area, clip, style, shape, dpi, commands,
                [&](ui_node& content, Rect bounds, Rect content_clip) {
                    const auto* previous = dock_surface; dock_surface = &content;
                    // Floating roots are synthetic hosts and do not own content in children.
                    // Prepare the selected content for this window even before the main window's first paint.
                    if (prepare_dock_content) (*prepare_dock_content)(content);
                    prepare_layout(content);
                    draw(content, bounds, content_clip); dock_surface = previous;
                });
            return;
        }
        if (node.kind == UI_DOCK_DOCUMENT || node.kind == UI_DOCK_TOOL) {
            for (auto* child : node.layout_children) { draw(*child, area, clip); }
            return;
        }
        if (node.kind == UI_COMBO_BOX) {
            leaf(node, area, clip);
            if (node.value < node.item_panel().children.size()) {
                if (auto* selected = node.item_panel().children[node.value]->selection_visual()) {
                    const auto count = interactive.size();
                    const auto left = std::min(area.right,area.left+gap());
                    draw(*selected,{left,area.top,std::max(left,area.right-gap()-px(13)),area.bottom},node.visible);
                    // The selection box is a preview. Its pointer and keyboard target is the ComboBox.
                    interactive.resize(count);
                }
            }
            if (node.expanded) {
                popups.push_back(&node);
            }
            return;
        }
        if (node.kind == UI_TAB_VIEW || node.kind == UI_NAVIGATION_VIEW) {
            const double header = tab_height(node);
            const bool vertical = node.kind == UI_NAVIGATION_VIEW;
            std::vector<Box> headers(node.layout_children.size());
            const double rail = std::min(scaled(120), (area.right - area.left) / 2);
            if (vertical) {
                if (shape.glass) {
                    glass(node, Box{area.left, area.top, area.left + rail, area.bottom}, clip);
                }
                const std::vector<double> heights(headers.size(), header);
                layout::stack({area.left, area.top, area.left + rail, area.bottom}, scaled(style.gap), heights, headers);
            } else {
                tab_slots(node,{area.left, area.top, area.right, area.top + header},headers);
            }
            for (std::size_t i = 0; i < headers.size(); ++i) {
                auto& tab = *node.layout_children[i];
                tab.bounds = arrange(tab, headers[i]);
                tab.visible = intersect(tab.bounds, intersect(headers[i],clip));
                if (tab.visibility != UI_VISIBLE) tab.visible = {};
                if (!empty(tab.visible)) {
                    leaf(tab, tab.bounds, tab.visible);
                    if (tab.realized_template && !tab.children.empty()) {
                        const auto count = interactive.size();
                        draw(*tab.children.front(),tab.bounds,tab.visible);
                        interactive.resize(count);
                    }
                }
            }
            if (node.value < node.children.size() && node.children[node.value]->visibility == UI_VISIBLE) {
                double top = vertical ? area.top : area.top + header + scaled(node.spacing < 0 ? style.gap : node.spacing);
                const double left = vertical ? area.left + rail + scaled(style.gap) : area.left;
                for (auto* child : node.children[node.value]->layout_children) {
                    const double height = child->kind == UI_SCROLL_VIEW && child->height < 0
                        ? std::max(0.0, area.bottom - top) : measure(*child,area.right-left);
                    draw(*child, {left, top, area.right, top + height}, clip);
                    top += height + scaled(style.gap);
                }
            }
            return;
        }
        if (node.kind == UI_TREE_ITEM) {
            double height = scaled(std::min(style.control_height, 32u));
            if (node.tree_header && node.tree_header->visibility != UI_COLLAPSED)
                height = std::max(height, measure(*node.tree_header, std::max(0.0,area.right-area.left-scaled(28))));
            node.visible = intersect({area.left, area.top, area.right, area.top + height}, clip);
            if (!empty(node.visible)) {
                leaf(node, Box{area.left, area.top, area.right, area.top + height}, node.visible);
                if (node.tree_header && node.tree_header->visibility != UI_COLLAPSED)
                    draw(*node.tree_header, {area.left + scaled(28), area.top, area.right, area.top + height}, node.visible);
            }
            if (node.expanded) {
                const double spacing = node.spacing < 0 ? 0 : scaled(node.spacing);
                double top = area.top + height + spacing;
                for (auto* child : node.layout_children) {
                    if (child == node.tree_header) continue;
                    const double child_height = measure(*child,std::max(0.0,area.right-area.left-scaled(24)));
                    draw(*child, {area.left + scaled(24), top, area.right, top + child_height}, clip);
                    top += child_height + spacing;
                }
            }
            return;
        }
        if (!is_container(node.kind)) {
            leaf(node, area, clip);
            return;
        }
        const double spacing = node.spacing < 0 ? (node.kind == UI_TREE_VIEW ? 0 : default_gap(node)) : scaled(node.spacing);
        if (shape.glass && (node.kind == UI_TOOL_BAR || node.kind == UI_MENU_BAR)) {
            glass(node, area, clip);
        }
        if (node.kind == UI_PANEL) {
            fill(commands, area, clip, color(node, UI_THEME_PANEL));
            if (!node.panel_callbacks) area = inset(area, spacing);
        }
        const double padding = shape.glass && (node.kind == UI_TOOL_BAR || node.kind == UI_MENU_BAR)
            ? std::max(node.padding, 6.0) : node.padding;
        area = inset(area, scaled(padding));
        if (empty(area) && clip_children) return;
        if (viewport && node.scroll_dpi != dpi) {
            // Offsets belong to the last arranged viewport. Rescale once, even
            // for hidden tabs and views moved between windows on different monitors.
            if (node.scroll_dpi) {
                const double ratio = double(dpi) / node.scroll_dpi;
                node.horizontal_offset *= ratio;
                node.offset *= ratio;
            }
            node.scroll_dpi = dpi;
        }
        auto& panel = node.item_panel();
        const bool virtual_list = (node.kind == UI_LIST_VIEW || node.kind == UI_DATA_GRID) && node.items_source;
        const bool fixed_rows = virtual_list || (node.kind == UI_LIST_VIEW && node.items_columns > 1);
        // Headers occupy slots in the scroll extent, never collection indices
        // or row containers. A grid's own sort/hierarchy can break group ranges.
        const auto* groups = virtual_list && node.items_columns == 1 && (!node.table || node.table->order.empty()) &&
            !node.items_source->collection->groups.empty() ? &node.items_source->collection->groups : nullptr;
        const auto row_slot = [&](size_t index) {
            size_t slot = index / node.items_columns;
            if (groups) slot += std::upper_bound(groups->begin(),groups->end(),index,
                [](size_t row,const auto& group) { return row < group.first; }) - groups->begin();
            return slot;
        };
        const auto headers_before = [&](size_t slot) {
            size_t low = 0, high = groups ? groups->size() : 0;
            while (low < high) {
                const auto mid = low+(high-low)/2;
                if ((*groups)[mid].first + mid < slot) low = mid+1;
                else high = mid;
            }
            return low;
        };
        auto record_scroll = [&](double width, double height, double extent_width, double extent_height) {
            const double unit = 96. / dpi;
            node.scrolling().metrics = {
                node.horizontal_offset*unit, node.offset*unit,
                width*unit, height*unit, extent_width*unit, extent_height*unit,
                node.horizontal_limit*unit, node.scroll_limit*unit
            };
        };
        uint32_t reveal_column = UINT32_MAX;
        if (node.scroll_state && node.scroll_state->status == UI_REVEAL_PENDING) {
            // Resolve against this frame's display order. A row index cached at request
            // time could now identify an unrelated item after sorting or filtering.
            auto& request = *node.scroll_state;
            request.status = UI_REVEAL_UNAVAILABLE;
            if (virtual_list &&
                (request.column == UINT32_MAX || (node.table && request.column < node.table->columns.size() &&
                                                  !node.table->columns[request.column].hidden()))) {
                const auto& collection = *node.items_source->collection;
                const auto total = node.item_count();
                for (uint32_t i = 0; i < total; ++i) {
                    const auto source = node.table ? node.table->source_index(i) : i;
                    if (source >= collection.items.size() || collection.items[source].identity != request.identity) continue;
                    request.status = UI_REVEAL_PENDING;
                    request.arranged_revision = collection.revision;
                    request.origin |= UI_SCROLL_PROGRAMMATIC;
                    node.reveal_index = i;
                    reveal_column = request.column;
                    break;
                }
            }
        }
        double column_origin=area.left;
        const double hierarchy_left = area.left;
        double row_height = 0, row_step = 0;
        if (fixed_rows) {
            row_height = std::max(scaled(style.control_height),metric_line_height(dpi)+scaled(8));
            row_step = std::max(1.0,row_height+spacing);
            const auto total = static_cast<uint32_t>(virtual_list ? node.item_count() : panel.layout_children.size());
            const auto columns = node.items_columns;
            const auto rows = total / columns + (total % columns != 0) + (groups ? groups->size() : 0);
            double auto_overscan_height = 0;
            auto realize = [&](double height, bool commit) {
                const double limit = std::max(0.0, rows*row_step - spacing - height);
                double offset = node.offset;
                if (node.reveal_index < total) {
                    const double top = row_slot(node.reveal_index) * row_step;
                    offset = std::clamp(offset, top - std::max(0.0, height - row_height), top);
                }
                offset = std::clamp(offset,0.0,limit);
                if (commit) {
                    node.reveal_index = UINT32_MAX;
                    node.offset = offset;
                    node.scroll_limit = limit;
                }
                if (!virtual_list) return true;
                const auto slot = static_cast<size_t>(std::min<double>(rows,offset/row_step));
                uint32_t first = static_cast<uint32_t>(slot - headers_before(slot));
                if (first) --first;
                first *= columns;
                const auto slots = std::ceil(std::max(height,auto_overscan_height)/row_step)+3;
                const auto count = static_cast<uint32_t>(std::min<double>(total-first,slots*columns));
                // Unchanged rows were prepared by the tree pass or by this frame's Auto probe.
                if (first == node.first_realized && count == node.realized_limit && !node.items_refresh_pending &&
                    panel.layout_children.size() == panel.children.size())
                    return true;
                if (auto status = realize_list_range(node,first,count); status != UI_OK) {
                    binding_app_error(node.owner, status);
                    return false;
                }
                panel.layout_children = panel.children;
                for (auto* child : panel.layout_children) prepare_layout(*child);
                return true;
            };
            double grid_width = 0, grid_extent = 0;
            if (node.kind==UI_DATA_GRID && node.table) {
                auto& table=*node.table;
                if (table.cell_selection && node.is_enabled()) interactive.push_back(&node);
                const auto bounds=area;
                table.expanders.clear();
                area.left += std::min(scaled(18 * table.hierarchy_levels), std::max(0.0, (area.right-area.left)*0.4));
                const double body_width=std::max(0.0,area.right-area.left-scaled(14));
                const auto automatic = [](const auto& col){ return col.size.unit == grid_layout::Unit::automatic; };
                const bool has_auto = std::any_of(table.columns.begin(),table.columns.end(),automatic);
                const auto presenter = [&](ui_node& row) -> ui_node* {
                    if (row.children.empty()) return nullptr;
                    auto* cells = row.children.front();
                    if (!node.item_template) return cells;
                    return table.presenter < cells->children.size() ? cells->children[table.presenter] : nullptr;
                };
                // Widths under consideration stay private. A scroll or resize emits at most
                // one notification per changed column, never one for an intermediate estimate.
                std::vector<double> widths;
                if (has_auto) {
                    // A wide final overscan row can itself introduce a horizontal bar.
                    // Keep the same row budget on both passes to avoid a feedback loop.
                    auto_overscan_height = std::max(0.0,area.bottom-area.top-row_height);
                    widths.reserve(table.columns.size());
                    for (const auto& col : table.columns)
                        widths.push_back(col.hidden() ? 0.0 : std::max(16.0,col.width));
                }
                const auto width_at = [&](uint32_t i) { return scaled(has_auto ? widths[i] : table.columns[i].width); };
                const auto frozen_count = std::min(table.frozen_count,static_cast<uint32_t>(table.columns.size()));
                const auto body_right = frozen_count ? area.left + body_width : area.right;
                struct Span { uint32_t frozen, first, end; double divider, left; };
                const auto visible_columns = [&](double offset) {
                    Span span{0,frozen_count,frozen_count,area.left,area.left};
                    while (span.frozen < frozen_count && span.divider < body_right)
                        span.divider += width_at(span.frozen++);
                    span.left = span.divider-offset;
                    if (span.divider >= body_right) return span;
                    while (span.first < table.columns.size() && span.left+width_at(span.first) <= span.divider)
                        span.left += width_at(span.first++);
                    span.end = span.first;
                    double right = span.left;
                    while (span.end < table.columns.size() && right < body_right) right += width_at(span.end++);
                    return span;
                };
                auto resize = [&](uint32_t i, double value) {
                    auto& col = table.columns[i];
                    if (std::abs(col.width-value) < 0.001) return;
                    col.width = value;
                    notify_grid_change(node, UI_GRID_COLUMN_WIDTH_CHANGED, i);
                };
                auto propose = [&](uint32_t i, double value) {
                    value = std::clamp(value, 16.0, double(visual_layout::maximum_extent));
                    if (has_auto) widths[i] = value;
                    else resize(i,value);
                };
                double limit = node.horizontal_limit;
                auto span = has_auto ? visible_columns(node.horizontal_offset) : Span{};
                bool elastic = has_auto;
                for (unsigned pass=0; pass<2; ++pass) {
                    // Probe the current viewport, including row-template presenters, not
                    // the old rows or the initial 12-row binding window. Correct once if
                    // the resulting widths expose more columns or change the scrollbar.
                    const bool bar = limit > 0;
                    if (has_auto) {
                        prepare_grid_columns(node,span.frozen,span.first,span.end-span.first);
                        if (!realize(std::max(0.0,auto_overscan_height-(bar ? scaled(12) : 0.)),false)) return;
                    }
                    double width = 0, stars = 0;
                    for (uint32_t i = 0; i < table.columns.size(); ++i) {
                        const auto& col = table.columns[i];
                        if (col.size.unit == grid_layout::Unit::star) { stars += col.size.value; continue; }
                        if (automatic(col)) {
                            double natural = metric_width(col.header.c_str(),dpi) + scaled(16);
                            const auto slot = table.column_slot(i);
                            if (slot != UINT32_MAX) {
                                for (auto* row : panel.children) {
                                    auto* cells = presenter(*row);
                                    if (!cells || slot >= cells->children.size()) continue;
                                    natural = std::max(natural,measure_width(*cells->children[slot])+scaled(8));
                                }
                            }
                            // Retain previous logical widths outside the viewport without
                            // round-tripping through pixel sizes at fractional DPI.
                            const double keep = slot == UINT32_MAX ? widths[i] : 0;
                            propose(i,std::max(keep,std::ceil(natural*96.0/dpi)));
                        }
                        width += width_at(i);
                    }
                    if (stars > 0) {
                        elastic = true;
                        const double remaining = std::max(0.0, body_width-width)*96.0/dpi;
                        for (uint32_t i = 0; i < table.columns.size(); ++i) {
                            const auto& col = table.columns[i];
                            if (col.size.unit != grid_layout::Unit::star) continue;
                            propose(i, remaining * (col.size.value/stars));
                            width += width_at(i);
                        }
                    }
                    double frozen_width = 0;
                    for (uint32_t i = 0; i < frozen_count; ++i) frozen_width += width_at(i);
                    grid_width = std::max(0.0,body_width-frozen_width);
                    grid_extent = std::max(0.0,width-frozen_width);
                    limit = grid_width > 0 ? std::max(0.0,grid_extent-grid_width) : 0;
                    if (reveal_column != UINT32_MAX && reveal_column >= frozen_count) {
                        double left = 0;
                        for (uint32_t i = frozen_count; i < reveal_column; ++i) left += width_at(i);
                        const double room = std::max(0.0, grid_width-width_at(reveal_column));
                        node.horizontal_offset = std::clamp(node.horizontal_offset, left-room, left);
                    }
                    const auto previous = span;
                    span = visible_columns(std::clamp(node.horizontal_offset,0.0,limit));
                    if (!has_auto || (previous.frozen == span.frozen && previous.first == span.first &&
                        previous.end == span.end && bar == (limit > 0))) break;
                }
                for (uint32_t i=0; i<widths.size(); ++i) resize(i,widths[i]);
                node.horizontal_limit=limit;
                node.horizontal_offset=std::clamp(node.horizontal_offset,0.0,limit);
                if (limit) {
                    area.bottom=std::max(area.top,area.bottom-scaled(12));
                    node.horizontal_bar=Box{span.divider,area.bottom,area.right-scaled(14),bounds.bottom};
                }
                const double header_bottom=std::min(area.bottom,area.top+row_height);
                table.header=Box{area.left,area.top,body_right,header_bottom};
                table.left=area.left;
                table.divider=span.divider;
                table.scroll_left=span.left;
                column_origin=span.frozen ? area.left : span.left;
                if (!table.columns.empty()) prepare_grid_columns(node,span.frozen,span.first,span.end-span.first);
                double x=area.left;
                auto header_clip = intersect(clip, table.header);
                for (uint32_t slot=0; slot<table.visible; ++slot) {
                    if (slot == table.frozen) {
                        x = span.left;
                        header_clip.left = std::max(header_clip.left, int(std::round(span.divider)));
                    }
                    const auto i = table.logical_column(slot);
                    const auto& col=table.columns[i];
                    if (!col.width) continue;
                    double right=x+scaled(col.width);
                    Box head{x,area.top,right,header_bottom};
                    fill(commands,head,header_clip,color(node,UI_THEME_CONTROL));
                    append_text(commands,inset(head,scaled(3)),intersect(header_clip,head),color(node,UI_THEME_TEXT),dpi,col.header.c_str());
                    x=right;
                }
                area.top=header_bottom;
                if (!realize(std::max(0.0,area.bottom-area.top),true)) return;
                // Changing only generated tracks need not tear down live cell editors,
                // invoke providers again, or replace a row template.
                if (elastic) for (auto* row : panel.children) {
                    auto* cells = presenter(*row);
                    if (!cells) continue;
                    bool changed = false;
                    for (uint32_t j=0; j<cells->grid.columns.size() && j<table.visible; ++j) {
                        auto& track = cells->grid.columns[j];
                        const auto column = table.logical_column(j);
                        const double desired = table.columns[column].width;
                        if (track.value == desired) continue;
                        track.value = desired;
                        changed = true;
                    }
                    if (changed) invalidate_layout(*cells, UI_PROPERTY_AFFECTS_MEASURE);
                }
            } else if (!realize(std::max(0.0,area.bottom-area.top),true)) return;
            scrollable.push_back(&node);
            if (node.scroll_limit) {
                node.scrollbar = Box{std::max(area.left,area.right-scaled(10)),area.top,area.right,area.bottom};
                area.right = std::max(area.left,node.scrollbar.left-scaled(4));
            }
            const double width = area.right-area.left;
            record_scroll(node.table ? grid_width : width, area.bottom-area.top,
                          node.table ? grid_extent : width, std::max(0., rows*row_step-spacing));
        }
        std::vector<Box> children(panel.layout_children.size());
        Rect child_clip = clip;
        const DataGridState* frozen_grid = nullptr;
        if (fixed_rows) {
            child_clip=intersect(child_clip,area);
            if (node.table && node.table->frozen) child_clip.right = std::min(child_clip.right,node.table->header.right);
            if (groups) {
                for (auto i = headers_before(static_cast<size_t>(node.offset/row_step)); i < groups->size(); ++i) {
                    const auto& group = (*groups)[i];
                    const double top = area.top + (group.first+i)*row_step - node.offset;
                    if (top >= area.bottom) break;
                    Box header{area.left,top,area.right,top+row_height};
                    const auto background = color(node,group.level ? UI_THEME_PANEL : UI_THEME_CONTROL);
                    fill(commands,header,child_clip,background);
                    fill(commands,{area.left,header.bottom-scaled(1),area.right,header.bottom},
                         child_clip,color(node,UI_THEME_DIVIDER));
                    header.left += scaled(8.0+16.0*group.level);
                    if (header.left >= header.right) continue;
                    const auto label = utf8_text::decode(group.key) + L"  (" + std::to_wstring(group.count) + L")";
                    append_text(commands,header,intersect(child_clip,header),color(node,UI_THEME_TEXT),dpi,label.c_str());
                }
            }
            for (size_t i=0;i<children.size();++i) {
                const auto index = virtual_list ? node.first_realized+i : i;
                const double top = area.top+row_slot(index)*row_step-node.offset;
                if (node.items_columns > 1) {
                    const double width = std::max(0.0,(area.right-area.left-spacing*(node.items_columns-1))/node.items_columns);
                    const double left = area.left+(index%node.items_columns)*(width+spacing);
                    children[i] = {left,top,left+width,top+row_height};
                    continue;
                }
                if (node.table && !node.table->depths.empty()) {
                    auto& table = *node.table;
                    const auto id = panel.layout_children[i]->collection_item_id;
                    const auto source = table.source_index(static_cast<uint32_t>(index));
                    if (source < table.depths.size() && table.branches.contains(id)) {
                        const auto left = std::min(area.left-scaled(18), hierarchy_left + scaled(18*table.depths[source]));
                        const auto gutter = intersect(clip, Box{hierarchy_left,area.top,area.left,area.bottom});
                        const auto center = top + row_height/2;
                        table.expanders.emplace_back(intersect(gutter, Box{left,top,left+scaled(18),top+row_height}), id);
                        tree_chevron(commands, Box{left+scaled(3),center-scaled(6),left+scaled(15),center+scaled(6)},
                                     gutter, color(node, UI_THEME_TEXT), table.collapsed.contains(id) ? UI_EXPAND_RIGHT : UI_EXPAND_DOWN);
                    }
                }
                children[i] = {column_origin,top,area.right,top+row_height};
            }
        } else if (node.panel_callbacks) {
            auto sizes = panel_children(node,area.right-area.left);
            std::vector<ui_layout_rect> slots(children.size());
            const auto& cb = *node.panel_callbacks;
            const ui_size final_size{(area.right-area.left)*96/dpi,(area.bottom-area.top)*96/dpi};
            {
                PanelCallbackScope guard(node.owner);
                if (cb.arrange(cb.context,final_size,sizes.data(),uint32_t(sizes.size()),slots.data()) == UI_OK &&
                    std::all_of(slots.begin(),slots.end(),[](const auto& r) {
                        return std::isfinite(r.x) && std::isfinite(r.y) && std::isfinite(r.width) && std::isfinite(r.height) && r.width >= 0 && r.height >= 0;
                    })) node.panel_slots.swap(slots);
            }
            if (node.panel_slots.size() != children.size()) return;
            for (size_t i=0; i<children.size(); ++i) {
                const auto& r = node.panel_slots[i];
                children[i] = {area.left+scaled(r.x),area.top+scaled(r.y),area.left+scaled(r.x+r.width),area.top+scaled(r.y+r.height)};
            }
        } else if (node.kind == UI_SCROLL_VIEW) {
            const auto bounds = area;
            const double bar_size = scaled(10), reserve = bar_size + scaled(4);
            double desired_width = 0;
            if (node.horizontal_scroll != UI_SCROLL_DISABLED)
                for (auto* child : panel.layout_children) desired_width = std::max(desired_width, measure_width(*child));
            bool horizontal = node.horizontal_scroll == UI_SCROLL_VISIBLE;
            bool vertical = node.vertical_scroll == UI_SCROLL_VISIBLE;
            std::vector<double> heights(children.size());
            double content_width = 0, content_height = 0;
            for (int pass = 0; pass < 3; ++pass) {
                area = bounds;
                if (vertical) area.right = std::max(area.left, area.right-reserve);
                if (horizontal) area.bottom = std::max(area.top, area.bottom-reserve);
                content_width = std::max(area.right-area.left, desired_width);
                content_height = 0;
                for (size_t i = 0; i < children.size(); ++i) {
                    heights[i] = measure(*panel.layout_children[i],content_width);
                    content_height += heights[i] + (i ? spacing : 0);
                }
                bool show_x = horizontal || (node.horizontal_scroll == UI_SCROLL_AUTO && desired_width > area.right-area.left);
                bool show_y = vertical || (node.vertical_scroll == UI_SCROLL_AUTO && content_height > area.bottom-area.top);
                if (show_x == horizontal && show_y == vertical) break;
                horizontal = show_x; vertical = show_y;
            }
            node.viewport = area;
            child_clip = intersect(area, clip);
            node.horizontal_limit = std::max(0., content_width-(area.right-area.left));
            node.scroll_limit = node.vertical_scroll == UI_SCROLL_DISABLED ? 0 : std::max(0., content_height-(area.bottom-area.top));
            node.offset = std::clamp(node.offset, 0., node.scroll_limit);
            node.horizontal_offset = std::clamp(node.horizontal_offset, 0., node.horizontal_limit);
            record_scroll(area.right-area.left, area.bottom-area.top, content_width, content_height);
            if (horizontal) node.horizontal_bar = Box{area.left,std::max(bounds.top,bounds.bottom-bar_size),area.right,bounds.bottom};
            if (vertical) node.scrollbar = Box{std::max(bounds.left,bounds.right-bar_size),area.top,bounds.right,area.bottom};
            scrollable.push_back(&node);
            area.left -= node.horizontal_offset;
            area.right = area.left + content_width;
            area.top -= node.offset;
            layout::stack(area,spacing,heights,children);
        } else if (node.kind == UI_CANVAS) {
            for (size_t i = 0; i < children.size(); ++i) {
                const auto& child = *panel.layout_children[i];
                const double x = area.left + scaled(child.canvas_left);
                const double y = area.top + scaled(child.canvas_top);
                const double width = measure_width(child);
                children[i] = {x, y, x + width, y + measure(child, width)};
            }
        } else if (node.horizontal_stack()) {
            double x = area.left;
            for (size_t i=0;i<children.size();++i) {
                auto& child = *panel.layout_children[i];
                const double width = row_child_width(node,i,area.right-x);
                children[i] = {x,area.top,x+width,area.bottom};
                if (button_row(node) && !child.layout.vertical) {
                    const double spare = std::max(0.,area.bottom-area.top-measure(child,width));
                    children[i].top += spare/2;
                    children[i].bottom -= spare/2;
                }
                x += width+spacing;
            }
        } else if (node.wraps() && node.vertical()) {
            vertical_wrap(node, area.bottom - area.top, spacing, &children);
            for (auto& slot : children) {
                slot.left += area.left;
                slot.right += area.left;
                slot.top += area.top;
                slot.bottom += area.top;
            }
        } else if (node.wraps()) {
            double x = area.left, y = area.top, line_height = 0;
            for (std::size_t i = 0; i < children.size(); ++i) {
                const auto& child = *panel.layout_children[i];
                const double width = measure_width(child);
                const double height = measure(child,width);
                if (x != area.left && x + width > area.right) {
                    x = area.left;
                    y += line_height + spacing;
                    line_height = 0;
                }
                children[i] = {x, y, x + width, y + height};
                x += width + spacing;
                line_height = std::max(line_height, height);
            }
        } else if (node.kind == UI_DOCK_PANEL) {
            auto available = area;
            for (std::size_t i = 0; i < children.size(); ++i) {
                const auto& child = *panel.layout_children[i];
                auto& rect = children[i];
                rect = available;
                if (i + 1 == children.size()) {
                    break;
                }
                const double width = measure_width(child);
                const double height = std::min(available.bottom - available.top, measure(child,available.right-available.left));
                switch (child.dock) {
                case UI_DOCK_LEFT:
                    rect.right = rect.left + width;
                    available.left = std::min(available.right, rect.right + spacing);
                    break;
                case UI_DOCK_RIGHT:
                    rect.left = rect.right - width;
                    available.right = std::max(available.left, rect.left - spacing);
                    break;
                case UI_DOCK_TOP:
                    rect.bottom = rect.top + height;
                    available.top = std::min(available.bottom, rect.bottom + spacing);
                    break;
                case UI_DOCK_BOTTOM:
                    rect.top = rect.bottom - height;
                    available.bottom = std::max(available.top, rect.top - spacing);
                    break;
                }
            }
        } else if (node.kind == UI_SPLIT_VIEW && children.size() < 2) {
            if (!children.empty()) children[0] = area;
        } else if (node.kind == UI_SPLIT_VIEW) {
            const double split = area.left + std::max(0.0, area.right - area.left - spacing) *
                static_cast<int>(node.value) / 100;
            const Box divider{split, area.top, split + spacing, area.bottom};
            fill(commands, divider, clip, color(node, node.dragging ? UI_THEME_SELECTED : UI_THEME_DIVIDER));
            const double center = (divider.top + divider.bottom) / 2;
            const double inset_x = std::max(0.0, (divider.right - divider.left - scaled(2)) / 2);
            fill(commands, {divider.left + inset_x, std::max(divider.top, center - scaled(10)),
                            divider.right - inset_x, std::min(divider.bottom, center + scaled(10))},
                 clip, color(node, node.dragging ? UI_THEME_ON_PRIMARY : UI_THEME_PRIMARY));
            node.visible = intersect(divider, clip);
            if (node.is_enabled()) { interactive.push_back(&node); }
            if (!children.empty()) {
                children[0] = {area.left, area.top, split, area.bottom};
            }
            if (children.size() > 1) {
                children[1] = {split + spacing, area.top, area.right, area.bottom};
            }
        } else if (node.kind == UI_GRID) {
            // Only the generated cells presenter scrolls. Row-template overlays
            // and frozen cells retain the row origin and their complete bounds.
            auto* row = node.parent;
            if (row && row->kind == UI_GRID) row = row->parent;
            if (row && row->kind == UI_DATA_GRID_ROW && row->item_owner() && row->item_owner()->table && !row->children.empty()) {
                const auto& table = *row->item_owner()->table;
                auto* root = row->children.front();
                if (row->item_owner()->item_template)
                    root = table.presenter < root->children.size() ? root->children[table.presenter] : nullptr;
                if (root == &node && table.frozen) frozen_grid = &table;
            }
            const auto columns = grid_columns(node,area.right-area.left,spacing);
            const auto rows = grid_rows(node,columns,area.bottom-area.top,spacing);
            for (size_t i=0; i<children.size(); ++i) {
                const auto& cell = panel.layout_children[i]->grid.cell;
                const auto [left,right] = columns.range(cell.column,cell.columns);
                const auto [top,bottom] = rows.range(cell.row,cell.rows);
                const auto origin = frozen_grid && cell.column >= frozen_grid->frozen
                    ? area.left + frozen_grid->scroll_left - frozen_grid->divider : area.left;
                children[i] = {origin+left,area.top+top,origin+right,area.top+bottom};
            }
        } else if (node.kind == UI_FLEX ||
                   node.kind == UI_TOOL_BAR || node.kind == UI_MENU_BAR) {
            row_slots(node,area,spacing,children);
        } else {
            std::vector<double> heights;
            double content = 0;
            for (const auto* child : panel.layout_children) {
                heights.push_back(measure(*child,area.right-area.left));
                content += heights.back();
            }
            if (!heights.empty()) {
                content += spacing * static_cast<int>(heights.size() - 1);
            }
            if (node.kind == UI_SCROLL_VIEW || node.kind == UI_LIST_VIEW ||
                node.kind == UI_TREE_VIEW || node.kind == UI_DATA_GRID) {
                // A grid detached from its ItemsSource no longer has a horizontal
                // column viewport. Do not expose the previous source's limits.
                node.horizontal_offset = node.horizontal_limit = 0;
                node.scroll_limit = std::max(0.0,content-(area.bottom-area.top));
                node.offset = std::clamp(node.offset, 0.0, node.scroll_limit);
                scrollable.push_back(&node);
                if (node.scroll_limit && area.right > area.left && area.bottom > area.top) {
                    const double track_width = std::min(scaled(10), area.right - area.left);
                    node.scrollbar = Box{area.right - track_width, area.top, area.right, area.bottom};
                    area.right = std::max(area.left, area.right-track_width-scaled(4));
                    // A scrollbar narrows the paragraph. Recompute the same
                    // constraints that will be used to draw the content.
                    content=0;
                    for (size_t i=0;i<heights.size();++i) {
                        heights[i]=measure(*panel.layout_children[i],area.right-area.left);
                        content+=heights[i];
                    }
                    if (!heights.empty()) content+=spacing*int(heights.size()-1);
                    node.scroll_limit=std::max(0.0,content-(area.bottom-area.top));
                    node.offset=std::clamp(node.offset,0.0,node.scroll_limit);
                }
                record_scroll(area.right-area.left, area.bottom-area.top, area.right-area.left, content);
                area.top-=node.offset; area.bottom=area.top+content;
            }
            layout::stack(area, spacing, heights, children);
        }
        const auto lower_z = [](const ui_node* a,const ui_node* b) { return a->z_index < b->z_index; };
        std::vector<size_t> paint_indices;
        if (!std::is_sorted(panel.layout_children.begin(),panel.layout_children.end(),lower_z)) {
            paint_indices.resize(children.size());
            std::iota(paint_indices.begin(),paint_indices.end(),size_t{0});
            std::stable_sort(paint_indices.begin(),paint_indices.end(),[&](size_t a,size_t b) {
                return lower_z(panel.layout_children[a],panel.layout_children[b]);
            });
        }
        for (size_t step = 0; step < children.size(); ++step) {
            const size_t i = paint_indices.empty() ? step : paint_indices[step];
            if (node.kind == UI_TOOL_BAR || node.kind == UI_MENU_BAR) {
                const double height = std::min(children[i].bottom - children[i].top, measure(*panel.layout_children[i],children[i].right-children[i].left));
                children[i].top += std::max(0.0, (children[i].bottom - children[i].top - height) / 2);
                children[i].bottom = children[i].top + height;
            }
            auto cell_clip = child_clip;
            if (frozen_grid) {
                const int divider = int(std::round(frozen_grid->divider));
                if (panel.layout_children[i]->grid.cell.column < frozen_grid->frozen)
                    cell_clip.right = std::min(cell_clip.right,divider);
                else cell_clip.left = std::max(cell_clip.left,divider);
            }
            draw(*panel.layout_children[i], children[i], cell_clip);
        }
        if (!empty(node.horizontal_bar)) {
            const auto bar = node.horizontal_bar;
            const double width = bar.right - bar.left;
            const double thumb = std::clamp(width*width/(width+node.horizontal_limit),std::min(width,scaled(16)),width);
            const double left = bar.left + (node.horizontal_limit ? (width-thumb)*node.horizontal_offset/node.horizontal_limit : 0);
            node.horizontal_thumb = Box{left,bar.top,left+thumb,bar.bottom};
            paint_scroll_bar(node, bar, node.horizontal_thumb, clip, true);
        }
        if (!empty(node.scrollbar)) {
            const auto bar = node.scrollbar;
            const double height = bar.bottom - bar.top;
            const double thumb = std::clamp(static_cast<double>(height * height /
                                         (height + node.scroll_limit)),
                                         std::min(height, scaled(16)), height);
            const double top = bar.top + (node.scroll_limit ? (height - thumb) * node.offset / node.scroll_limit : 0);
            node.scrollbar_thumb = Box{double(bar.left), top, double(bar.right), top + thumb};
            paint_scroll_bar(node, bar, node.scrollbar_thumb, clip, false);
        }
    }

    void command_bar(ui_node& node, Box area, Rect clip) {
        if (shape.glass) glass(node,area,clip);
        area = inset(area,scaled(node.padding));
        const double spacing = node.spacing < 0 ? default_gap(node) : scaled(node.spacing);
        const double available = std::max(0.,area.right-area.left);
        const auto strip = command_strip(node,available,spacing);
        const bool pinned = strip.overflow && strip.used > 0;
        const double side = std::min(pinned ? available/2 : available,scaled(style.control_height));
        const double space = pinned ? available-side-std::min(spacing,(available-side)/2) : available;
        // Only Never commands can exhaust the remaining width. Clip each in
        // its own slot rather than painting over a sibling or the More target.
        const double ratio = strip.used > space ? space/strip.used : 1;
        const double spare = std::max(0.,space-strip.used);
        double x = area.left;
        bool any = false, trailing = false;
        size_t group = 0;
        for (auto* child : node.children) {
            child->in_overflow = false;
            child->visible = child->bounds = {};
        }
        for (const auto& slot : strip.slots) {
            auto& child = *slot.command;
            child.in_overflow = slot.overflow;
            if (slot.overflow) continue;
            if (any) x += ratio*spacing;
            if (slot.trailing && !trailing) { x += spare; trailing = true; }
            if (any && slot.group != group) {
                const double middle = x + ratio*scaled(4);
                fill(commands,{middle,area.top+scaled(6),middle+std::min(ratio*scaled(8),scaled(1)),area.bottom-scaled(6)},
                     clip,color(node,UI_THEME_DIVIDER));
                x += ratio*(scaled(8)+spacing);
            }
            group = slot.group;
            any = true;
            const double width = ratio*slot.width;
            const double height = std::min(area.bottom-area.top,measure(child,width));
            const double y = (area.top+area.bottom-height)/2;
            const Box slot_area{x,y,x+width,y+height};
            draw(child,slot_area,intersect(slot_area,clip));
            x += width;
        }
        node.viewport = {};
        if (!strip.overflow || empty(area)) {
            node.expanded = false;
            return;
        }
        const double height = std::min(area.bottom-area.top,scaled(style.control_height));
        const double y = (area.top+area.bottom-height)/2;
        const Rect more = Box{area.right-side,y,area.right,y+height};
        node.viewport = intersect(more,clip);
        if (empty(node.viewport) || !node.is_enabled()) node.expanded = false;
        if (empty(node.viewport)) return;
        const auto ink = color(node,node.is_enabled() ? UI_THEME_TEXT : UI_THEME_DIVIDER);
        const auto face = color(node,node.expanded || pressed == &node ? UI_THEME_SELECTED :
                                     hovered == &node ? UI_THEME_CONTROL : UI_THEME_CARD);
        const int radius = px(shape.button_radius);
        rounded(commands,more,clip,face,radius);
        drawing::rounded(commands,more,clip,
            color(node,keyboard_focus && focus == &node ? UI_THEME_FOCUS : UI_THEME_DIVIDER),
            radius,px(keyboard_focus && focus == &node ? 2 : 1));
        icon("More",more,node.viewport,ink);
        if (node.is_enabled()) interactive.push_back(&node);
        if (node.expanded) popups.push_back(&node);
    }

    void command_popup(ui_node& bar, Rect screen) {
        // The overflow surface is a viewport overlay, independent of the
        // strip's parent clip, but the commands retain their original parents.
        struct Row { ui_node* child; double top, height; bool divider; };
        std::vector<Row> rows;
        double width = scaled(144);
        bool divide = false;
        for (auto* child : bar.layout_children) {
            if (child->kind == UI_SEPARATOR && child->visibility == UI_VISIBLE) divide = !rows.empty();
            if (!child->in_overflow) continue;
            rows.push_back({child,0,0,divide});
            divide = false;
            width = std::max(width,measure_width(*child));
        }
        const double margin = scaled(6), gap = scaled(4);
        width = std::min(width+2*margin,double(screen.right-screen.left));
        if (rows.empty() || width <= 2*margin) { bar.expanded = false; return; }
        double content = 0;
        for (auto& row : rows) {
            if (content) content += row.divider ? gap*3 : gap;
            row.top = content;
            row.height = measure(*row.child,width-2*margin);
            content += row.height;
        }
        const auto anchor = bar.viewport;
        const double below = screen.bottom-anchor.bottom, above = anchor.top-screen.top;
        const bool flip = below < content+2*margin && above > below;
        // Very short hosts may lack space for even one command on either
        // side. In that case let the overlay cover the anchor and still scroll.
        const bool cover = std::max(above,below) < std::min(content,scaled(style.control_height))+2*margin;
        const double height = std::min(content+2*margin,cover ? screen.bottom-screen.top : flip ? above : below);
        if (height <= 2*margin) { bar.expanded = false; return; }
        const double left = std::clamp(anchor.right-width,double(screen.left),screen.right-width);
        const double top = cover ? std::clamp(anchor.top-height/2,double(screen.top),screen.bottom-height) :
                                   flip ? anchor.top-height : anchor.bottom;
        Box area{left,top,left+width,top+height};
        if (overlays) overlays->push_back({&bar,area});
        popup_owner = &bar;
        popup_bounds = area;
        popup_corners = resolve(bar,popup_bounds,shape.popup_radius,true);
        if (shape.glass) glass(bar,area,screen);
        else outlined(bar,area,screen,color(bar,UI_THEME_PANEL),pixels(popup_corners.radius));
        auto inner = inset(area,margin);
        const double available = inner.bottom-inner.top;
        bar.scroll_limit = std::max(0.,content-available);
        if (bar.scroll_dpi) bar.offset *= double(dpi)/bar.scroll_dpi;
        bar.scroll_dpi = dpi;
        if (bar.reveal_index < bar.children.size()) {
            for (const auto& row : rows) {
                if (row.child != bar.children[bar.reveal_index]) continue;
                bar.offset = std::min(row.top,std::max(bar.offset,row.top+row.height-available));
                break;
            }
        }
        bar.reveal_index = UINT32_MAX;
        bar.offset = std::clamp(bar.offset,0.,bar.scroll_limit);
        if (bar.scroll_limit > 0) {
            scrollable.push_back(&bar);
            const double track = std::min(scaled(8),width/8);
            bar.scrollbar = Box{inner.right-track,inner.top,inner.right,inner.bottom};
            inner.right -= track+gap;
            const double thumb = std::clamp(available*available/content,std::min(available,scaled(16)),available);
            const double y = inner.top + (available-thumb)*bar.offset/bar.scroll_limit;
            bar.scrollbar_thumb = Box{bar.scrollbar.left,y,bar.scrollbar.right,y+thumb};
            paint_scroll_bar(bar,bar.scrollbar,bar.scrollbar_thumb,screen,false);
        }
        for (const auto& row : rows) {
            const double y = inner.top + row.top-bar.offset;
            if (row.divider)
                fill(commands,{inner.left,y-1.5*gap,inner.right,y-1.5*gap+scaled(1)},inner,color(bar,UI_THEME_DIVIDER));
            if (y < inner.bottom && y+row.height > inner.top)
                draw(*row.child,{inner.left,y,inner.right,y+row.height},inner);
        }
    }

    void draw_command_tip(Rect viewport) {
        // Only consider a live target in the final input scope. An explicit
        // anchored ToolTip owns its popup; this lightweight hint never takes input.
        if (!hovered || pressed || std::find(interactive.begin(), interactive.end(), hovered) == interactive.end() ||
            hovered->tool_tip.empty() || empty(hovered->visible))
            return;
        for (const auto* popup : popups)
            if (popup->kind == UI_TOOLTIP && popup->anchor == hovered) return;
        const auto anchor = hovered->visible;
        auto format = hovered->resolved_font;
        format.alignment = UI_TEXT_ALIGN_CENTER;
        format.wrapping = UI_TEXT_NO_WRAP;
        format.trimming = UI_TEXT_TRIM_CHARACTER_ELLIPSIS;
        format.trimming_set = true;
        format.foreground_set = false;
        TextFormatScope font(format);
        const int pad = px(8), gap = px(4);
        const auto* text = hovered->tool_tip.c_str();
        const int width = std::min(viewport.right - viewport.left, px(360));
        if (width <= 2 * pad) return;
        const int w = 2 * pad + int(std::min(double(width - 2 * pad), std::ceil(metric_width(text, dpi))));
        const int h = text_line_height(dpi) + 2 * gap;
        const int left = std::clamp((anchor.left + anchor.right - w) / 2, viewport.left, viewport.right - w);
        const int top = anchor.bottom + gap + h <= viewport.bottom ? anchor.bottom + gap : anchor.top - gap - h;
        if (top < viewport.top || top + h > viewport.bottom) return;
        const Rect bounds{left, top, left + w, top + h};
        const int radius = px(shape.input_radius), stroke = px(1);
        rounded(commands, bounds, viewport, theme_rgb(style.colors[UI_THEME_DIVIDER]), radius);
        rounded(commands, inset(bounds,stroke), viewport, theme_rgb(style.colors[UI_THEME_CARD]), std::max(0,radius-stroke));
        const Rect label{bounds.left+pad, bounds.top+gap, bounds.right-pad, bounds.bottom-gap};
        append_text(commands, label, label, theme_rgb(style.colors[UI_THEME_TEXT]), dpi, text, true);
    }

    void draw_popups(Rect viewport)
    {
        for (std::size_t i = 0; i < popups.size(); ++i) {
            auto& popup = *popups[i];
            TextFormatScope font_scope(popup.resolved_font);
            decorations.flush(commands);
            if (popup.kind == UI_COMMAND_BAR) { command_popup(popup,viewport); continue; }
            const bool combo = popup.kind == UI_COMBO_BOX;
            if ((popup.anchor && empty(popup.anchor->visible)) || (combo && empty(popup.visible))) {
                continue;
            }
            Box anchor = popup.anchor ? popup.anchor->visible : popup.bounds;
            if (popup.anchor && is_button(popup.anchor->kind)) {
                // Keep room for popup content when the anchor button uses its intrinsic width.
                anchor.right = double(std::min(viewport.right, popup.anchor->bounds.right));
            }
            const bool dialog = popup.kind == UI_DIALOG;
            const double margin = dialog ? (viewport.right - viewport.left) / 8 : 0;
            const double popup_width=std::max(0.0,anchor.right-anchor.left-2*margin-scaled(style.gap));
            double content = scaled(style.gap);
            for (const auto* child : popup.item_panel().layout_children) {
                content += measure(*child,popup_width) + scaled(style.gap);
            }
            double top = dialog ? std::max(double(viewport.top), (viewport.top + viewport.bottom - content) / 2)
                : std::max(double(viewport.top), std::min(anchor.bottom, viewport.bottom - content));
            if (combo && top < anchor.bottom && anchor.top - content >= viewport.top) {
                top = anchor.top - content;
            }
            Box area{anchor.left + margin, top, anchor.right - margin,
                            std::min(double(viewport.bottom), top + content)};
            // The combo owns the overlay, but its size and alignment describe only the closed field.
            if (!combo) {
                area = arrange(popup, area);
                popup.bounds = area;
                popup.visible = intersect(area, viewport);
            }
            if (overlays) {
                overlays->push_back({&popup, dialog ? viewport : Rect(area)});
            }
            if (paint_order) { paint_order->push_back(&popup); }
            if (dialog) {
                interactive.clear();
                scrollable.clear();
                auto scrim = color(popup, UI_THEME_SCRIM);
                scrim[3] = uint8_t(std::lround(scrim[3] * popup.overlay_opacity));
                if (scrim[3]) fill(commands, viewport, viewport, scrim);
            }
            popup_owner = &popup;
            popup_bounds = area;
            popup_corners = resolve(popup, popup_bounds, shape.popup_radius, true);
            if (is_popup(popup.kind)) popup.painted_corners = popup_corners;
            if (shape.glass) {
                drawing::glass(commands, area, viewport, color(popup, UI_THEME_PANEL), color(popup, UI_THEME_DIVIDER),
                               dpi, pixels(popup_corners.radius));
            } else {
                outlined(popup, area, viewport, color(popup, UI_THEME_PANEL), pixels(popup_corners.radius));
            }
            const auto content_area = inset(area, scaled(style.gap) / 2);
            double y = content_area.top;
            for (auto* child : popup.item_panel().layout_children) {
                const double height = measure(*child,content_area.right-content_area.left);
                draw(*child, {content_area.left, y, content_area.right, y + height}, intersect(content_area, viewport));
                y += height + scaled(style.gap);
            }
        }
    }
};
}

bool is_container(ui_node_kind kind)
{
    kind = implementation_kind(kind);
    if (kind == UI_COMMAND_BAR) return true;
    return kind == UI_VIEWBOX || has_content(kind) || kind == UI_CANVAS || kind == UI_BORDER || (kind >= UI_STACK_PANEL && kind <= UI_PANEL) || is_popup(kind) ||
        kind == UI_COMBO_BOX || kind == UI_ITEMS_CONTROL || kind == UI_LIST_VIEW ||
        kind == UI_TAB_VIEW || kind == UI_TAB_ITEM || (kind >= UI_WRAP_PANEL && kind <= UI_SPLIT_VIEW) ||
        (kind >= UI_TREE_VIEW && kind <= UI_NAVIGATION_VIEW) || kind == UI_TREE_ITEM ||
        (kind >= UI_DOCK_HOST && kind <= UI_DOCK_TOOL);
}

bool is_interactive(ui_node_kind kind)
{
    return kind == UI_EXPANDER || kind == UI_BUTTON || (kind >= UI_CHECK_BOX && kind <= UI_SLIDER) ||
        kind == UI_COMBO_BOX || is_editor(kind) || is_list_item_or_row(kind) || kind == UI_TAB_ITEM ||
        (kind >= UI_TOGGLE_BUTTON && kind <= UI_SPIN_BOX) || kind == UI_TREE_ITEM ||
        kind == UI_SPLIT_VIEW || kind == UI_DOCUMENT_VIEW;
}

bool is_editor(ui_node_kind kind)
{
    return kind == UI_TEXT_BOX || kind == UI_PASSWORD_BOX;
}

bool is_popup(ui_node_kind kind)
{
    return kind == UI_POPUP || kind == UI_DIALOG || kind == UI_TOOLTIP || kind == UI_CONTEXT_MENU;
}

bool is_selector(ui_node_kind kind)
{
    return kind == UI_COMBO_BOX || kind == UI_LIST_VIEW || kind == UI_TAB_VIEW ||
        kind == UI_NAVIGATION_VIEW;
}

double measure_tree_height(ui_node& root, double available_width, GalleryStyle style, ThemeShape shape, unsigned dpi)
{
    if (std::isnan(available_width) || available_width < 0) throw std::invalid_argument("Invalid measurement width");
    std::vector<FillRectCommand> commands;
    std::vector<ui_node*> interactive, scrollable;
    Painter painter{style, shape, dpi, nullptr, false, false, nullptr, nullptr, commands, interactive, scrollable};
    painter.prepare_layout(root);
    painter.prepare_groups(root);
    return painter.measure(root, available_width);
}

void render_tree_with_pick_order(ui_node& root, layout::Rect area, GalleryStyle style, ThemeShape shape, unsigned dpi,
                 const ui_node* focus, bool keyboard_focus, bool caret_visible,
                 const ui_node* hovered, const ui_node* pressed,
                 std::vector<FillRectCommand>& commands,
                 std::vector<ui_node*>& interactive, std::vector<ui_node*>& scrollable,
                 std::vector<UiOverlay>* overlays, std::vector<ui_node*>* paint_order,drawing::CommandList* list,
                 const std::function<void(ui_node&)>& prepare_dock_content, adorners::Hits* adorner_hits)
{
    interactive.clear();
    scrollable.clear();
    if (overlays) { overlays->clear(); }
    if (paint_order) { paint_order->clear(); }
    Painter painter{style, shape, dpi, focus, keyboard_focus, caret_visible, hovered, pressed,
                    commands, interactive, scrollable};
    if (prepare_dock_content) painter.prepare_dock_content = &prepare_dock_content;
    painter.window_mode = root.window_corner_mode;
    if (adorner_hits) adorner_hits->items.clear();
    painter.decorations.hits = adorner_hits;
    painter.list = list;
    painter.overlays = overlays;
    painter.paint_order = paint_order;
    painter.prepare_layout(root);
    painter.prepare_groups(root);
    painter.draw(root, area, area);
    std::stable_partition(painter.popups.begin(), painter.popups.end(),
        [](const ui_node* node) { return node->kind != UI_DIALOG; });
    painter.decorations.flush(commands);
    painter.draw_popups(area);
    painter.decorations.flush(commands);
    painter.draw_command_tip(area);
}

void render_tree(ui_node& root, layout::Rect area, GalleryStyle style, ThemeShape shape, unsigned dpi,
                 const ui_node* focus, bool keyboard_focus, bool caret_visible,
                 const ui_node* hovered, const ui_node* pressed,
                 std::vector<FillRectCommand>& commands,
                 std::vector<ui_node*>& interactive, std::vector<ui_node*>& scrollable,
                 std::vector<UiOverlay>* overlays)
{
    render_tree_with_pick_order(root, area, style, shape, dpi, focus, keyboard_focus, caret_visible,
        hovered, pressed, commands, interactive, scrollable, overlays, nullptr);
}
