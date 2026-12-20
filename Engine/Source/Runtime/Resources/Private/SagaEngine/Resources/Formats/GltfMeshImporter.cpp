// SPDX-License-Identifier: MPL-2.0
/// @file GltfMeshImporter.cpp
/// @brief glTF/GLB mesh importer producing `MeshAsset`.

#include "SagaEngine/Resources/Formats/GltfMeshImporter.h"

#include "SagaEngine/Core/Log/Log.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <stdexcept>
#include <nlohmann/json.hpp>
#include <cstdio>
#include <cstring>

namespace SagaEngine::Resources {

namespace {

constexpr const char* kLogTag = "Resources";

// ─── GLB constants ─────────────────────────────────────────────────────────

inline constexpr std::uint32_t kGlbMagic = 0x46546C67u; // "glTF"
inline constexpr std::uint32_t kGlbJsonChunkType = 0x4E4F534Au; // "JSON"
inline constexpr std::uint32_t kGlbBinChunkType  = 0x004E4942u; // "BIN\0"

// ─── glTF JSON helpers ─────────────────────────────────────────────────────

/// Minimal JSON value type we care about.
using Json = nlohmann::json;

std::uint32_t Unsigned(const Json& v)
{
    if (!v.is_number_unsigned() || v.get<std::uint64_t>() > UINT32_MAX)
        throw std::runtime_error("invalid unsigned integer");
    return v.get<std::uint32_t>();
}

std::uint32_t Field(const Json& obj, const char* key, std::uint32_t fallback = 0)
{
    return obj.contains(key) ? Unsigned(obj.at(key)) : fallback;
}

struct Accessor
{
    const std::uint8_t* data;
    std::uint32_t count;
    std::size_t stride;
    std::size_t width;
};

Accessor ResolveAccessor(const Json& root, const std::vector<std::uint8_t>& bytes,
                         const Json& id, const char* type, std::size_t components,
                         std::size_t limit)
{
    const auto& a = root.at("accessors").at(Unsigned(id));
    const auto& view = root.at("bufferViews").at(Unsigned(a.at("bufferView")));
    const auto& buffer = root.at("buffers").at(0);
    const auto count = Unsigned(a.at("count"));
    const auto component = Unsigned(a.at("componentType"));
    const bool indices = components == 1;
    if (!count || count > limit || a.at("type") != type || a.contains("sparse") ||
        a.value("normalized", false) || Unsigned(view.at("buffer")) != 0 || buffer.contains("uri"))
        throw std::runtime_error("unsupported accessor layout");
    if (indices ? (component != 5121 && component != 5123 && component != 5125) : component != 5126)
        throw std::runtime_error("unsupported component type");

    const std::size_t width = component == 5121 ? 1 : component == 5123 ? 2 : 4;
    const auto element = width * components;
    const std::size_t offset = Field(view, "byteOffset");
    const std::size_t local = Field(a, "byteOffset");
    const std::size_t span = Unsigned(view.at("byteLength"));
    const std::size_t length = Unsigned(buffer.at("byteLength"));
    const std::size_t stride = Field(view, "byteStride", static_cast<std::uint32_t>(element));
    if (length > bytes.size() || offset > length || span > length - offset ||
        local > span || element > span - local || stride < element || stride > 252 ||
        (view.contains("byteStride") && (indices || stride % 4)) ||
        offset % width || local % width || count - 1 > (span - local - element) / stride)
        throw std::runtime_error("accessor exceeds its buffer view or is misaligned");
    return {bytes.data() + offset + local, count, stride, width};
}

} // namespace

// ─── GLB Header ────────────────────────────────────────────────────────────

bool GltfMeshImporter::ParseGlbHeader(const std::vector<std::uint8_t>& bytes,
                                      std::uint32_t& outVersion,
                                      std::uint32_t& outTotalLength)
{
    if (bytes.size() < 12)
        return false;

    // Read magic.
    std::uint32_t magic = 0;
    std::memcpy(&magic, bytes.data(), 4);
    if (magic != kGlbMagic)
        return false;

    // Read version.
    std::memcpy(&outVersion, bytes.data() + 4, 4);

    // Read total length.
    std::memcpy(&outTotalLength, bytes.data() + 8, 4);

    if (outVersion != 2 || outTotalLength != bytes.size())
        return false;

    return true;
}

// ─── Extract GLB Chunks ────────────────────────────────────────────────────

bool GltfMeshImporter::ExtractGlbChunks(const std::vector<std::uint8_t>& bytes,
                                        std::vector<std::uint8_t>& outJson,
                                        std::vector<std::uint8_t>& outBin)
{
    std::uint32_t version = 0, totalLength = 0;
    if (!ParseGlbHeader(bytes, version, totalLength))
        return false;

    // Parse chunks starting after the 12-byte header.
    std::size_t offset = 12;

    while (offset + 8 <= totalLength)
    {
        std::uint32_t chunkLength = 0;
        std::uint32_t chunkType   = 0;
        std::memcpy(&chunkLength, bytes.data() + offset, 4);
        std::memcpy(&chunkType,   bytes.data() + offset + 4, 4);
        offset += 8;

        if (chunkLength % 4 || chunkLength > totalLength - offset ||
            (outJson.empty() && chunkType != kGlbJsonChunkType))
            return false;

        if (chunkType == kGlbJsonChunkType)
        {
            if (!outJson.empty()) return false;
            outJson.assign(bytes.begin() + static_cast<std::ptrdiff_t>(offset),
                           bytes.begin() + static_cast<std::ptrdiff_t>(offset + chunkLength));
            // Null-terminate for safe string parsing.
            outJson.push_back('\0');
        }
        else if (chunkType == kGlbBinChunkType)
        {
            if (!outBin.empty()) return false;
            outBin.assign(bytes.begin() + static_cast<std::ptrdiff_t>(offset),
                          bytes.begin() + static_cast<std::ptrdiff_t>(offset + chunkLength));
        }

        offset += chunkLength;
    }

    return offset == totalLength && !outJson.empty();
}

// ─── Parse glTF JSON ───────────────────────────────────────────────────────

GltfImportResult GltfMeshImporter::ParseGltfJson(
    const std::string&               jsonText,
    const std::vector<std::uint8_t>& binData,
    const std::string&               sourcePath,
    std::uint64_t                    meshId)
{
    GltfImportResult result;
    try
    {
        if (jsonText.find('\0') != std::string::npos) throw std::runtime_error("embedded NUL");
        const auto root = Json::parse(jsonText);
        const auto& primitive = root.at("meshes").at(0).at("primitives").at(0);
        if (Field(primitive, "mode", 4) != 4) throw std::runtime_error("expected triangles");
        const auto& attributes = primitive.at("attributes");
        const auto positions = ResolveAccessor(root, binData, attributes.at("POSITION"),
                                               "VEC3", 3, Render::kMaxMeshVerticesPerLod);
        const auto vertexCount = positions.count;
        auto attribute = [&](const char* name, const char* format, unsigned components) {
            if (!attributes.contains(name)) return Accessor{};
            auto a = ResolveAccessor(root, binData, attributes.at(name), format, components,
                                     Render::kMaxMeshVerticesPerLod);
            if (a.count != vertexCount) throw std::runtime_error("attribute counts differ");
            return a;
        };
        const auto normals = attribute("NORMAL", "VEC3", 3);
        const auto tangents = attribute("TANGENT", "VEC4", 4);
        const auto uv = attribute("TEXCOORD_0", "VEC2", 2);
        auto& asset = result.mesh;
        asset.meshId = meshId;
        asset.debugName = asset.sourcePath = sourcePath;
        asset.lodCount = 1;
        asset.hasTangents = tangents.data != nullptr;
        asset.isStatic = asset.castsShadows = true;
        auto& lod = asset.lods[0];
    lod.screenDistanceThreshold = 0.0f;
    lod.vertexCountHint = vertexCount;
    lod.vertices.resize(vertexCount);

        Render::MeshVec3 boundsMin{}, boundsMax{};
        for (std::uint32_t i = 0; i < vertexCount; ++i)
        {
            auto f = [i](const Accessor& a, unsigned axis) {
                float value;
                std::memcpy(&value, a.data + i * a.stride + axis * sizeof(value), sizeof(value));
                if (!std::isfinite(value)) throw std::runtime_error("non-finite vertex");
                return value;
            };
            auto& v = lod.vertices[i];
            v.position = {f(positions, 0), f(positions, 1), f(positions, 2)};
            if (i == 0) boundsMin = boundsMax = v.position;
            boundsMin.x = std::min(boundsMin.x, v.position.x);
            boundsMin.y = std::min(boundsMin.y, v.position.y);
            boundsMin.z = std::min(boundsMin.z, v.position.z);
            boundsMax.x = std::max(boundsMax.x, v.position.x);
            boundsMax.y = std::max(boundsMax.y, v.position.y);
            boundsMax.z = std::max(boundsMax.z, v.position.z);
            if (normals.data) v.normal = {f(normals, 0), f(normals, 1), f(normals, 2)};
            else v.normal = {0, 1, 0};
            if (tangents.data)
            {
                v.tangent = {f(tangents, 0), f(tangents, 1), f(tangents, 2)};
                v.handedness = f(tangents, 3);
            }
            else { v.tangent = {1, 0, 0}; v.handedness = 1; }
            if (uv.data) v.uv0 = {f(uv, 0), f(uv, 1)};
        }

        const auto indices = primitive.contains("indices")
            ? ResolveAccessor(root, binData, primitive.at("indices"), "SCALAR", 1,
                              Render::kMaxMeshIndicesPerLod) : Accessor{};
        const auto indexCount = indices.data ? indices.count : vertexCount;
        if (indexCount % 3) throw std::runtime_error("incomplete triangle");
        lod.indexCountHint = indexCount;
        lod.indices.resize(indexCount);
        for (std::uint32_t i = 0; i < indexCount; ++i)
        {
            std::uint32_t index = 0;
            if (indices.data) std::memcpy(&index, indices.data + indices.stride * i, indices.width);
            else index = i;
            if (index >= vertexCount) throw std::runtime_error("index out of range");
            lod.indices[i] = index;
        }
    Render::MeshSubmesh submesh;
    submesh.indexOffset = 0;
    submesh.indexCount  = indexCount > 0 ? indexCount : vertexCount;
    submesh.materialId  = 0;
    submesh.debugName   = "submesh_0";
    lod.submeshes.push_back(std::move(submesh));

    // Compute bounding box from actual vertex data.
    {
        asset.rootBounds.centre = {
            (boundsMin.x + boundsMax.x) * 0.5f,
            (boundsMin.y + boundsMax.y) * 0.5f,
            (boundsMin.z + boundsMax.z) * 0.5f
        };
        asset.rootBounds.halfExtents = {
            (boundsMax.x - boundsMin.x) * 0.5f,
            (boundsMax.y - boundsMin.y) * 0.5f,
            (boundsMax.z - boundsMin.z) * 0.5f
        };
    }

    // Compute approximate GPU size.
    lod.approxGpuBytes = static_cast<std::uint64_t>(lod.vertices.size()) * sizeof(Render::MeshVertex)
                       + static_cast<std::uint64_t>(lod.indices.size()) * sizeof(std::uint32_t);

        result.success = true;
        return result;
    }
    catch (const std::exception& error)
    {
        return {false, {}, std::string("GltfMeshImporter: ") + error.what()};
    }
}

// ─── ImportFromBytes ───────────────────────────────────────────────────────

GltfImportResult GltfMeshImporter::ImportFromBytes(
    const std::vector<std::uint8_t>& bytes,
    const std::string&               sourcePath,
    std::uint64_t                    meshId)
{
    if (bytes.empty())
    {
        return {false, {}, "GltfMeshImporter: empty byte input"};
    }

    // Detect GLB by magic header.
    if (bytes.size() >= 4)
    {
        std::uint32_t magic = 0;
        std::memcpy(&magic, bytes.data(), 4);
        if (magic == kGlbMagic)
        {
            // GLB binary path.
            std::vector<std::uint8_t> jsonChunk, binChunk;
            if (!ExtractGlbChunks(bytes, jsonChunk, binChunk))
                return {false, {}, "GltfMeshImporter: failed to extract GLB chunks"};

            std::string jsonText(reinterpret_cast<const char*>(jsonChunk.data()), jsonChunk.size() - 1);
            return ParseGltfJson(jsonText, binChunk, sourcePath, meshId);
        }
    }

    // Assume JSON text (.gltf).
    std::string jsonText(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    std::vector<std::uint8_t> emptyBin;
    return ParseGltfJson(jsonText, emptyBin, sourcePath, meshId);
}

// ─── ImportFromFile ────────────────────────────────────────────────────────

GltfImportResult GltfMeshImporter::ImportFromFile(
    const std::string& filePath,
    std::uint64_t      meshId)
{
    std::FILE* file = std::fopen(filePath.c_str(), "rb");
    if (!file)
        return {false, {}, "GltfMeshImporter: cannot open file '" + filePath + "'"};

    std::fseek(file, 0, SEEK_END);
    const long fileSize = std::ftell(file);
    std::rewind(file);

    if (fileSize <= 0)
    {
        std::fclose(file);
        return {false, {}, "GltfMeshImporter: empty file '" + filePath + "'"};
    }

    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(fileSize));
    if (std::fread(bytes.data(), 1, static_cast<std::size_t>(fileSize), file) != static_cast<std::size_t>(fileSize))
    {
        std::fclose(file);
        return {false, {}, "GltfMeshImporter: failed to read '" + filePath + "'"};
    }
    std::fclose(file);

    return ImportFromBytes(bytes, filePath, meshId);
}

} // namespace SagaEngine::Resources
