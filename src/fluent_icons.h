#pragma once
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace fluent_icons {
// Lookup and schema generation only touch read-only metadata.
std::span<const std::string_view> names() noexcept;
bool contains(std::string_view name) noexcept;

// Called only when painting a visible glyph. The returned coverage is valid
// until the next lookup on this thread. Tint is applied at paint time.
class Cache {
public:
    static constexpr std::size_t capacity = 128;
    static constexpr unsigned max_side = 160;
    std::span<const std::uint8_t> mask(std::string_view name, unsigned dip, unsigned side);
    std::size_t rasterizations() const { return misses; }

private:
    struct Entry {
        std::size_t index;
        unsigned dip, side;
        std::vector<std::uint8_t> alpha;
    };
    std::vector<Entry> entries;
    std::size_t misses = 0;
};
Cache& current_cache();
}
