// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/Math/Geometry3.h"
#include "VectorProducts.h"

namespace SagaEngine::Math
{
namespace
{
using Detail::CrossWide;
using Detail::DotWide;
using Detail::WideVector;

WideVector Perpendicular(WideVector v, WideVector axis, double axisSq) noexcept
{
    // The double cross also gives exactly zero for parallel axis-aligned rays.
    const auto p = CrossWide(axis, CrossWide(v, axis));
    return {p.x / axisSq, p.y / axisSq, p.z / axisSq};
}

// Solve |offset + t * direction| = radius. The cylinder uses the same
// quadratic as the caps, with both vectors projected off the spine.
void BoundaryRoots(WideVector offset, WideVector direction, double radius,
                   const auto& consider) noexcept
{
    const double a = DotWide(direction, direction);
    const double b = DotWide(offset, direction);
    const double c = DotWide(offset, offset) - radius * radius;
    if (a == 0)
    {
        if (c == 0) consider(0.0, offset);
        return;
    }

    // Distance to the ray line avoids subtracting two large, nearly equal
    // squared distances when a small shape is far from the origin.
    const auto cross = CrossWide(offset, direction);
    const double discriminant = a * radius * radius - DotWide(cross, cross);
    if (discriminant < 0) return;
    // Recover the radial vector from the closest approach and half chord.
    // For distant hits even a double t may round away the entire radius.
    const auto foot = CrossWide(direction, cross);
    const auto emit = [&](double t, double chord) {
        consider(t, WideVector{(foot.x + chord * direction.x) / a,
                               (foot.y + chord * direction.y) / a,
                               (foot.z + chord * direction.z) / a});
    };
    if (discriminant == 0)
    {
        emit(-b / a, 0);
        return;
    }

    // Use the product of the roots for the one prone to cancellation.
    const double root = std::sqrt(discriminant);
    const double q = b < 0 ? -b + root : -b - root;
    emit(b < 0 ? c / q : q / a, -root);
    emit(b < 0 ? q / a : c / q, root);
}

std::optional<RaySurfaceHit> Trace(Ray3 ray, Segment3 spine, double radius, float maxT) noexcept
{
    if (!(maxT >= 0 && radius > 0) || !std::isfinite(radius) ||
        !spine.start.IsFinite() || !spine.end.IsFinite() ||
        !ray.origin.IsFinite() || !ray.direction.IsFinite() || ray.direction == Vec3{})
        return {};

    const auto offset = Detail::DifferenceWide(ray.origin, spine.start);
    const auto axis = Detail::DifferenceWide(spine.end, spine.start);
    const double axisSq = DotWide(axis, axis);
    const WideVector dir{ray.direction.x, ray.direction.y, ray.direction.z};
    double best = std::numeric_limits<double>::infinity();
    WideVector radial{};
    double s = 0;
    const auto accept = [&](double t, WideVector r, double fraction = 0.0) {
        // Clip in the public parameter type, but order the roots in double.
        if (!(t >= 0 && t <= std::numeric_limits<float>::max()) || float(t) > maxT) return;
        // At extreme distances entry and exit can round to the same t.
        if (t < best || (t == best && DotWide(dir, r) < DotWide(dir, radial)))
        {
            best = t;
            radial = r;
            s = fraction;
        }
    };

    if (axisSq == 0)
        BoundaryRoots(offset, dir, radius, accept);
    else
    {
        // Clip each root to its exposed part. A full endpoint sphere would
        // otherwise report hidden boundaries for rays starting inside.
        const double h = DotWide(offset, axis);
        const double slope = DotWide(dir, axis);
        BoundaryRoots(Perpendicular(offset, axis, axisSq), Perpendicular(dir, axis, axisSq),
                      radius, [&](double t, WideVector r) {
            const double height = h + t * slope;
            if (height >= 0 && height <= axisSq) accept(t, r, height / axisSq);
        });
        BoundaryRoots(offset, dir, radius, [&](double t, WideVector r) {
            if (DotWide(r, axis) <= 0) accept(t, r);
        });
        const auto endOffset = Detail::DifferenceWide(ray.origin, spine.end);
        BoundaryRoots(endOffset, dir, radius, [&](double t, WideVector r) {
            if (DotWide(r, axis) >= 0) accept(t, r, 1);
        });
    }

    if (best > std::numeric_limits<float>::max()) return {};
    const Vec3 normal{float(radial.x / radius), float(radial.y / radius), float(radial.z / radius)};
    const Vec3 point{float(spine.start.x + s * axis.x + radial.x),
                     float(spine.start.y + s * axis.y + radial.y),
                     float(spine.start.z + s * axis.z + radial.z)};
    if (!normal.IsFinite() || !point.IsFinite()) return {};
    return RaySurfaceHit{float(best), point, normal};
}
} // namespace

float Sphere3::SignedDistance(Vec3 point) const noexcept
{
    const auto d = Detail::DifferenceWide(point, centre);
    return float(std::sqrt(DotWide(d, d)) - radius);
}

bool Sphere3::Contains(Vec3 point) const noexcept
{
    const auto d = Detail::DifferenceWide(point, centre);
    return DotWide(d, d) <= double(radius) * radius;
}

Vec3 Sphere3::ClosestPoint(Vec3 point) const noexcept
{
    const auto d = Detail::DifferenceWide(point, centre);
    const double lengthSq = DotWide(d, d);
    if (lengthSq <= double(radius) * radius) return point;
    const double scale = radius / std::sqrt(lengthSq);
    return {float(centre.x + scale * d.x), float(centre.y + scale * d.y), float(centre.z + scale * d.z)};
}

std::optional<RaySurfaceHit> IntersectSphere(Ray3 ray, Sphere3 sphere, float maxT) noexcept
{
    return Trace(ray, {sphere.centre, sphere.centre}, sphere.radius, maxT);
}

std::optional<RaySurfaceHit> IntersectCapsule(Ray3 ray, Capsule3 capsule, float maxT) noexcept
{
    return Trace(ray, capsule.spine, capsule.radius, maxT);
}
} // namespace SagaEngine::Math
