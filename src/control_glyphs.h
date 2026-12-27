#pragma once
#include "raster.h"
#include <algorithm>
#include <cmath>

// Shared by native controls and Dock. Coverage is computed in device pixels,
// with a single alpha per pixel even where multiple strokes meet.
namespace control_glyphs {
using Color = std::array<std::uint8_t, 4>;
using layout::Rect;
using Point = std::array<double, 2>;
using StrokePoints = std::array<Point, 3>;

template<class Coverage>
void spans(std::vector<FillRectCommand>& commands, Rect area, Rect clip, Color color, Coverage coverage)
{
    const int left = std::max(area.left, clip.left), right = std::min(area.right, clip.right);
    const int top = std::max(area.top, clip.top), bottom = std::min(area.bottom, clip.bottom);
    if (left >= right || top >= bottom) return;
    for (int y = top; y < bottom; ++y) {
        int start = left;
        unsigned previous = 0;
        for (int x = left; x <= right; ++x) {
            const unsigned covered = x < right ? coverage(x - area.left + .5, y - area.top + .5) : 0;
            if (covered == previous) continue;
            if (previous) {
                auto pixel = color;
                pixel[3] = static_cast<std::uint8_t>((color[3] * previous + 8) / 16);
                commands.push_back({start, y, x, y + 1, pixel});
            }
            previous = covered;
            start = x;
        }
    }
}

struct Stroke {
    double ax, ay, dx, dy, inverse;

    Stroke(Point a, Point b, double side)
        : ax(a[0] * side), ay(a[1] * side), dx(b[0] * side - ax), dy(b[1] * side - ay),
          inverse(dx || dy ? 1.0 / (dx * dx + dy * dy) : 0) {}

    double distance_squared(double x, double y) const {
        x -= ax;
        y -= ay;
        const double t = std::clamp((x * dx + y * dy) * inverse, 0., 1.);
        x -= t * dx;
        y -= t * dy;
        return x * x + y * y;
    }
};

inline void strokes(std::vector<FillRectCommand>& commands, Rect area, Rect clip, Color color,
                    const Stroke& first, const Stroke& second, double radius)
{
    const auto distance_squared = [&](double x, double y) {
        return std::min(first.distance_squared(x, y), second.distance_squared(x, y));
    };
    spans(commands, area, clip, color, [&](double x, double y) {
        const double d = distance_squared(x, y);
        // Only pixels crossing an outline need the 4 x 4 samples.
        if (radius > .71 && d < (radius - .71) * (radius - .71)) return 16u;
        if (d > (radius + .71) * (radius + .71)) return 0u;
        unsigned covered = 0;
        for (int i = 0; i < 16; ++i) {
            covered += distance_squared(x + (i % 4 - 1.5) / 4, y + (i / 4 - 1.5) / 4) <= radius * radius;
        }
        return covered;
    });
}

inline void polyline(std::vector<FillRectCommand>& commands, Rect area, Rect clip, Color color,
                     const StrokePoints& points, double relative_radius)
{
    const double side = area.right - area.left;
    strokes(commands, area, clip, color, {points[0], points[1], side},
            {points[1], points[2], side}, side * relative_radius);
}

inline void check(std::vector<FillRectCommand>& commands, Rect area, Rect clip, Color color, bool mixed = false)
{
    constexpr StrokePoints tick{{{.225, .505}, {.415, .695}, {.785, .325}}};
    constexpr StrokePoints dash{{{.225, .5}, {.5, .5}, {.775, .5}}};
    polyline(commands, area, clip, color, mixed ? dash : tick, 1. / 17);
}

inline void cross(std::vector<FillRectCommand>& commands, Rect area, Rect clip, Color color)
{
    const double side = area.right - area.left;
    strokes(commands, area, clip, color, {{.15,.15}, {.85,.85}, side},
            {{.15,.85}, {.85,.15}, side}, side * .095);
}

inline void triangle(std::vector<FillRectCommand>& commands, Rect area, Rect clip, Color color)
{
    const double half = (area.right - area.left) / 2.;
    spans(commands, area, clip, color, [&](double x, double y) {
        unsigned covered = 0;
        for (int i = 0; i < 16; ++i) {
            const double dx = x - half + (i % 4 - 1.5) / 4;
            covered += std::abs(dx) + y + (i / 4 - 1.5) / 4 <= half;
        }
        return covered;
    });
}
}
