#pragma once
#include <array>
#include <cstdint>
#include <span>
#include <vector>
#include "affine.h"

struct FillRectCommand {
    int left, top, right, bottom;
    std::array<std::uint8_t, 4> color;
    bool software_layer = false;
};

enum class PixelOrder { Rgba, Bgra };

// Composite over an existing width * height RGBA/BGRA buffer without clearing it.
void rasterize_over(std::uint8_t* pixels, int width, int height,
                    std::span<const FillRectCommand> commands, PixelOrder order = PixelOrder::Rgba);

void rasterize(std::vector<std::uint8_t>& pixels, int width, int height,
               std::span<const FillRectCommand> commands, PixelOrder order = PixelOrder::Rgba);

// A window surface owns whole pixels, so an opaque background can initialize
// a newly allocated frame in one pass. The host always reads RGBA/BGRA bytes.
class FramePixels {
    std::vector<std::uint32_t> storage;
public:
    void clear() { storage.clear(); }
    bool empty() const { return storage.empty(); }
    std::size_t size() const { return storage.size() * 4; }
    std::uint8_t* data() { return reinterpret_cast<std::uint8_t*>(storage.data()); }
    const std::uint8_t* data() const { return reinterpret_cast<const std::uint8_t*>(storage.data()); }
    void render(int width, int height, std::span<const FillRectCommand> commands, PixelOrder order = PixelOrder::Rgba);
};

namespace drawing {
void transform(std::vector<FillRectCommand>& commands, size_t first, const ui_matrix& matrix, layout::Rect clip);
void composite_opacity(std::vector<FillRectCommand>& commands, size_t first, double opacity);
// Shared coverage geometry: CPU and GPU consume the same antialiased spans.
void rounded(std::vector<FillRectCommand>& commands, layout::Rect area, layout::Rect clip,
             std::array<std::uint8_t, 4> color, int radius, int stroke = 0, bool square_bottom = false);
// Clip a complete surface once, so overlapping children share one antialiased edge.
void clip_rounded(std::vector<FillRectCommand>& commands, size_t first, layout::Rect area, int radius);
void glass(std::vector<FillRectCommand>& commands, layout::Rect area, layout::Rect clip,
           std::array<std::uint8_t, 4> tint, std::array<std::uint8_t, 4> edge,
           unsigned dpi, std::array<int, 4> radius);
inline void glass(std::vector<FillRectCommand>& commands, layout::Rect area, layout::Rect clip,
                  std::array<std::uint8_t, 4> tint, std::array<std::uint8_t, 4> edge, unsigned dpi, int radius) {
    glass(commands, area, clip, tint, edge, dpi, {radius, radius, radius, radius});
}
void rounded(std::vector<FillRectCommand>& commands, layout::Rect area, layout::Rect clip,
             std::array<std::uint8_t, 4> color, const std::array<int, 4>& radii, int stroke = 0);
}
