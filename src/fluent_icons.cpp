#include "fluent_icons.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <span>

namespace fluent_icons {
namespace {
struct Point { std::int16_t x, y; };
struct Icon {
    std::span<const Point> compact, normal;
};
#include "../tools/development/fluent-icons/icons.inc"
static_assert(std::size(icons) == std::size(identifiers));

std::size_t find_icon(std::string_view name) noexcept
{
    const auto first = std::begin(identifiers), last = std::end(identifiers);
    const auto it = std::lower_bound(first, last, name);
    return it != last && *it == name ? std::size_t(it - first) : std::size(icons);
}

// SVG nonzero winding. Sample eight scanlines per pixel and integrate the
// horizontal coverage of each filled interval, including partially covered ends.
std::vector<std::uint8_t> rasterize(std::span<const Point> points, unsigned dip, unsigned side)
{
    constexpr unsigned samples = 8;
    const unsigned units = 1024 * dip;
    const double scale = double(side) / units;
    std::vector<std::uint8_t> mask(side * side);
    std::vector<double> coverage(side);

    // Bucket edges by their first sample instead of scanning the entire
    // outline for every sample. One-based indices leave zero as the list end.
    const unsigned lines = side * samples;
    std::array<unsigned, Cache::max_side * samples> heads;
    std::fill_n(heads.begin(), lines, 0u);
    const auto first_line = [&](unsigned y) {
        // ceil(y * lines / units - 0.5) for samples at line + 0.5.
        // Ties must include an edge's lower y and exclude its upper y.
        return (y * lines + units / 2 - 1) / units;
    };
    struct Edge { Point a, b; unsigned end, next; };
    std::vector<Edge> edges;
    edges.reserve(points.size());
    for (std::size_t n = 1; n < points.size(); ++n) {
        const auto a = points[n - 1], b = points[n];
        if (a.x < 0 || b.x < 0 || a.y == b.y) continue;
        const auto start = first_line(std::min(a.y, b.y));
        const auto end = first_line(std::max(a.y, b.y));
        if (start == end) continue;
        edges.push_back({a, b, end, heads[start]});
        heads[start] = unsigned(edges.size());
    }

    struct Crossing { double x; int winding; };
    std::vector<Crossing> crossings;
    for (unsigned y = 0; y < side; ++y) {
        std::fill(coverage.begin(), coverage.end(), 0.);
        for (unsigned i = 0; i < samples; ++i) {
            const double row = (y + (i + .5) / samples) / scale;
            crossings.clear();
            const auto line = y * samples + i;
            for (auto id = heads[line]; id;) {
                auto& edge = edges[id - 1];
                const auto a = edge.a, b = edge.b;
                const double x = a.x + (row - a.y) * (b.x - a.x) / (b.y - a.y);
                crossings.push_back({x * scale, a.y < b.y ? 1 : -1});
                const auto next = edge.next;
                if (line + 1 < edge.end) {
                    edge.next = heads[line + 1];
                    heads[line + 1] = id;
                }
                id = next;
            }
            std::sort(crossings.begin(), crossings.end(), [](auto a, auto b) { return a.x < b.x; });
            int winding = 0;
            double start = 0;
            for (const auto [end, direction] : crossings) {
                if (winding) {
                    for (unsigned x = unsigned(start); x < side && x < end; ++x) {
                        coverage[x] += std::min(end, x + 1.) - std::max(start, double(x));
                    }
                }
                start = end;
                winding += direction;
            }
        }
        for (unsigned x = 0; x < side; ++x) {
            mask[y * side + x] = std::uint8_t(std::lround(coverage[x] * 255 / samples));
        }
    }
    return mask;
}
}

std::span<const std::string_view> names() noexcept
{
    return identifiers;
}

bool contains(std::string_view name) noexcept
{
    return find_icon(name) < std::size(icons);
}

Cache& current_cache()
{
    static thread_local Cache cache;
    return cache;
}

std::span<const std::uint8_t> Cache::mask(std::string_view name, unsigned dip, unsigned side)
{
    if ((dip != 16 && dip != 20) || !side || side > max_side) return {};
    const auto index = find_icon(name);
    if (index == std::size(icons)) return {};
    for (const auto& item : entries) {
        if (item.index == index && item.dip == dip && item.side == side) return item.alpha;
    }
    const auto& icon = icons[index];
    const auto slot = misses % capacity;
    Entry item{index, dip, side, rasterize(dip == 16 ? icon.compact : icon.normal, dip, side)};
    if (entries.size() < capacity) entries.push_back(std::move(item));
    else entries[slot] = std::move(item);
    ++misses;
    return entries[slot].alpha;
}
}
