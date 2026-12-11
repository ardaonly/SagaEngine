// SPDX-License-Identifier: MPL-2.0
/// @file PhysicsCollision.h
/// @brief Shape geometry in world space: bounds, contacts and ray tests.
///
/// Everything here is pure geometry with no knowledge of bodies, mass or the
/// solver, so a new shape is added by extending these functions only.

#pragma once

#include "SagaEngine/Physics/PhysicsTypes.h"

#include <cstdint>

namespace SagaEngine::Physics::Detail
{

/// A body's shape placed in the world.
struct WorldShape
{
    ShapeType  type = ShapeType::Sphere;
    Math::Vec3 centre{};
    Math::Vec3 axes[3]{{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};  ///< Body rotation columns.
    Math::Vec3 params{};  ///< As CollisionShape::params.
};

struct Aabb
{
    Math::Vec3 min{};
    Math::Vec3 max{};
};

struct ContactPoint
{
    Math::Vec3 position{};  ///< Midway between the two surfaces.
    float      depth = 0.0f;
};

struct ContactResult
{
    Math::Vec3    normal{0.0f, 1.0f, 0.0f};  ///< From shape A towards shape B.
    std::uint32_t count = 0;
    ContactPoint  points[4]{};
};

[[nodiscard]] WorldShape MakeWorldShape(const CollisionShape& shape,
                                        const Math::Vec3& position,
                                        const Math::Quat& rotation) noexcept;

[[nodiscard]] Aabb ComputeAabb(const WorldShape& shape) noexcept;

[[nodiscard]] inline bool Overlaps(const Aabb& a, const Aabb& b) noexcept
{
    return a.min.x <= b.max.x && b.min.x <= a.max.x &&
           a.min.y <= b.max.y && b.min.y <= a.max.y &&
           a.min.z <= b.max.z && b.min.z <= a.max.z;
}

/// Contact points between two overlapping shapes. False when apart.
[[nodiscard]] bool Collide(const WorldShape& a, const WorldShape& b, ContactResult& out) noexcept;

/// Distance along a unit ray to the shape's surface, with the surface normal.
[[nodiscard]] bool RayCast(const WorldShape& shape,
                           const Math::Vec3& origin,
                           const Math::Vec3& unitDirection,
                           float maxDistance,
                           float& outDistance,
                           Math::Vec3& outNormal) noexcept;

/// Unit inertia (per kilogram) around the body's axes; multiply by mass.
[[nodiscard]] Math::Vec3 UnitInertia(const CollisionShape& shape) noexcept;

} // namespace SagaEngine::Physics::Detail
