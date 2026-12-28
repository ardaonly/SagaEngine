// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEngine/Math/Transform.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace SagaEngine::Resources
{
/// One opaque, untransformed triangle mesh prepared for project import.
/// Vertex lanes are position XYZ, normal XYZ and the first UV pair.
/// Embedded image decoding belongs to the authoring host, never to the frame loop.
struct StaticModel
{
    using Vertex = std::array<float, 8>;
    static constexpr std::size_t kPackedVertexBytes = Vertex{}.size() * sizeof(float);
    static constexpr std::size_t kMaxVertices = 262144;
    static constexpr std::size_t kMaxIndices = 1572864;
    static constexpr std::uint32_t kMaxAlbedoSide = 2048;

    std::vector<Vertex> vertices;
    std::vector<std::uint32_t> indices;
    std::array<double, 4> baseColor{1, 1, 1, 1};
    double metallic = 1.0;
    double roughness = 1.0;
    std::vector<std::uint8_t> albedoImage; ///< Encoded PNG or JPEG bytes, never a path.
};

/// Project models and cooked triangle meshes share the same packed geometry.
/// On failure the destination is unchanged. Material fields are never modified.
enum class StaticGeometryResult { Success, InvalidBuffer, InvalidIndex };
[[nodiscard]] StaticGeometryResult DecodeStaticModelGeometry(
    std::string_view verticesF32, std::string_view indicesU32, StaticModel& destination);

/// Decode packed RGBA8 pixels. Check dimensions before narrowing or allocating.
/// An empty result indicates invalid data.
[[nodiscard]] std::vector<std::uint8_t> DecodeStaticModelAlbedo(
    std::uint64_t width, std::uint64_t height, std::string_view rgba8);

/// Reads a self-contained GLB. Reject unsupported scenes instead of silently
/// importing just their first mesh. No files or external URLs are resolved.
[[nodiscard]] std::optional<StaticModel>
ImportStaticModel(const std::vector<std::uint8_t>& glb, std::string& problem);

/// Static OBJ geometry only. Never open sidecars named by the input.
[[nodiscard]] std::optional<StaticModel>
ImportObjModel(std::string_view text, std::string& problem);

struct StaticSurface
{
    StaticModel model;
    std::string name;
    bool flattenAlpha = false;
};

struct StaticSceneNode
{
    std::optional<std::size_t> parent;
    std::string name;
    Math::Transform local;
    std::vector<std::size_t> surfaces; ///< Indices shared by instances of the same mesh.
};

struct StaticScene
{
    std::vector<StaticSceneNode> nodes; ///< Parents precede children.
    std::vector<StaticSurface> surfaces;
};

/// Read the active scene of a local GLB, validating every referenced primitive
/// before publishing any data. With no omissions report, reject lossy imports.
/// A caller accepting a report must obtain consent before placing the result.
[[nodiscard]] std::optional<StaticScene>
ImportStaticScene(const std::vector<std::uint8_t>& glb, std::string& problem,
                  std::vector<std::string>* omissions = nullptr);
} // namespace SagaEngine::Resources
