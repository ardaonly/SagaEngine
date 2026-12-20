// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEngine/Math/SurfaceQueries.h"
#include "SagaEngine/Math/Transform.h"
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <vector>

namespace SagaEngine::Math
{
struct MeshRayHit
{
    std::size_t triangleIndex; // Original index triplet, even after partitioning.
    float t;
    Vec3 weights;
};

/// Static indexed mesh. Build once and share across instances. Queries use
/// only stack storage and may run concurrently on an unchanged mesh.
class TriangleBvh
{
public:
    /// Skips incomplete triplets, bad indices and triangles with non-finite vertices.
    TriangleBvh(std::vector<Vec3> positions, std::vector<std::uint32_t> indices);

    /// Original indexed geometry, including any input triangles skipped by the BVH.
    [[nodiscard]] std::span<const Vec3> Positions() const noexcept { return positions_; }
    [[nodiscard]] std::span<const std::uint32_t> Indices() const noexcept { return indices_; }

    /// The root encloses exactly the triangles accepted at construction.
    [[nodiscard]] std::optional<Aabb3> LocalBounds() const noexcept
    {
        if (nodes_.empty() || order_.empty()) return {};
        return nodes_.front().bounds;
    }

    /// Closest forward hit in the inclusive [minT, maxT] interval. Ties
    /// resolve to the lowest original triangle index. Direction need not be unit.
    [[nodiscard]] std::optional<MeshRayHit> Intersect(Ray3 ray, float minT = 0,
        float maxT = std::numeric_limits<float>::infinity()) const noexcept;

    /// World ray against a local mesh. The parameter stays in world ray units.
    [[nodiscard]] std::optional<MeshRayHit> IntersectTransformed(Ray3 ray,
        const AffineTransform& localToWorld, float minT = 0,
        float maxT = std::numeric_limits<float>::infinity()) const noexcept;

private:
    struct Node
    {
        Aabb3 bounds;
        std::uint32_t first, count; // Zero count means children at first and first + 1.
    };

    [[nodiscard]] Triangle3 Triangle(std::uint32_t id) const noexcept;
    [[nodiscard]] std::optional<MeshRayHit> Trace(Ray3 ray, float minT, float maxT,
        const AffineTransform* singular) const noexcept;

    std::vector<Vec3> positions_;
    std::vector<std::uint32_t> indices_;
    std::vector<std::uint32_t> order_;
    std::vector<Node> nodes_;
};
} // namespace SagaEngine::Math
