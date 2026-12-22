// SPDX-License-Identifier: MPL-2.0
/// @file MeshLodGenerator.cpp
/// @brief Coarser levels of detail through meshoptimizer's simplifier.

#include "SagaEngine/Render/Materials/MeshLodGenerator.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <meshoptimizer.h>
#include <vector>

namespace SagaEngine::Render
{
namespace
{

/// How much of a 60 degree view, 1080 pixels tall, one pixel covers at one
/// unit away: 2 tan(30 degrees) / 1080.
constexpr float kReferencePixelAngle = 1.1547005f / 1080.0f;

/// Share of the first level's triangles each further level aims for.
constexpr float kLevelShares[] = {0.5f, 0.25f, 0.125f};

/// The simplifier may stray this far from the surface, as a share of the
/// mesh's size; the level's distance follows from the error it reached.
constexpr float kMaxRelativeError = 0.25f;

void FillHints(MeshLod& lod)
{
    lod.vertexCountHint = static_cast<std::uint32_t>(lod.vertices.size());
    lod.indexCountHint = static_cast<std::uint32_t>(lod.indices.size());
    lod.approxGpuBytes = lod.vertices.size() * sizeof(MeshVertex) +
                         lod.indices.size() * sizeof(std::uint32_t);
}

} // namespace

std::uint8_t GenerateMeshLods(MeshAsset& asset, const MeshLodGeneration& settings)
{
    if (asset.lodCount != 1)
        return asset.lodCount;
    const MeshLod& first = asset.lods[0];
    const std::size_t indexCount = first.indices.size();
    const std::size_t vertexCount = first.vertices.size();
    if (indexCount % 3u != 0u || indexCount / 3u < settings.minimumTriangles || vertexCount == 0u ||
        first.submeshes.size() > 1u || !(settings.pixelError > 0.0f))
        return asset.lodCount;
    if (std::any_of(first.indices.begin(), first.indices.end(), [&](std::uint32_t index) {
            return index >= vertexCount;
        }))
        return asset.lodCount;

    const float* positions = &first.vertices[0].position.x;
    constexpr std::size_t kStride = sizeof(MeshVertex);
    const float size = meshopt_simplifyScale(positions, vertexCount, kStride);
    if (!(size > 0.0f) || !std::isfinite(size))
        return asset.lodCount;

    // Normals and texture coordinates steer the simplifier too, so creases
    // and texture seams keep their place.
    constexpr std::size_t kAttributes = 5;
    constexpr float kWeights[kAttributes] = {0.5f, 0.5f, 0.5f, 0.5f, 0.5f};
    std::vector<float> attributes(vertexCount * kAttributes);
    for (std::size_t v = 0; v < vertexCount; ++v)
    {
        const auto& vertex = first.vertices[v];
        float* out = &attributes[v * kAttributes];
        out[0] = vertex.normal.x;
        out[1] = vertex.normal.y;
        out[2] = vertex.normal.z;
        out[3] = vertex.uv0.u;
        out[4] = vertex.uv0.v;
    }

    std::size_t previousCount = indexCount;
    float previousDistance = 0.0f;
    std::vector<std::uint32_t> simplified(indexCount);
    for (std::size_t level = 1; level < asset.lods.size() && level <= std::size(kLevelShares);
         ++level)
    {
        std::size_t target = static_cast<std::size_t>(static_cast<float>(indexCount) *
                                                      kLevelShares[level - 1u]);
        target -= target % 3u;
        if (target < 3u)
            break;
        float error = 0.0f;
        simplified.resize(indexCount);
        // Each level starts again from the first, so errors do not pile up.
        const std::size_t count = meshopt_simplifyWithAttributes(simplified.data(),
                                                                 first.indices.data(),
                                                                 indexCount,
                                                                 positions,
                                                                 vertexCount,
                                                                 kStride,
                                                                 attributes.data(),
                                                                 kAttributes * sizeof(float),
                                                                 kWeights,
                                                                 kAttributes,
                                                                 nullptr,
                                                                 target,
                                                                 kMaxRelativeError,
                                                                 meshopt_SimplifyLockBorder,
                                                                 &error);
        if (count < 3u || static_cast<float>(count) >
                              static_cast<float>(previousCount) * settings.minimumReduction)
            break;
        simplified.resize(count);
        meshopt_optimizeVertexCache(simplified.data(), simplified.data(), count, vertexCount);

        MeshLod& lod = asset.lods[level];
        lod = {};
        lod.vertices.resize(vertexCount);
        const std::size_t kept = meshopt_optimizeVertexFetch(lod.vertices.data(),
                                                             simplified.data(),
                                                             count,
                                                             first.vertices.data(),
                                                             vertexCount,
                                                             kStride);
        lod.vertices.resize(kept);
        lod.indices = simplified;
        if (!first.submeshes.empty())
        {
            MeshSubmesh submesh = first.submeshes.front();
            submesh.indexOffset = 0u;
            submesh.indexCount = static_cast<std::uint32_t>(count);
            lod.submeshes.push_back(std::move(submesh));
        }
        FillHints(lod);

        // Where the error this level adds covers `pixelError` pixels; never
        // before the level ahead of it.
        const float distance = error * size / (settings.pixelError * kReferencePixelAngle);
        lod.screenDistanceThreshold = std::max(distance, previousDistance * 1.01f + size * 1.0e-4f);
        previousDistance = lod.screenDistanceThreshold;
        previousCount = count;
        asset.lodCount = static_cast<std::uint8_t>(level + 1u);
    }
    return asset.lodCount;
}

} // namespace SagaEngine::Render
