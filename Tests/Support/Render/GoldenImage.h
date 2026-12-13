// SPDX-License-Identifier: MPL-2.0
//
// Reference images for rendering tests. A test renders a fixed scene, halves
// it (averaging 2x2 blocks smooths over tiny rasterizer differences) and
// compares it with Tests/GPU/Golden/<name>.png.
//
// The PNGs are written uncompressed by WritePng below, and ReadPng only reads
// that form, so a golden image must never be re-saved in an image editor.
// When no golden exists yet, or the picture changed on purpose, the test
// writes the new picture to SAGA_GOLDEN_OUT (default: <build>/golden-images)
// for a person to look at and commit.

#pragma once

#include "SagaEngine/Render/Backend/IRenderBackend.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

namespace SagaTests::Render
{

struct RgbImage
{
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::vector<std::uint8_t> rgb; ///< width * height * 3 bytes, top row first.
};

/// Averages each 2x2 block of an RGBA8 capture into one RGB pixel.
[[nodiscard]] inline RgbImage HalveCapture(const ::SagaEngine::Render::Backend::RenderFrameCapture& capture)
{
    RgbImage image{capture.width / 2u, capture.height / 2u, {}};
    image.rgb.resize(std::size_t(image.width) * image.height * 3u);
    for (std::uint32_t y = 0; y < image.height; ++y)
        for (std::uint32_t x = 0; x < image.width; ++x)
            for (std::uint32_t c = 0; c < 3u; ++c)
            {
                unsigned sum = 0;
                for (std::uint32_t dy = 0; dy < 2u; ++dy)
                    for (std::uint32_t dx = 0; dx < 2u; ++dx)
                        sum += capture.pixels[std::size_t(2u * y + dy) * capture.rowPitch +
                                              std::size_t(2u * x + dx) * 4u + c];
                image.rgb[(std::size_t(y) * image.width + x) * 3u + c] = std::uint8_t((sum + 2u) / 4u);
            }
    return image;
}

namespace Detail
{
inline std::uint32_t Crc32(const std::uint8_t* data, std::size_t size, std::uint32_t crc = 0xFFFFFFFFu)
{
    for (std::size_t i = 0; i < size; ++i)
    {
        crc ^= data[i];
        for (int bit = 0; bit < 8; ++bit) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }
    return crc;
}

inline void PutU32(std::vector<std::uint8_t>& out, std::uint32_t value)
{
    for (int shift = 24; shift >= 0; shift -= 8) out.push_back(std::uint8_t(value >> shift));
}

inline std::uint32_t GetU32(const std::uint8_t* p)
{
    return (std::uint32_t(p[0]) << 24) | (std::uint32_t(p[1]) << 16) | (std::uint32_t(p[2]) << 8) | p[3];
}

inline void PutChunk(std::vector<std::uint8_t>& out, const char* type, const std::vector<std::uint8_t>& data)
{
    PutU32(out, std::uint32_t(data.size()));
    const auto start = out.size();
    out.insert(out.end(), type, type + 4);
    out.insert(out.end(), data.begin(), data.end());
    PutU32(out, Crc32(out.data() + start, out.size() - start) ^ 0xFFFFFFFFu);
}
} // namespace Detail

/// Writes an 8-bit RGB PNG with stored (uncompressed) deflate blocks.
inline bool WritePng(const std::filesystem::path& path, const RgbImage& image)
{
    using namespace Detail;
    std::vector<std::uint8_t> raw;
    for (std::uint32_t y = 0; y < image.height; ++y)
    {
        raw.push_back(0); // filter: none
        const auto row = image.rgb.begin() + std::ptrdiff_t(std::size_t(y) * image.width * 3u);
        raw.insert(raw.end(), row, row + std::ptrdiff_t(image.width * 3u));
    }
    std::vector<std::uint8_t> zlib{0x78, 0x01};
    for (std::size_t offset = 0; offset < raw.size() || offset == 0; offset += 65535)
    {
        const auto length = std::uint16_t(std::min<std::size_t>(65535, raw.size() - offset));
        const bool last = offset + length >= raw.size();
        zlib.push_back(last ? 1 : 0);
        zlib.push_back(std::uint8_t(length));
        zlib.push_back(std::uint8_t(length >> 8));
        zlib.push_back(std::uint8_t(~length));
        zlib.push_back(std::uint8_t(~length >> 8));
        zlib.insert(zlib.end(), raw.begin() + std::ptrdiff_t(offset),
                    raw.begin() + std::ptrdiff_t(offset + length));
        if (last) break;
    }
    std::uint32_t a = 1, b = 0;
    for (const auto byte : raw) { a = (a + byte) % 65521u; b = (b + a) % 65521u; }
    PutU32(zlib, (b << 16) | a);

    std::vector<std::uint8_t> png{0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
    std::vector<std::uint8_t> header;
    PutU32(header, image.width);
    PutU32(header, image.height);
    header.insert(header.end(), {8, 2, 0, 0, 0}); // 8-bit, RGB, deflate, filter 0, no interlace
    PutChunk(png, "IHDR", header);
    PutChunk(png, "IDAT", zlib);
    PutChunk(png, "IEND", {});

    std::error_code error;
    if (path.has_parent_path()) std::filesystem::create_directories(path.parent_path(), error);
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    file.write(reinterpret_cast<const char*>(png.data()), std::streamsize(png.size()));
    return bool(file);
}

/// Reads a PNG written by WritePng. Returns nothing for any other PNG.
[[nodiscard]] inline std::optional<RgbImage> ReadPng(const std::filesystem::path& path)
{
    using namespace Detail;
    std::ifstream file(path, std::ios::binary);
    const std::vector<std::uint8_t> bytes{std::istreambuf_iterator<char>(file), {}};
    if (bytes.size() < 8 + 25) return std::nullopt;
    RgbImage image;
    std::vector<std::uint8_t> zlib;
    for (std::size_t at = 8; at + 12 <= bytes.size();)
    {
        const auto length = GetU32(&bytes[at]);
        if (at + 12 + length > bytes.size()) return std::nullopt;
        const std::string type(bytes.begin() + std::ptrdiff_t(at + 4), bytes.begin() + std::ptrdiff_t(at + 8));
        const auto* data = &bytes[at + 8];
        if (type == "IHDR")
        {
            image.width = GetU32(data);
            image.height = GetU32(data + 4);
            if (data[8] != 8 || data[9] != 2 || data[12] != 0) return std::nullopt;
        }
        else if (type == "IDAT") zlib.insert(zlib.end(), data, data + length);
        at += 12 + length;
    }
    std::vector<std::uint8_t> raw;
    for (std::size_t at = 2; at + 5 <= zlib.size();)
    {
        const bool last = zlib[at] & 1;
        if ((zlib[at] >> 1) != 0) return std::nullopt; // compressed block: not ours
        const std::size_t length = zlib[at + 1] | (std::size_t(zlib[at + 2]) << 8);
        at += 5;
        if (at + length > zlib.size()) return std::nullopt;
        raw.insert(raw.end(), zlib.begin() + std::ptrdiff_t(at), zlib.begin() + std::ptrdiff_t(at + length));
        at += length;
        if (last) break;
    }
    const auto stride = std::size_t(image.width) * 3u;
    if (raw.size() != (stride + 1u) * image.height) return std::nullopt;
    image.rgb.reserve(stride * image.height);
    for (std::uint32_t y = 0; y < image.height; ++y)
    {
        if (raw[y * (stride + 1u)] != 0) return std::nullopt;
        const auto row = raw.begin() + std::ptrdiff_t(y * (stride + 1u) + 1u);
        image.rgb.insert(image.rgb.end(), row, row + std::ptrdiff_t(stride));
    }
    return image;
}

struct ImageDifference
{
    std::size_t differingPixels = 0; ///< Pixels where a channel moved more than the tolerance.
    int largestChannelChange = 0;
    RgbImage diff;                  ///< White where pixels differ, a dim copy elsewhere.
};

[[nodiscard]] inline ImageDifference CompareImages(const RgbImage& expected, const RgbImage& actual,
                                                   int tolerance)
{
    ImageDifference result;
    result.diff = actual;
    for (std::size_t pixel = 0; pixel < std::size_t(actual.width) * actual.height; ++pixel)
    {
        int largest = 0;
        for (int c = 0; c < 3; ++c)
            largest = std::max(largest, std::abs(int(expected.rgb[pixel * 3 + c]) - int(actual.rgb[pixel * 3 + c])));
        result.largestChannelChange = std::max(result.largestChannelChange, largest);
        const bool differs = largest > tolerance;
        result.differingPixels += differs ? 1u : 0u;
        for (int c = 0; c < 3; ++c)
            result.diff.rgb[pixel * 3 + c] = differs ? 255 : std::uint8_t(actual.rgb[pixel * 3 + c] / 4);
    }
    return result;
}

} // namespace SagaTests::Render
