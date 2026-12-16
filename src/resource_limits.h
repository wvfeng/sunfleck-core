#pragma once

#include <cstdint>

namespace resource_limits {
inline constexpr uint32_t surface_axis = 8192;
inline constexpr uint32_t image_axis = 16384;
inline constexpr uint32_t pixels = 16777216;
inline constexpr uint32_t expanded_items = 16384;
inline constexpr uint32_t attributes = 256;
inline constexpr uint32_t path_bytes = 1024;
inline constexpr uint32_t mib = 1024 * 1024;
inline constexpr uint32_t document_bytes = 16 * mib;
inline constexpr uint32_t compiled_bytes = 9 * mib;

inline constexpr bool dimensions(uint32_t width, uint32_t height, uint32_t axis = surface_axis) {
    return width && height && width <= axis && height <= axis && uint64_t(width) * height <= pixels;
}
}
