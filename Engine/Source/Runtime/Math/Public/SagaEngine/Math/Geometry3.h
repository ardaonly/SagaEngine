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

    [[nodiscard]] constexpr bool Overlaps(const Aabb3& b) const noexcept
    {
        return min.x <= b.max.x && b.min.x <= max.x &&
               min.y <= b.max.y && b.min.y <= max.y &&
               min.z <= b.max.z && b.min.z <= max.z;
    }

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

namespace Detail
{
// Conservative conversion for both world-space and oriented box bounds.
[[nodiscard]] inline float RoundUp(double value) noexcept
{
    const float rounded = float(value);
    return rounded < value ? std::nextafter(rounded, std::numeric_limits<float>::infinity()) : rounded;
}

[[nodiscard]] inline std::optional<RayInterval> ClipRayToAabb(
    Ray3 ray, Aabb3 box, float limit, float parallelTolerance, int* entryAxis) noexcept
{
    RayInterval range{0, limit};
    if (!(limit >= 0) || !(parallelTolerance >= 0) || !std::isfinite(parallelTolerance)) return {};
    const auto clip = [&](float origin, float direction, float lo, float hi, int axis) {
        if (!std::isfinite(origin) || !std::isfinite(direction) || !(lo <= hi)) return false;
        if (direction == 0 || std::abs(direction) < parallelTolerance)
            return origin >= lo && origin <= hi;
        // Round only the final parameter, as IntersectTriangle does. Rounding
        // the subtraction too can reject a face exactly at a BVH clip limit.
        float near = float((double(lo) - origin) / direction);
        float far = float((double(hi) - origin) / direction);
        if (near > far) std::swap(near, far);
        if (near > range.enter)
        {
            range.enter = near;
            if (entryAxis) *entryAxis = axis;
        }
        range.exit = std::min(range.exit, far);
        return std::isfinite(range.enter) && range.enter <= range.exit;
    };
    // A stationary ray is a point query, with a hit at t = 0 only.
    if (ray.direction == Vec3{}) range.exit = 0;
    if (!clip(ray.origin.x, ray.direction.x, box.min.x, box.max.x, 0) ||
        !clip(ray.origin.y, ray.direction.y, box.min.y, box.max.y, 1) ||
        !clip(ray.origin.z, ray.direction.z, box.min.z, box.max.z, 2)) return {};
    return range;
}
} // namespace Detail

/// Parameters along origin + t * direction. For a unit direction these are distances.
/// An inside origin enters at zero. parallelTolerance and limit allow callers
/// to retain their own parallel-axis and clipping policies.
[[nodiscard]] inline std::optional<RayInterval> IntersectRay(
    Ray3 ray, Aabb3 box, float limit = std::numeric_limits<float>::infinity(),
    float parallelTolerance = 0.f) noexcept
{
    return Detail::ClipRayToAabb(ray, box, limit, parallelTolerance, nullptr);
}

/// Solid shapes with finite centres/endpoints and a positive radius.
struct Sphere3
{
    Vec3 centre;
    float radius;

    [[nodiscard]] constexpr Aabb3 Bounds() const noexcept
    {
        return {centre - Vec3(radius), centre + Vec3(radius)};
    }
    [[nodiscard]] float SignedDistance(Vec3 point) const noexcept;
    [[nodiscard]] bool Contains(Vec3 point) const noexcept;
    /// Points already inside the solid are unchanged.
    [[nodiscard]] Vec3 ClosestPoint(Vec3 point) const noexcept;
};

/// The segment joins the centres of the hemispheres. Coincident endpoints
/// describe a sphere. In Math the segment may have any orientation.
struct Capsule3
{
    Segment3 spine;
    float radius;

    [[nodiscard]] constexpr Aabb3 Bounds() const noexcept
    {
        return {Min(spine.start, spine.end) - Vec3(radius),
                Max(spine.start, spine.end) + Vec3(radius)};
    }
    /// Sphere centred at the point on the spine nearest to the query.
    [[nodiscard]] Sphere3 SectionNearest(Vec3 point) const noexcept
    {
        // Preserve the exact contact height for vertical physics capsules.
        if (spine.start.x == spine.end.x && spine.start.z == spine.end.z)
            return {Clamp(point, Min(spine.start, spine.end), Max(spine.start, spine.end)), radius};
        return {spine.ClosestPoint(point), radius};
    }
    [[nodiscard]] float SignedDistance(Vec3 p) const noexcept { return SectionNearest(p).SignedDistance(p); }
    [[nodiscard]] bool Contains(Vec3 p) const noexcept { return SectionNearest(p).Contains(p); }
    [[nodiscard]] Vec3 ClosestPoint(Vec3 p) const noexcept { return SectionNearest(p).ClosestPoint(p); }
};

struct RaySurfaceHit
{
    float t;
    Vec3 point, normal;
};

/// First boundary along origin + t * direction. The reported float parameter
/// is clipped to [0, maxT] and can be reused as an inclusive limit. Returns an
/// outward unit normal, including on exit from inside. A surface start hits
/// at zero. Invalid shapes, non-finite rays and zero directions miss.
[[nodiscard]] std::optional<RaySurfaceHit> IntersectSphere(
    Ray3 ray, Sphere3 sphere, float maxT = std::numeric_limits<float>::infinity()) noexcept;
[[nodiscard]] std::optional<RaySurfaceHit> IntersectCapsule(
    Ray3 ray, Capsule3 capsule, float maxT = std::numeric_limits<float>::infinity()) noexcept;

/// Compatibility helper for callers that only need a distance along a unit ray.
[[nodiscard]] inline std::optional<float> IntersectUnitRaySphere(
    Ray3 ray, Vec3 centre, float radius) noexcept
{
    if (const auto hit = IntersectSphere(ray, {centre, radius})) return hit->t;
    return {};
}
} // namespace SagaEngine::Math
