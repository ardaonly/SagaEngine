// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEngine/Math/Noise.h"
#include "SagaEngine/Math/SurfaceQueries.h"
#include "SagaEngine/Math/Vec3d.h"

#include <array>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <vector>

namespace SagaEngine::Math
{
struct TerrainSample
{
    float height;
    Vec3 normal; // Upward geometric normal, independent of render smoothing.
    std::size_t triangleIndex;
};

struct TerrainSlopeHit
{
    double fraction; // First blocked point along the requested segment.
    Vec3 normal;
    std::size_t triangleIndex;
};

struct TerrainRayHit
{
    float t;
    Vec3 normal;
    std::size_t triangleIndex;
};

/// Y-up triangulated grid. CPU queries and render buffers share the same
/// local float vertices. Subtract the absolute anchor before narrowing a ray.
class HeightField
{
public:
    [[nodiscard]] static constexpr bool ValidSize(const TerrainGrid& g) noexcept
    {
        return g.width >= 2 && g.depth >= 2 && g.width <= 1025 && g.depth <= 1025;
    }

    /// Row-major absolute Y values. Only grid indices, size and spacing are used.
    [[nodiscard]] static std::optional<HeightField> FromHeights(
        const TerrainGrid& grid, std::vector<float> heights);

    /// Generate a surface without depending on Render. Optionally export
    /// smooth normals for a render mesh, using the same grid's one-sample halo.
    [[nodiscard]] static std::optional<HeightField> Generate(const FractalNoise& noise,
        const TerrainGrid& grid, std::span<Vec3> normals = {});

    [[nodiscard]] std::span<const float> Heights() const noexcept { return heights_; }
    [[nodiscard]] Vec3d Anchor() const noexcept { return anchor_; }
    /// Inclusive far corner in world XZ. Adjacent tiles share this boundary.
    [[nodiscard]] Vec3d End() const noexcept { return {endX_,0,endZ_}; }
    [[nodiscard]] std::size_t Width() const noexcept { return x_.size(); }
    [[nodiscard]] std::size_t Depth() const noexcept { return z_.size(); }

    /// For mesh construction. Requires a valid vertex / lower-left cell index.
    [[nodiscard]] Vec3 Vertex(std::size_t x, std::size_t z) const noexcept;
    [[nodiscard]] std::array<std::uint32_t,6> CellIndices(std::size_t x, std::size_t z) const noexcept;

    /// Absolute XZ in metres, outer edges included. On the diagonal use face 0.
    [[nodiscard]] std::optional<TerrainSample> Sample(double worldX, double worldZ) const noexcept;

    /// First uphill face steeper than minUp (cosine of the slope limit)
    /// that rises above the linear foot trajectory. Both endpoints must be
    /// on this tile. No hit for downhill, contour travel or invalid inputs.
    [[nodiscard]] std::optional<TerrainSlopeHit> SweepUphill(
        Vec3d from, Vec3d to, float minUp) const noexcept;

    /// Two-sided local ray, non-unit direction allowed. Tests only cells crossed
    /// by the ray in XZ. Returns the nearest forward hit in [0,maxT].
    [[nodiscard]] std::optional<TerrainRayHit> RaycastLocal(
        Ray3 ray, float maxT = std::numeric_limits<float>::infinity()) const noexcept;

private:
    HeightField() = default;
    [[nodiscard]] std::optional<Vec3d> LocalXZ(double x, double z) const noexcept;
    [[nodiscard]] TerrainSample Face(std::size_t x, std::size_t z, bool second,
                                     double u, double v) const noexcept;
    Vec3d anchor_{};
    double endX_{}, endZ_{};
    std::vector<float> x_, z_, heights_;
};
} // namespace SagaEngine::Math
