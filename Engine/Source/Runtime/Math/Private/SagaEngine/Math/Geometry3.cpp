// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/Math/SurfaceQueries.h"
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
    const auto start = Vec3d::From(spine.start), end = Vec3d::From(spine.end);
    WideVector centre{};
    const auto accept = [&](double t, WideVector r, WideVector section) {
        // Clip in the public parameter type, but order the roots in double.
        if (!(t >= 0 && t <= std::numeric_limits<float>::max()) || float(t) > maxT) return;
        // At extreme distances entry and exit can round to the same t.
        if (t < best || (t == best && DotWide(dir, r) < DotWide(dir, radial)))
        {
            best = t;
            radial = r;
            centre = section;
        }
    };

    if (axisSq == 0)
        BoundaryRoots(offset, dir, radius, [&](double t, WideVector r) { accept(t, r, start); });
    else
    {
        // Clip each root to its exposed part. A full endpoint sphere would
        // otherwise report hidden boundaries for rays starting inside.
        const auto endOffset = Detail::DifferenceWide(ray.origin, spine.end);
        const double h = DotWide(offset, axis);
        const double hEnd = DotWide(endOffset, axis);
        const double slope = DotWide(dir, axis);
        BoundaryRoots(Perpendicular(offset, axis, axisSq), Perpendicular(dir, axis, axisSq),
                      radius, [&](double t, WideVector r) {
            // Test and reconstruct from the nearer endpoint. Subtracting a
            // long spine from its start can erase the entire smaller cap.
            const double fromStart = h + t * slope;
            const double fromEnd = -hEnd - t * slope;
            if (fromStart < 0 || fromEnd < 0) return;
            accept(t, r, fromStart <= fromEnd ? start + axis * (fromStart / axisSq)
                                              : end - axis * (fromEnd / axisSq));
        });
        BoundaryRoots(offset, dir, radius, [&](double t, WideVector r) {
            if (DotWide(r, axis) <= 0) accept(t, r, start);
        });
        BoundaryRoots(endOffset, dir, radius, [&](double t, WideVector r) {
            if (DotWide(r, axis) >= 0) accept(t, r, end);
        });
    }

    if (best > std::numeric_limits<float>::max()) return {};
    const Vec3 normal{float(radial.x / radius), float(radial.y / radius), float(radial.z / radius)};
    const auto point = (centre + radial).ToFloat();
    if (!normal.IsFinite() || !point) return {};
    return RaySurfaceHit{float(best), *point, normal};
}
} // namespace

std::optional<float> LinePlaneParameter(Ray3 line, Vec3 point, Vec3 normal, float epsilon) noexcept
{
    if (!line.origin.IsFinite() || !line.direction.IsFinite() || !normal.IsFinite() ||
        !point.IsFinite() || !std::isfinite(epsilon) || epsilon < 0) return {};
    const double denominator = Detail::DotWide(line.direction, normal);
    if (denominator == 0 || std::abs(denominator) < epsilon) return {};
    const double t = Detail::DotWide(Detail::DifferenceWide(point, line.origin), normal) / denominator;
    if (std::abs(t) > std::numeric_limits<float>::max()) return {};
    return float(t);
}

std::optional<LineSegmentHit> ClosestLineSegment(Ray3 line, Segment3 segment, float epsilon) noexcept
{
    using namespace Detail;
    if (!line.origin.IsFinite() || !line.direction.IsFinite() || !segment.start.IsFinite() ||
        !segment.end.IsFinite() || !std::isfinite(epsilon) || epsilon < 0) return {};
    const auto edge = DifferenceWide(segment.end, segment.start);
    const auto dir = Vec3d::From(line.direction);
    const auto n = CrossWide(edge, dir);
    const double determinant = DotWide(n, n);
    if (DotWide(edge, edge) < epsilon || determinant == 0 || determinant < epsilon) return {};

    // Project onto the segment in the plane perpendicular to the line.
    const auto start = DifferenceWide(segment.start, line.origin);
    const auto end = DifferenceWide(segment.end, line.origin);
    const double a = -DotWide(CrossWide(start, dir), n);
    const double b = DotWide(CrossWide(end, dir), n);
    const double u = std::clamp(std::min(a,b) / determinant, 0., 1.);
    const auto nearest = a <= b ? start + edge * u : end - edge * u;
    const double lengthSq = DotWide(dir, dir);
    const double t = DotWide(nearest, dir) / lengthSq;
    const auto cross = CrossWide(nearest, dir);
    const double distSq = DotWide(cross, cross) / lengthSq;
    constexpr double limit = std::numeric_limits<float>::max();
    if (std::abs(t) > limit || distSq > limit) return {};
    return LineSegmentHit{float(t), float(a <= b ? u : 1. - u), float(distSq)};
}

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
