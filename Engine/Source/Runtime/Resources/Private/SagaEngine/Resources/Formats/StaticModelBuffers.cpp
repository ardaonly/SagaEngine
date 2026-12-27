// SPDX-License-Identifier: MPL-2.0

#include "SagaEngine/Resources/Formats/StaticModel.h"
#include "SagaEngine/Resources/Formats/LittleEndian.h"

#include <cmath>
#include <openssl/evp.h>
#include <utility>

namespace SagaEngine::Resources
{
namespace
{
// Decode the same bounded, tightly packed buffers the packager validates.
// Native struct padding and host byte order are never part of the file format.
bool DecodeBuffer(std::string_view text, std::size_t limit, std::vector<std::uint8_t>& bytes)
{
    if (text.empty() || text.size() % 4 || text.size() > (limit + 2) / 3 * 4)
        return false;
    const std::size_t padding = text.ends_with("==") ? 2 : text.ends_with("=") ? 1 : 0;
    const auto end = text.size() - padding;
    if (text.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/") < end)
        return false;
    // Padding must not hide non-zero low bits in the final base64 digit.
    if (padding == 2 && std::string_view{"AQgw"}.find(text[end - 1]) == std::string_view::npos)
        return false;
    if (padding == 1 && std::string_view{"AEIMQUYcgkosw048"}.find(text[end - 1]) == std::string_view::npos)
        return false;
    const auto size = text.size() / 4 * 3;
    if (size - padding > limit)
        return false;
    bytes.resize(size);
    const auto decoded = EVP_DecodeBlock(bytes.data(),
        reinterpret_cast<const unsigned char*>(text.data()), static_cast<int>(text.size()));
    if (decoded < 0 || static_cast<std::size_t>(decoded) != bytes.size())
        return false;
    bytes.resize(size - padding);
    return true;
}
} // namespace

StaticGeometryResult DecodeStaticModelGeometry(
    std::string_view verticesF32, std::string_view indicesU32, StaticModel& destination)
{
    constexpr auto stride = StaticModel::kPackedVertexBytes;
    constexpr auto word = sizeof(std::uint32_t);
    std::vector<std::uint8_t> bytes;
    if (!DecodeBuffer(verticesF32, StaticModel::kMaxVertices * stride, bytes) || bytes.size() % stride)
        return StaticGeometryResult::InvalidBuffer;

    std::vector<StaticModel::Vertex> vertices(bytes.size() / stride);
    for (std::size_t i = 0; i < vertices.size(); ++i)
    {
        auto& vertex = vertices[i];
        for (std::size_t lane = 0; lane < vertex.size(); ++lane)
        {
            vertex[lane] = ReadLeFloat(bytes.data() + i * stride + lane * word);
            if (!std::isfinite(vertex[lane]))
                return StaticGeometryResult::InvalidBuffer;
        }
    }

    if (!DecodeBuffer(indicesU32, StaticModel::kMaxIndices * word, bytes) || bytes.size() % (3 * word))
        return StaticGeometryResult::InvalidBuffer;
    std::vector<std::uint32_t> indices;
    indices.reserve(bytes.size() / word);
    for (std::size_t i = 0; i < bytes.size(); i += word)
    {
        const auto index = ReadLe32(bytes.data() + i);
        if (index >= vertices.size())
            return StaticGeometryResult::InvalidIndex;
        indices.push_back(index);
    }
    destination.vertices = std::move(vertices);
    destination.indices = std::move(indices);
    return StaticGeometryResult::Success;
}

std::vector<std::uint8_t> DecodeStaticModelAlbedo(
    std::uint64_t width, std::uint64_t height, std::string_view rgba8)
{
    if (!width || !height || width > StaticModel::kMaxAlbedoSide || height > StaticModel::kMaxAlbedoSide)
        return {};
    const auto size = static_cast<std::size_t>(width * height * 4);
    std::vector<std::uint8_t> pixels;
    if (!DecodeBuffer(rgba8, size, pixels) || pixels.size() != size)
        return {};
    return pixels;
}
} // namespace SagaEngine::Resources
