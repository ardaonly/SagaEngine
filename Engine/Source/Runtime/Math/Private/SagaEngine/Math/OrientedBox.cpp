// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/Math/OrientedBox.h"
#include "VectorProducts.h"

#include <algorithm>
#include <cmath>
#include <numeric>

namespace SagaEngine::Math
{
namespace
{
using Detail::DotWide;
using Detail::WideVector;

Vec3 AbsComponents(Vec3 v) noexcept
{
    return {std::abs(v.x), std::abs(v.y), std::abs(v.z)};
}

double RadiusOn(const Obb3& box, const auto& axis) noexcept
{
    return box.halfExtents.x * std::abs(DotWide(box.axes[0], axis)) +
           box.halfExtents.y * std::abs(DotWide(box.axes[1], axis)) +
           box.halfExtents.z * std::abs(DotWide(box.axes[2], axis));
}

// Reuse the same axes and projection intervals for static and moving boxes.
// Keep the cross products wide: a small angle can still separate long thin boxes.
bool VisitAxes(const Obb3& a, const Obb3& b, const auto& visit) noexcept
{
    if (!a.IsValid() || !b.IsValid()) return false;
    const auto offset = Detail::DifferenceWide(b.centre, a.centre);
    const auto test = [&](WideVector axis, int i, int j) {
        const double length = std::sqrt(DotWide(axis, axis));
        if (length == 0) return true;
        axis = {axis.x / length, axis.y / length, axis.z / length};
        return visit(axis, DotWide(offset, axis), RadiusOn(a, axis) + RadiusOn(b, axis), i, j);
    };
    for (int k = 0; k < 6; ++k)
    {
        const auto& v = k < 3 ? a.axes[k] : b.axes[k - 3];
        if (!test({v.x, v.y, v.z}, k < 3 ? k : -1, k < 3 ? -1 : k - 3)) return false;
    }
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j)
            if (!test(Detail::CrossWide(a.axes[i], b.axes[j]), i, j)) return false;
    return true;
}

Vec3 Oriented(WideVector axis, double side) noexcept
{
    const Vec3 v{float(axis.x), float(axis.y), float(axis.z)};
    return side < 0 ? -v : v;
}
} // namespace

Obb3 Obb3::FromTransform(Aabb3 local, const Transform& transform) noexcept
{
    const Vec3 middle{std::midpoint(local.min.x, local.max.x),
                      std::midpoint(local.min.y, local.max.y),
                      std::midpoint(local.min.z, local.max.z)};
    const auto half = [&](int i) {
        // The stored midpoint may be closer to one endpoint than the other.
        const double radius = std::max(double(middle[i]) - local.min[i],
                                       double(local.max[i]) - middle[i]);
        return Detail::RoundUp(radius * std::abs(transform.scale[i]));
    };
    const auto& q = transform.rotation;
    return {transform.TransformPoint(middle), {half(0), half(1), half(2)},
            {q.Rotate(Vec3::Right()), q.Rotate(Vec3::Up()), q.Rotate(Vec3::Back())}};
}

bool Obb3::IsValid() const noexcept
{
    if (!centre.IsFinite() || !halfExtents.IsFinite() ||
        halfExtents.x < 0 || halfExtents.y < 0 || halfExtents.z < 0) return false;
    constexpr float tolerance = 1.e-5f;
    for (int i = 0; i < 3; ++i)
    {
        if (!axes[i].IsFinite() || std::abs(axes[i].LengthSq() - 1.f) > tolerance) return false;
        for (int j = 0; j < i; ++j)
            if (std::abs(axes[i].Dot(axes[j])) > tolerance) return false;
    }
    return true;
}

Vec3 Obb3::LocalVector(Vec3 v) const noexcept
{
    return {v.Dot(axes[0]), v.Dot(axes[1]), v.Dot(axes[2])};
}

Vec3 Obb3::WorldVector(Vec3 v) const noexcept
{
    return axes[0] * v.x + axes[1] * v.y + axes[2] * v.z;
}

double Obb3::ProjectionRadius(Vec3 direction) const noexcept
{
    return RadiusOn(*this, direction);
}

Aabb3 Obb3::Bounds() const noexcept
{
    Aabb3 box{};
    for (int i = 0; i < 3; ++i)
    {
        const double r = double(halfExtents.x) * std::abs(axes[0][i]) +
                         double(halfExtents.y) * std::abs(axes[1][i]) +
                         double(halfExtents.z) * std::abs(axes[2][i]);
        box.min[i] = -Detail::RoundUp(r - centre[i]);
        box.max[i] =  Detail::RoundUp(r + centre[i]);
    }
    return box;
}

Vec3 Obb3::ClosestPoint(Vec3 point) const noexcept
{
    const auto local = LocalVector(point - centre);
    const auto nearest = Clamp(local, -halfExtents, halfExtents);
    return nearest == local ? point : centre + WorldVector(nearest);
}

float Obb3::SignedDistance(Vec3 point) const noexcept
{
    const Vec3 d = AbsComponents(LocalVector(point - centre)) - halfExtents;
    const auto outside = Max(d, Vec3{});
    return float(std::sqrt(DotWide(outside, outside))) + std::min(0.f, std::max({d.x, d.y, d.z}));
}

bool Obb3::Contains(Vec3 point) const noexcept
{
    const Vec3 d = AbsComponents(LocalVector(point - centre));
    return d.x <= halfExtents.x && d.y <= halfExtents.y && d.z <= halfExtents.z;
}

std::optional<RaySurfaceHit> IntersectObb(
    Ray3 ray, const Obb3& box, float maxT, float parallelTolerance) noexcept
{
    if (!box.IsValid() || ray.direction == Vec3{} || !std::isfinite(parallelTolerance)) return {};
    const Ray3 local{box.LocalVector(ray.origin - box.centre), box.LocalVector(ray.direction)};
    int axis = -1;
    const auto hit = Detail::ClipRayToAabb(local, {-box.halfExtents, box.halfExtents},
                                           maxT, parallelTolerance, &axis);
    if (!hit || !std::isfinite(hit->enter)) return {};
    if (axis < 0) return RaySurfaceHit{0.f, ray.origin, (-ray.direction).NormalizedOrZero(0.f)};
    // Reconstruct on the entry face. A rounded float t can lose an entire
    // box width when the origin is distant.
    const float sign = local.direction[axis] > 0.f ? -1.f : 1.f;
    const float face = sign * box.halfExtents[axis];
    const double t = (double(face) - local.origin[axis]) / local.direction[axis];
    Vec3 localPoint;
    for (int i = 0; i < 3; ++i)
        localPoint[i] = float(std::clamp(local.origin[i] + t * local.direction[i],
                                         -double(box.halfExtents[i]), double(box.halfExtents[i])));
    localPoint[axis] = face;
    const Vec3 point = box.centre + box.WorldVector(localPoint);
    if (!point.IsFinite()) return {};
    return RaySurfaceHit{hit->enter, point, box.axes[axis] * sign};
}

std::optional<BoxSphereContact> IntersectBoxSphere(const Obb3& box, Sphere3 sphere) noexcept
{
    if (!box.IsValid() || !sphere.centre.IsFinite() ||
        !(sphere.radius > 0.f) || !std::isfinite(sphere.radius)) return {};
    const Vec3 h = box.halfExtents;
    const Vec3 local = box.LocalVector(sphere.centre - box.centre);
    if (!local.IsFinite()) return {};
    Vec3 surface = Clamp(local, -h, h);
    const Vec3 diff = local - surface;
    const double d2 = DotWide(diff, diff);
    if (d2 > double(sphere.radius) * sphere.radius) return {};
    if (d2 > 0)
        return BoxSphereContact{box.WorldVector(diff.NormalizedOrZero(0.f)),
                                box.centre + box.WorldVector(surface),
                                float(sphere.radius - std::sqrt(d2))};

    // An inside centre has no nearest-point direction. Choose the closest face.
    const auto gap = h - AbsComponents(local);
    int i = gap.y < gap.x ? 1 : 0;
    if (gap.z < gap[i]) i = 2;
    const float sign = local[i] < 0 ? -1.f : 1.f;
    surface[i] = sign * h[i];
    return BoxSphereContact{box.axes[i] * sign, box.centre + box.WorldVector(surface),
                            sphere.radius + gap[i]};
}

std::optional<BoxOverlap> IntersectBoxes(const Obb3& a, const Obb3& b) noexcept
{
    BoxOverlap result{};
    const auto test = [&](WideVector axis, double offset, double radius, int i, int j) {
        const double depth = radius - std::abs(offset);
        if (depth < 0) return false;
        auto& best = j < 0 ? result.faceA : i < 0 ? result.faceB : result.edge;
        if ((best.axisA < 0 && best.axisB < 0) || depth < best.depth)
            best = {Oriented(axis, offset), float(depth), i, j};
        return true;
    };
    if (!VisitAxes(a, b, test)) return {};
    return result;
}

std::optional<BoxSweep> SweepBoxes(const Obb3& a, Vec3 deltaA, const Obb3& b, Vec3 deltaB) noexcept
{
    if (!deltaA.IsFinite() || !deltaB.IsFinite()) return {};
    const auto motion = Detail::DifferenceWide(deltaB, deltaA);
    double enter = 0, exit = 1, minDepth = std::numeric_limits<double>::infinity();
    Vec3 initialNormal{}, entryNormal{};
    const auto test = [&](WideVector axis, double offset, double radius, int, int) {
        // Solve |offset + t * speed| <= radius, then intersect all time intervals.
        const double depth = radius - std::abs(offset);
        if (depth < minDepth)
        {
            minDepth = depth;
            initialNormal = Oriented(axis, offset);
        }
        const double speed = DotWide(motion, axis);
        if (speed == 0) return depth >= 0;
        double lo = (-radius - offset) / speed, hi = (radius - offset) / speed;
        if (lo > hi) std::swap(lo, hi);
        if (lo > enter)
        {
            enter = lo;
            entryNormal = Oriented(axis, -speed);
        }
        exit = std::min(exit, hi);
        return enter <= exit;
    };
    if (!VisitAxes(a, b, test)) return {};
    const bool initial = minDepth >= 0;
    return BoxSweep{float(enter), float(exit), initial ? initialNormal : entryNormal, initial};
}
} // namespace SagaEngine::Math
