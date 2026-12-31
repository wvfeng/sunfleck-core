#include "ui_tree.h"
#include "resource_limits.h"
#include "text_format.h"
#include "utf8_text.h"

#include <array>
#include <cmath>
#include <cstring>
#include <thread>

// A node borrows the current frame's command stream. Coordinates remain local
// DIPs until a primitive is emitted. Ancestor transforms run after this pass.
struct ui_drawing_context {
    std::vector<FillRectCommand>& commands;
    layout::Box bounds;
    unsigned dpi;
    double scale;
    std::array<layout::Rect, 65> clips;
    size_t depth = 0;
    std::thread::id thread = std::this_thread::get_id();

    layout::Rect clip() const { return clips[depth]; }
    layout::Rect pixels(ui_layout_rect r) const {
        return layout::Box{bounds.left + r.x * scale, bounds.top + r.y * scale,
                           bounds.left + (r.x + r.width) * scale, bounds.top + (r.y + r.height) * scale};
    }
};

namespace {
using layout::Rect;

Rect intersect(Rect a, Rect b) {
    return {std::max(a.left,b.left), std::max(a.top,b.top), std::min(a.right,b.right), std::min(a.bottom,b.bottom)};
}

bool empty(Rect r) { return r.left >= r.right || r.top >= r.bottom; }

bool valid(ui_point point) {
    return std::abs(point.x) <= 1000000 && std::abs(point.y) <= 1000000;
}

bool valid(ui_layout_rect r) {
    return valid(ui_point{r.x,r.y}) && r.width >= 0 && r.width <= 1000000 &&
        r.height >= 0 && r.height <= 1000000;
}

bool valid_width(double width) { return width > 0 && width <= 4096; }

std::array<uint8_t,4> unpack(ui_color color) {
    const auto v = color.argb;
    return {uint8_t(v >> 16), uint8_t(v >> 8), uint8_t(v), uint8_t(v >> 24)};
}

// No exception can cross a C call. A failed operation leaves no partial spans
// even when the caller handles its error and continues drawing.
template<class Paint>
ui_result paint(ui_drawing_context* draw, Paint operation) {
    if (!draw) return UI_ERROR_INVALID_ARGUMENT;
    if (draw->thread != std::this_thread::get_id()) return UI_ERROR_WRONG_THREAD;
    const auto first = draw->commands.size();
    try {
        return operation(*draw);
    } catch (const std::bad_alloc&) {
        draw->commands.resize(first);
        return UI_ERROR_OUT_OF_MEMORY;
    } catch (...) {
        draw->commands.resize(first);
        return UI_ERROR_INVALID_ARGUMENT;
    }
}

ui_result rectangle(ui_drawing_context* draw, ui_layout_rect bounds, ui_color color, double width, double radius) {
    if (!valid(bounds) || !(radius >= 0 && radius <= 4096)) return UI_ERROR_INVALID_ARGUMENT;
    return paint(draw, [&](ui_drawing_context& dc) {
        const auto area = dc.pixels(bounds);
        const int stroke = width ? std::max(1, int(std::round(width * dc.scale))) : 0;
        if (!empty(intersect(area,dc.clip()))) {
            drawing::rounded(dc.commands, area, dc.clip(), unpack(color), int(std::round(radius * dc.scale)), stroke);
        }
        return UI_OK;
    });
}

ui_result ellipse(ui_drawing_context* draw, ui_layout_rect bounds, ui_color color, double width) {
    if (!valid(bounds)) return UI_ERROR_INVALID_ARGUMENT;
    return paint(draw, [&](ui_drawing_context& dc) {
        drawing::Brush brush;
        brush.color = color.argb;
        drawing::paint_shape(UI_ELLIPSE, nullptr, width ? nullptr : &brush, width ? &brush : nullptr,
                             width, dc.pixels(bounds), dc.clip(), dc.scale, dc.commands);
        return UI_OK;
    });
}
}

ui_result drawing::check_render_callback(ui_node* node, const ui_render_callback* callback) {
    if (!node) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status = binding_app_check(node->owner); status != UI_OK) return status;
    if (callback && callback->struct_size != sizeof(*callback)) return UI_ERROR_INVALID_ARGUMENT;
    if (callback && callback->version != 1) return UI_ERROR_VERSION_MISMATCH;
    if (callback && !callback->render) return UI_ERROR_INVALID_ARGUMENT;
    // Special containers are painted by their owner, outside the normal node pass.
    if (callback && (is_popup(node->kind) || node->kind == UI_TAB_ITEM ||
        node->kind == UI_RUN || node->kind == UI_SPAN || node->kind == UI_DOCK_SPLIT ||
        node->kind == UI_DOCK_GROUP || node->kind == UI_DATA_GRID_ROW)) return UI_ERROR_UNSUPPORTED;
    return UI_OK;
}

ui_result ui_node_set_render_callback(ui_node* node, const ui_render_callback* callback) {
    if (auto status = drawing::check_render_callback(node, callback); status != UI_OK) return status;
    try {
        std::shared_ptr<ui_render_callback> next;
        if (callback) {
            struct Registration : ui_render_callback {
                explicit Registration(const ui_render_callback& source) : ui_render_callback(source) {}
                ~Registration() {
                    // A foreign release callback must not unwind through the C ABI.
                    try { if (release) release(context); } catch (...) {}
                }
            };
            next = std::make_shared<Registration>(*callback);
        }
        node->render_callback.swap(next);
        binding_app_dirty(node->owner);
        return UI_OK;
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
}

ui_result ui_node_invalidate_visual(ui_node* node) {
    if (!node) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status = binding_app_check(node->owner); status != UI_OK) return status;
    binding_app_dirty(node->owner);
    return UI_OK;
}

ui_result drawing::render_node(const ui_node& node, const ui_render_callback& callback, Rect clip, unsigned dpi,
                               std::vector<FillRectCommand>& commands) {
    // Match toWindow/fromWindow. Rounding the origin before adding local
    // offsets would move some edges by a pixel at fractional DPI.
    const auto bounds = node.layout_cache.arranged;
    ui_drawing_context draw{commands, bounds, dpi, dpi / 96., {clip}};
    const ui_size size{(bounds.right - bounds.left) / draw.scale,
                       (bounds.bottom - bounds.top) / draw.scale};
    const auto first = commands.size();
    ui_result status;
    try {
        status = callback.render(callback.context, &draw, size, dpi);
    } catch (const std::bad_alloc&) { status = UI_ERROR_OUT_OF_MEMORY; }
      catch (...) { status = UI_ERROR_INVALID_STATE; }
    if (status == UI_OK && !draw.depth) return UI_OK;
    commands.resize(first);
    // A renderer cannot end the App or signal a successful poll timeout.
    return status == UI_OK || status == UI_TIMEOUT || status == UI_EXITED ? UI_ERROR_INVALID_STATE : status;
}

ui_result ui_drawing_fill_rectangle(ui_drawing_context* draw, ui_layout_rect bounds, ui_color color, double radius) {
    return rectangle(draw, bounds, color, 0, radius);
}

ui_result ui_drawing_draw_rectangle(ui_drawing_context* draw, ui_layout_rect bounds, ui_color color, double width, double radius) {
    if (!valid_width(width)) return UI_ERROR_INVALID_ARGUMENT;
    return rectangle(draw, bounds, color, width, radius);
}

ui_result ui_drawing_fill_ellipse(ui_drawing_context* draw, ui_layout_rect bounds, ui_color color) {
    return ellipse(draw, bounds, color, 0);
}

ui_result ui_drawing_draw_ellipse(ui_drawing_context* draw, ui_layout_rect bounds, ui_color color, double width) {
    if (!valid_width(width)) return UI_ERROR_INVALID_ARGUMENT;
    return ellipse(draw, bounds, color, width);
}

ui_result ui_drawing_draw_line(ui_drawing_context* draw, ui_point start, ui_point end, ui_color color, double width) {
    if (!valid(start) || !valid(end) || !valid_width(width)) return UI_ERROR_INVALID_ARGUMENT;
    return paint(draw, [&](ui_drawing_context& dc) {
        const double pad = width / 2 + 1 / dc.scale;
        const auto area = dc.pixels({std::min(start.x,end.x) - pad, std::min(start.y,end.y) - pad,
                                     std::abs(end.x-start.x) + 2*pad, std::abs(end.y-start.y) + 2*pad});
        const double x = (dc.bounds.left - double(area.left)) / dc.scale;
        const double y = (dc.bounds.top - double(area.top)) / dc.scale;
        drawing::Brush brush;
        brush.color = color.argb;
        drawing::paint_shape(UI_LINE, nullptr, nullptr, &brush, width, area, dc.clip(), dc.scale, dc.commands,
                             {x + start.x, y + start.y, x + end.x, y + end.y});
        return UI_OK;
    });
}

ui_result ui_drawing_draw_text(ui_drawing_context* draw, ui_layout_rect bounds, const char* utf8, ui_color color) {
    if (!valid(bounds) || !utf8 || std::strlen(utf8) > 16384) return UI_ERROR_INVALID_ARGUMENT;
    return paint(draw, [&](ui_drawing_context& dc) {
        const auto text = utf8_text::decode(utf8);
        auto r = dc.pixels(bounds);
        const auto clip = intersect(r,dc.clip());
        if (!empty(clip)) {
            auto format = active_text_format();
            format.alignment = UI_TEXT_ALIGN_CENTER;
            TextFormatScope font_scope(format);
            r.top += std::max(0,(r.bottom-r.top-text_line_height(dc.dpi))/2);
            append_text(dc.commands, r, clip, unpack(color), dc.dpi, text.c_str(), true, nullptr, false);
        }
        return UI_OK;
    });
}

ui_result ui_drawing_draw_image(ui_drawing_context* draw, ui_layout_rect bounds, const uint8_t* rgba,
                                uint32_t width, uint32_t height, size_t bytes) {
    if (!valid(bounds) || !rgba || !resource_limits::dimensions(width,height,resource_limits::image_axis) ||
        bytes != size_t(width)*height*4) return UI_ERROR_INVALID_ARGUMENT;
    return paint(draw, [&](ui_drawing_context& dc) {
        const auto area = dc.pixels(bounds);
        const auto clip = intersect(area,dc.clip());
        if (empty(clip)) return UI_OK;
        const auto first = dc.commands.size();
        for (int y = clip.top; y < clip.bottom; ++y) {
            const size_t row = uint64_t(y-area.top)*height/(area.bottom-area.top);
            for (int x = clip.left; x < clip.right; ++x) {
                const size_t col = uint64_t(x-area.left)*width/(area.right-area.left);
                const auto* p = rgba + (row*width + col)*4;
                if (!p[3]) continue;
                const std::array<uint8_t,4> pixel{p[0],p[1],p[2],p[3]};
                if (dc.commands.size() > first && dc.commands.back().right == x &&
                    dc.commands.back().top == y && dc.commands.back().color == pixel) {
                    ++dc.commands.back().right;
                } else dc.commands.push_back({x,y,x+1,y+1,pixel,true});
            }
        }
        return UI_OK;
    });
}

ui_result ui_drawing_push_clip(ui_drawing_context* draw, ui_layout_rect bounds) {
    if (!valid(bounds)) return UI_ERROR_INVALID_ARGUMENT;
    return paint(draw, [&](ui_drawing_context& dc) {
        if (dc.depth + 1 >= dc.clips.size()) return UI_ERROR_INVALID_STATE;
        dc.clips[dc.depth + 1] = intersect(dc.clip(), dc.pixels(bounds));
        ++dc.depth;
        return UI_OK;
    });
}

ui_result ui_drawing_pop_clip(ui_drawing_context* draw) {
    return paint(draw, [](ui_drawing_context& dc) {
        if (!dc.depth) return UI_ERROR_INVALID_STATE;
        --dc.depth;
        return UI_OK;
    });
}
