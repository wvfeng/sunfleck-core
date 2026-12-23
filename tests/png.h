#pragma once
#include <array>
#include <cstdint>
#include <fstream>
#include <span>
#include <vector>

namespace test_png {
using Bytes = std::vector<std::uint8_t>;

inline void append_be(Bytes& bytes, std::uint32_t value)
{
    for (int shift = 24; shift >= 0; shift -= 8) {
        bytes.push_back(static_cast<std::uint8_t>(value >> shift));
    }
}

inline void write_chunk(std::ofstream& output, std::array<std::uint8_t, 4> type,
                 std::span<const std::uint8_t> data)
{
    Bytes header;
    header.reserve(8);
    append_be(header, static_cast<std::uint32_t>(data.size()));
    header.insert(header.end(), type.begin(), type.end());
    std::uint32_t crc = 0xffffffffu;
    const auto update = [&crc](std::span<const std::uint8_t> bytes) {
        for (auto byte : bytes) {
            crc ^= byte;
            for (int bit = 0; bit < 8; ++bit) {
                crc = (crc >> 1) ^ ((crc & 1) ? 0xedb88320u : 0u);
            }
        }
    };
    update(type);
    update(data);
    Bytes checksum;
    append_be(checksum, ~crc);
    output.write(reinterpret_cast<const char*>(header.data()), header.size());
    if (!data.empty()) {
        output.write(reinterpret_cast<const char*>(data.data()), data.size());
    }
    output.write(reinterpret_cast<const char*>(checksum.data()), checksum.size());
}

inline bool save_png(const char* path, const std::uint8_t* rgba, std::uint32_t width,
              std::uint32_t height)
{
    Bytes scanlines;
    const auto stride = static_cast<std::size_t>(width) * 4;
    for (std::uint32_t y = 0; y < height; ++y) {
        const auto* row = rgba + y * stride;
        scanlines.push_back(0); // PNG filter: None
        scanlines.insert(scanlines.end(), row, row + stride);
    }

    // zlib stream with stored DEFLATE blocks and an Adler-32 trailer.
    Bytes stream{0x78, 0x01};
    for (std::size_t offset = 0; offset < scanlines.size();) {
        const auto remaining = scanlines.size() - offset;
        const auto length = static_cast<std::uint16_t>(remaining > 65535 ? 65535 : remaining);
        const auto inverse = static_cast<std::uint16_t>(~length);
        stream.insert(stream.end(), {static_cast<std::uint8_t>(length == remaining),
            static_cast<std::uint8_t>(length), static_cast<std::uint8_t>(length >> 8),
            static_cast<std::uint8_t>(inverse), static_cast<std::uint8_t>(inverse >> 8)});
        stream.insert(stream.end(), scanlines.begin() + offset, scanlines.begin() + offset + length);
        offset += length;
    }
    std::uint32_t a = 1, b = 0;
    for (auto byte : scanlines) {
        a = (a + byte) % 65521;
        b = (b + a) % 65521;
    }
    append_be(stream, (b << 16) | a);

    std::ofstream output(path, std::ios::binary);
    constexpr unsigned char signature[] = {137, 80, 78, 71, 13, 10, 26, 10};
    output.write(reinterpret_cast<const char*>(signature), sizeof(signature));
    Bytes header;
    append_be(header, width);
    append_be(header, height);
    header.insert(header.end(), {8, 6, 0, 0, 0});
    write_chunk(output, {'I', 'H', 'D', 'R'}, header);
    write_chunk(output, {'I', 'D', 'A', 'T'}, stream);
    write_chunk(output, {'I', 'E', 'N', 'D'}, {});
    output.close();
    return static_cast<bool>(output);
}
}
