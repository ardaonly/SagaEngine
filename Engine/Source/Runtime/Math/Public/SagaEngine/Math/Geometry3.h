// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEngine/Math/Vec3.h"
#include "SagaEngine/Math/Segment.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <optional>

namespace SagaEngine::Math
{
using Segment3 = Segment<Vec3>;

struct Ray3
{
    Vec3 origin, direction;
};

struct Aabb3
{
    Vec3 min, max; // Ordered, inclusive corners.

    [[nodiscard]] constexpr Vec3 ClosestPoint(Vec3 p) const noexcept
    {
        return {std::clamp(p.x, min.x, max.x), std::clamp(p.y, min.y, max.y),
                std::clamp(p.z, min.z, max.z)};
    }
    [[nodiscard]] constexpr float DistanceSquared(Vec3 p) const noexcept
    {
        return p.DistanceSqTo(ClosestPoint(p));
    }
};

struct RayInterval
{
    float enter, exit;
};

/// Parameters along origin + t * direction. For a unit direction these are distances.
/// An inside origin enters at zero. parallelTolerance and limit allow callers
/// to retain their own parallel-axis and clipping policies.
[[nodiscard]] inline std::optional<RayInterval> IntersectRay(
    Ray3 ray, Aabb3 box, float limit = std::numeric_limits<float>::infinity(),
    float parallelTolerance = 0.f) noexcept
{
    RayInterval range{0, limit};
    if (!(limit >= 0) || !(parallelTolerance >= 0)) return {};
    const auto clip = [&](float origin, float direction, float lo, float hi) {
        if (!std::isfinite(origin) || !std::isfinite(direction) || !(lo <= hi)) return false;
        if (direction == 0 || std::abs(direction) < parallelTolerance)
            return origin >= lo && origin <= hi;
        float near = (lo - origin) / direction;
        float far = (hi - origin) / direction;
        if (near > far) std::swap(near, far);
        range.enter = std::max(range.enter, near);
        range.exit = std::min(range.exit, far);
        return range.enter <= range.exit;
    };
    // A stationary ray is a point query, with a hit at t = 0 only.
    if (ray.direction == Vec3{}) range.exit = 0;
    if (!clip(ray.origin.x, ray.direction.x, box.min.x, box.max.x) ||
        !clip(ray.origin.y, ray.direction.y, box.min.y, box.max.y) ||
        !clip(ray.origin.z, ray.direction.z, box.min.z, box.max.z)) return {};
    return range;
}

/// First forward boundary hit. Direction must be unit length.
[[nodiscard]] inline std::optional<float> IntersectUnitRaySphere(
    Ray3 ray, Vec3 centre, float radius) noexcept
{
    const Vec3 offset = ray.origin - centre;
    const float b = offset.Dot(ray.direction);
    const float c = offset.LengthSq() - radius * radius;
    const float discriminant = b * b - c;
    if (!(discriminant >= 0)) return {};
    const float root = std::sqrt(discriminant);
    if (-b - root >= 0) return -b - root;
    if (-b + root >= 0) return -b + root;
    return {};
}
} // namespace SagaEngine::Math
