// SPDX-License-Identifier: MPL-2.0
#pragma once
#include "SagaEngine/Math/OrientedBox.h"
#include "SagaEngine/Math/Spline3.h"
#include <memory>
#include <optional>
#include <variant>

namespace SagaEngine::Math
{
// A tube around an immutable open or closed centreline. Radius zero projects
// directly onto the curve. Set branchTolerance to zero for exact projection.
struct SplineTube3
{
    std::shared_ptr<const Spline3> path;
    float radius{};
    float branchTolerance = 0.15f;
};

// Local coordinates relative to the projection frame. A default pose is world space.
using SpatialShape3 = std::variant<Sphere3, Aabb3, Obb3, Capsule3, SplineTube3>;

struct ShapeProjection3
{
    Vec3 position{};
    float distance{};         // Distance to the volume, zero inside.
    double pathDistance{};    // Travel along the centreline, spline only.
    std::size_t segment{};
};

struct ProjectionFrame3
{
    Vec3 position{};
    Vec3 forward{0, 0, -1};
    Vec3 up{0, 1, 0};
};

// Allocation-free. An invalid shape or degenerate orientation returns nullopt.
// Only pass a previous sample from the same shape.
[[nodiscard]] std::optional<ShapeProjection3> ProjectToShape(
    const SpatialShape3& shape, Vec3 point, const ProjectionFrame3& pose = {},
    const ShapeProjection3* previous = nullptr) noexcept;
} // namespace SagaEngine::Math
