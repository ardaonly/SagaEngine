// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEngine/Math/OrientedBox.h"

#include <optional>
#include <span>
#include <variant>

namespace SagaEngine::Math
{
/// Borrowed world-space vertices. Their convex hull is queried implicitly.
/// Order, duplicates and interior points do not matter. Concavities are filled.
/// A point, a segment or a flat polygon is also valid.
struct ConvexHull3
{
    std::span<const Vec3> vertices;
    [[nodiscard]] std::optional<Aabb3> Bounds() const noexcept;
};

using ConvexShape3 = std::variant<ConvexHull3, Obb3, Sphere3, Capsule3>;

enum class ConvexStatus { InvalidInput, NoConvergence, Separated, Touching, Penetrating };

struct ConvexContact
{
    ConvexStatus status = ConvexStatus::InvalidInput;
    // Positive for a gap, negative for penetration, zero at contact.
    double signedDistance = 0;
    // Move B along normal by -signedDistance to separate a penetrating pair.
    // The witness points satisfy pointB - pointA ~= normal * signedDistance.
    Vec3 normal{}, pointA{}, pointB{};

    [[nodiscard]] bool Intersects() const noexcept
    {
        return status == ConvexStatus::Touching || status == ConvexStatus::Penetrating;
    }
};

/// GJK distance and EPA penetration. Witnesses are meaningful only on success.
/// Iterations and stack storage are bounded. No heap allocation or mesh construction.
[[nodiscard]] ConvexContact QueryConvex(const ConvexShape3& a, const ConvexShape3& b) noexcept;

/// Intersection including touching, without running EPA. Empty on invalid
/// input or if GJK exhausts its iteration budget. Compare the result with
/// true to distinguish a hit from an engaged optional holding false.
[[nodiscard]] std::optional<bool> IntersectsConvex(const ConvexShape3& a,
                                                    const ConvexShape3& b) noexcept;

enum class SweepStatus { InvalidInput, NoConvergence, Miss, Hit, InitialOverlap };

struct ConvexSweep
{
    SweepStatus status = SweepStatus::InvalidInput;
    double fraction = 0; ///< First contact in [0, 1] along the two displacements.
    Vec3 normal{};       ///< From A towards B, as in QueryConvex.
    Vec3 pointA{}, pointB{};

    [[nodiscard]] bool Hit() const noexcept
    {
        return status == SweepStatus::Hit || status == SweepStatus::InitialOverlap;
    }
};

/// Linear continuous collision query. Orientations and shape dimensions stay fixed.
/// Both endpoints count. Initial contact (including touching) has fraction zero.
/// A miss, invalid input and an exhausted iteration budget are distinct results.
[[nodiscard]] ConvexSweep SweepConvex(const ConvexShape3& a, Vec3 deltaA,
                                      const ConvexShape3& b, Vec3 deltaB = {}) noexcept;
} // namespace SagaEngine::Math
