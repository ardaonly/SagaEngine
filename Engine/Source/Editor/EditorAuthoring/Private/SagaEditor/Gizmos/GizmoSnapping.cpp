// SPDX-License-Identifier: MPL-2.0
#include "SagaEditor/Gizmos/GizmoSnapping.h"
#include "GizmoGeometry.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace SagaEditor
{
namespace
{
using SagaEngine::Math::Vec3;
using GizmoDetail::ConstrainDelta;
using GizmoDetail::Snap;
using GizmoDetail::UnitDirection;
using GizmoDetail::ValidStep;
using GizmoDetail::WorldCorners;

// Distances are measured before projection, so points far off the active
// axis cannot attract the drag. Cast first to avoid overflow with large worlds.
double TargetDistanceSq(const Vec3& world, const GizmoSnapTarget& target) noexcept
{
    const double x = double(target.position.x) - world.x;
    const double y = double(target.position.y) - world.y;
    const double z = double(target.position.z) - world.z;
    return x * x + y * y + z * z;
}

const GizmoSnapCandidate* PickCandidate(const Vec3& world,
    std::span<const GizmoSnapCandidate> candidates,
    std::optional<std::uint64_t> previous, float hysteresis) noexcept
{
    const double margin = std::isfinite(hysteresis) ? std::clamp(double(hysteresis), 0.0, 1.0) : 0.0;
    const GizmoSnapCandidate* best = nullptr;
    const GizmoSnapCandidate* held = nullptr;
    double bestSq = 0.0;
    double heldSq = 0.0;
    for (const auto& candidate : candidates)
    {
        const auto& target = candidate.target;
        if (!target.position.IsFinite() || !ValidStep(target.radius)) continue;
        const double distanceSq = TargetDistanceSq(world, target);
        const double radius = target.radius;
        if (previous && *previous == candidate.id && margin > 0.0)
        {
            const double release = radius * (1.0 + margin);
            if (distanceSq <= release * release)
            {
                held = &candidate;
                heldSq = distanceSq;
            }
        }
        if (distanceSq > radius * radius) continue;
        if (!best || distanceSq < bestSq || (distanceSq == bestSq && candidate.id < best->id))
        {
            best = &candidate;
            bestSq = distanceSq;
        }
    }

    // A challenger must improve on the held distance by more than the margin.
    if (held && (!best || best == held ||
        std::sqrt(heldSq) - std::sqrt(bestSq) <= margin * held->target.radius))
        return held;
    return best;
}
} // namespace

std::optional<std::array<GizmoSnapCandidate, 3>> GizmoVertexSource::Candidates(
    const MeshSurfaceHit& hit, float radius) const noexcept
{
    if (!ValidStep(radius)) return std::nullopt;
    const auto corners = WorldCorners(*this, hit.triangleIndex);
    if (!corners) return std::nullopt;
    std::array<GizmoSnapCandidate, 3> result{};
    for (std::size_t i = 0; i < result.size(); ++i)
    {
        const auto& [index, point] = (*corners)[i];
        // Adjacent triangles share a target even if their winding differs.
        result[i] = {(std::uint64_t{instance} << 32) | index, {point, radius}};
    }
    return result;
}

std::optional<GizmoSurface> GizmoVertexSource::SurfaceAt(
    const ViewportRay& ray, const MeshSurfaceHit& hit) const noexcept
{
    if (!std::isfinite(hit.distance) || hit.distance < 0.f ||
        !hit.weights.IsFinite() || !ray.origin.IsFinite() || !ray.direction.IsFinite() ||
        std::fabs(ray.direction.LengthSq() - 1.f) > 1.e-4f) return std::nullopt;
    const auto corners = WorldCorners(*this, hit.triangleIndex);
    if (!corners) return std::nullopt;

    // Transform first so shear, reflection and non-uniform scale affect the
    // actual face. Widen before subtraction and products for large worlds.
    const auto& a = (*corners)[0].position;
    const auto& b = (*corners)[1].position;
    const auto& c = (*corners)[2].position;
    const double ux = double(b.x) - a.x, uy = double(b.y) - a.y, uz = double(b.z) - a.z;
    const double vx = double(c.x) - a.x, vy = double(c.y) - a.y, vz = double(c.z) - a.z;
    const auto n = UnitDirection(uy * vz - uz * vy, uz * vx - ux * vz, ux * vy - uy * vx);
    if (!n) return std::nullopt;
    const float facing = ray.direction.Dot(*n);
    if (!std::isfinite(facing) || std::fabs(facing) < 1.e-6f) return std::nullopt;
    const auto point = ray.PointAt(hit.distance);
    if (!point.IsFinite()) return std::nullopt;
    // A stale distance from a previous frame can place the pivot off the face.
    const double error = (double(point.x) - a.x) * n->x + (double(point.y) - a.y) * n->y +
                         (double(point.z) - a.z) * n->z;
    const double scale = 1.0 + hit.distance + std::hypot(ux, uy, uz) + std::hypot(vx, vy, vz) +
                         std::hypot(double(a.x), double(a.y), double(a.z));
    if (std::abs(error) > 32.0 * std::numeric_limits<float>::epsilon() * scale)
        return std::nullopt;
    // A coplanar hit from another triangle passes the plane test. Project
    // onto the largest normal component to avoid a poorly conditioned solve.
    const int axis = std::abs(n->x) >= std::abs(n->y) && std::abs(n->x) >= std::abs(n->z)
        ? 0 : (std::abs(n->y) >= std::abs(n->z) ? 1 : 2);
    const int i = (axis + 1) % 3;
    const int j = (axis + 2) % 3;
    const auto area = [i, j](Vec3 p, Vec3 q, Vec3 r)
    {
        return (double(q[i]) - p[i]) * (double(r[j]) - p[j]) -
               (double(q[j]) - p[j]) * (double(r[i]) - p[i]);
    };
    const double total = area(a, b, c);
    if (total == 0.0) return std::nullopt;
    constexpr double tolerance = 1.e-5;
    const double u = area(point, b, c) / total;
    const double v = area(a, point, c) / total;
    if (u < -tolerance || v < -tolerance || u + v > 1.0 + tolerance)
        return std::nullopt;
    return GizmoSurface{point, facing > 0.f ? -*n : *n};
}

std::optional<std::array<GizmoSnapCandidate, 3>> GizmoVertexSource::EdgeCandidates(
    const MeshSurfaceHit& hit, float radius, Vec3 pivot, GizmoEdgeMode mode) const noexcept
{
    if (!pivot.IsFinite() || mode > GizmoEdgeMode::Midpoint) return std::nullopt;
    const auto corners = Candidates(hit, radius);
    if (!corners) return std::nullopt;

    std::array<GizmoSnapCandidate, 3> edges{};
    bool any = false;
    for (std::size_t i = 0; i < edges.size(); ++i)
    {
        const auto& left = (*corners)[i];
        const auto& right = (*corners)[(i + 1) % edges.size()];
        // Canonical order keeps the ID and the arithmetic stable across faces.
        const auto& first = left.id < right.id ? left : right;
        const auto& last = left.id < right.id ? right : left;
        const auto& a = first.target.position;
        const auto& b = last.target.position;
        // Project in world space. Subtract in double before squaring so even
        // opposite finite float endpoints cannot overflow the denominator.
        const double x = double(b.x) - a.x;
        const double y = double(b.y) - a.y;
        const double z = double(b.z) - a.z;
        const double lengthSq = x * x + y * y + z * z;
        if (lengthSq == 0.0) continue;
        double t = 0.5;
        if (mode == GizmoEdgeMode::Nearest)
        {
            const double dot = (double(pivot.x) - a.x) * x + (double(pivot.y) - a.y) * y +
                               (double(pivot.z) - a.z) * z;
            t = std::clamp(dot / lengthSq, 0.0, 1.0);
        }
        const auto mix = [t](float u, float v)
        {
            return static_cast<float>(std::lerp(double(u), double(v), t));
        };
        const Vec3 point{mix(a.x, b.x), mix(a.y, b.y), mix(a.z, b.z)};
        const auto key = (first.id << 32) | static_cast<std::uint32_t>(last.id);
        edges[i] = {key, {point, radius}};
        any = true;
    }
    if (!any) return std::nullopt;
    return edges;
}

std::optional<Vec3> TransformGizmoSnap::SnapTranslation(
    Vec3 start, Vec3 delta, std::array<bool, 3> movable,
    std::span<const GizmoSnapCandidate> candidates, std::optional<std::uint64_t>* activeId) const noexcept
{
    const auto previous = activeId ? *activeId : std::optional<std::uint64_t>{};
    if (activeId) activeId->reset();
    if (!start.IsFinite() || !delta.IsFinite()) return std::nullopt;
    delta = ConstrainDelta(delta, movable);

    Vec3 world = start + delta;
    if (!world.IsFinite()) return std::nullopt;
    if (!enabled) return world;

    const auto* winner = PickCandidate(world, candidates, previous, hysteresis);
    const GizmoSnapTarget* target = nullptr;
    if (winner)
    {
        target = &winner->target;
        if (activeId) *activeId = winner->id;
    }
    else if (translationTarget && translationTarget->position.IsFinite() &&
             ValidStep(translationTarget->radius) &&
             TargetDistanceSq(world, *translationTarget) <=
                 double(translationTarget->radius) * translationTarget->radius)
    {
        target = &*translationTarget;
    }
    if (target)
    {
        Vec3 projected = target->position;
        for (int i = 0; i < 3; ++i)
            if (!movable[i]) projected[i] = start[i];
        return projected;
    }

    if (!ValidStep(translateStep)) return world;
    if (translationMode > GizmoTranslationSnap::DragIncrement) return std::nullopt;
    const bool relative = translationMode == GizmoTranslationSnap::DragIncrement;
    Vec3 base = relative ? start : gridOrigin;
    if (!base.IsFinite()) return std::nullopt;
    for (int i = 0; i < 3; ++i)
    {
        if (!movable[i]) continue;
        const double offset = relative ? double(delta[i]) : double(world[i]) - base[i];
        const double value = base[i] + Snap(offset, translateStep);
        if (!std::isfinite(value) || std::fabs(value) > (std::numeric_limits<float>::max)())
            return std::nullopt;
        world[i] = static_cast<float>(value);
    }
    return world;
}
} // namespace SagaEditor
