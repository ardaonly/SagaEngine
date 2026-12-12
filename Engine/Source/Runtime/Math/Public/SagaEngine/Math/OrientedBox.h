// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEngine/Math/Geometry3.h"
#include "SagaEngine/Math/Transform.h"
#include <array>

namespace SagaEngine::Math
{
/// World-space box with orthonormal axes and non-negative half extents.
/// Point and bounds helpers assume a valid box. Intersection queries reject invalid boxes.
struct Obb3
{
    Vec3 centre, halfExtents;
    std::array<Vec3, 3> axes{Vec3::Right(), Vec3::Up(), Vec3::Back()};

    /// Apply translation, unit rotation and signed scale to a local AABB.
    [[nodiscard]] static Obb3 FromTransform(Aabb3 local, const Transform& transform = {}) noexcept;
    [[nodiscard]] bool IsValid() const noexcept;
    [[nodiscard]] Vec3 LocalVector(Vec3 v) const noexcept;
    [[nodiscard]] Vec3 WorldVector(Vec3 v) const noexcept;
    [[nodiscard]] double ProjectionRadius(Vec3 direction) const noexcept;
    [[nodiscard]] Aabb3 Bounds() const noexcept;
    [[nodiscard]] Vec3 ClosestPoint(Vec3 point) const noexcept;
    [[nodiscard]] float SignedDistance(Vec3 point) const noexcept;
    [[nodiscard]] bool Contains(Vec3 point) const noexcept;
};

/// Parameter along origin + t * direction, including maxT. Zero directions miss.
/// A start inside or on the box reports t = 0 and a unit normal against the ray.
[[nodiscard]] std::optional<RaySurfaceHit> IntersectObb(
    Ray3 ray, const Obb3& box, float maxT = std::numeric_limits<float>::infinity(),
    float parallelTolerance = 0.f) noexcept;

struct BoxSphereContact
{
    Vec3 normal; // From the box towards the sphere, or nearest exit for an inside centre.
    Vec3 boxPoint;
    float depth;
};

/// A sphere must have positive radius. Touching counts as a contact.
[[nodiscard]] std::optional<BoxSphereContact> IntersectBoxSphere(
    const Obb3& box, Sphere3 sphere) noexcept;

struct BoxAxis
{
    Vec3 normal{}; // From A towards B. Moving B by normal * depth resolves penetration.
    float depth = std::numeric_limits<float>::infinity();
    int axisA = -1, axisB = -1; // One index for a face, both for an edge pair.
};

/// Keep face and edge minima separate so contact solvers can prefer stable faces.
struct BoxOverlap
{
    BoxAxis faceA, faceB, edge;
    [[nodiscard]] BoxAxis Minimum() const noexcept
    {
        const auto& face = faceA.depth <= faceB.depth ? faceA : faceB;
        return edge.depth < face.depth ? edge : face;
    }
};

/// Separating axis test on six face normals and up to nine edge cross products.
/// Touching counts as an overlap of depth zero.
[[nodiscard]] std::optional<BoxOverlap> IntersectBoxes(const Obb3& a, const Obb3& b) noexcept;

struct BoxSweep
{
    float enter, exit; // Fractions of the supplied displacements in [0, 1].
    Vec3 normal;       // From A towards B at entry.
    bool startsOverlapping;
};

/// Continuous SAT for linear translations with fixed orientations.
/// An initial overlap uses the minimum penetration axis at time zero.
[[nodiscard]] std::optional<BoxSweep> SweepBoxes(
    const Obb3& a, Vec3 deltaA, const Obb3& b, Vec3 deltaB = {}) noexcept;
} // namespace SagaEngine::Math
