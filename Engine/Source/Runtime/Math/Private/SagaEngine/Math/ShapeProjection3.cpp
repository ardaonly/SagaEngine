// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/Math/ShapeProjection3.h"
#include <algorithm>
#include <cmath>
#include <type_traits>

namespace SagaEngine::Math
{
namespace
{
bool Valid(const Sphere3& s)
{
    return s.centre.IsFinite() && std::isfinite(s.radius) && s.radius > 0;
}
bool Valid(const Capsule3& s)
{
    return s.spine.start.IsFinite() && s.spine.end.IsFinite() && std::isfinite(s.radius) && s.radius > 0;
}
bool Valid(const Aabb3& s)
{
    return s.min.IsFinite() && s.max.IsFinite() &&
        s.min.x <= s.max.x && s.min.y <= s.max.y && s.min.z <= s.max.z;
}
bool Valid(const Obb3& s) { return s.IsValid(); }

bool ProjectCurve(const SplineTube3& curve, Vec3 p, const ShapeProjection3* previous, ShapeProjection3& result)
{
    if (!curve.path || !std::isfinite(curve.radius) || curve.radius < 0 ||
        !std::isfinite(curve.branchTolerance) || curve.branchTolerance < 0) return false;
    const auto& path = *curve.path;
    auto nearest = path.ClosestPoint(p);
    if (!nearest) return false;
    // At a hairpin two distant stations can be almost equally close. Retain
    // the previous branch within the tolerance, never outside an entered tube.
    if (previous && curve.branchTolerance > 0 && previous->pathDistance >= 0 &&
        previous->pathDistance <= path.Length())
    {
        double delta = std::abs(nearest->distance - previous->pathDistance);
        if (path.Closed()) delta = std::min(delta, path.Length() - delta);
        const float gap = p.DistanceTo(nearest->position);
        if (gap > curve.radius && delta > std::max(1.0, 4.0 * curve.branchTolerance))
        {
            const auto prior = path.SampleAtDistance(previous->pathDistance);
            if (prior && prior->position.DistanceTo(p) <= gap + curve.branchTolerance)
                nearest = prior;
        }
    }
    result.pathDistance = nearest->distance;
    result.segment = nearest->segment;
    result.position = curve.radius == 0 ? nearest->position :
        Sphere3{nearest->position, curve.radius}.ClosestPoint(p);
    return true;
}
} // namespace

std::optional<ShapeProjection3> ProjectToShape(
    const SpatialShape3& shape, Vec3 point, const ProjectionFrame3& pose,
    const ShapeProjection3* previous) noexcept
{
    if (!point.IsFinite() || !pose.position.IsFinite() || shape.valueless_by_exception()) return {};
    const auto forward = pose.forward.TryNormalize(1.e-6f);
    if (!forward) return {};
    const auto right = forward->Cross(pose.up).TryNormalize(1.e-6f);
    if (!right) return {};
    const auto up = right->Cross(*forward);
    const auto offset = point - pose.position;
    const Vec3 local{offset.Dot(*right), offset.Dot(up), -offset.Dot(*forward)};
    if (!local.IsFinite()) return {};

    ShapeProjection3 result;
    const bool valid = std::visit([&](const auto& item) {
        if constexpr (std::is_same_v<std::decay_t<decltype(item)>, SplineTube3>)
            return ProjectCurve(item, local, previous, result);
        else
        {
            if (!Valid(item)) return false;
            result.position = item.ClosestPoint(local);
            return true;
        }
    }, shape);
    if (!valid || !result.position.IsFinite()) return {};
    const auto p = result.position;
    result.position = p == local ? point :
        pose.position + *right * p.x + up * p.y - *forward * p.z;
    result.distance = result.position.DistanceTo(point);
    if (!std::isfinite(result.distance)) return {};
    return result;
}
} // namespace SagaEngine::Math
