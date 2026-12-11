// SPDX-License-Identifier: MPL-2.0
/// @file ViewportRay.cpp
/// @brief Implementation of viewport ray construction and intersection helpers.

#include "SagaEditor/Viewport/ViewportRay.h"

#include "SagaEngine/Math/SurfaceQueries.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace SagaEditor
{

namespace
{

// ─── Local Constants ──────────────────────────────────────────────────────────

/// Threshold below which a denominator is treated as zero. Calibrated
/// against single-precision floats; tighter epsilons start producing
/// false rejections under near-grazing rays.
constexpr float kRayEpsilon = 1.0e-6f;

using Vec3 = SagaEngine::Math::Vec3;

[[nodiscard]] inline Vec3 SafeNormalized(const Vec3& v, const Vec3& fallback) noexcept
{
    const float lenSq = v.LengthSq();
    if (lenSq < kRayEpsilon)
    {
        return fallback;
    }
    const float inv = 1.0f / std::sqrt(lenSq);
    return Vec3{ v.x * inv, v.y * inv, v.z * inv };
}

} // namespace

// ─── Screen-to-World Ray ──────────────────────────────────────────────────────

ViewportRay ScreenToWorldRay(const ViewportCamera& camera,
                             float                 pixelX,
                             float                 pixelY,
                             float                 viewportWidth,
                             float                 viewportHeight) noexcept
{
    ViewportRay ray;

    // Camera basis is recomputed on demand by the value type.
    const Vec3 fwd   = camera.GetForward();
    const Vec3 right = camera.GetRight();
    const Vec3 up    = camera.GetUp();
    const Vec3 pos   = camera.GetPosition();

    if (viewportWidth <= 0.0f || viewportHeight <= 0.0f)
    {
        // Degenerate viewport — return a ray that points straight ahead.
        ray.origin    = pos;
        ray.direction = SafeNormalized(fwd, Vec3{0.0f, 0.0f, -1.0f});
        return ray;
    }

    // Convert pixel coordinates to normalised device coordinates in
    // [-1, +1] with +X right and +Y up. The input convention is panel-
    // local with +Y down, so we flip Y on the way in.
    const float ndcX = (pixelX / viewportWidth)  * 2.0f - 1.0f;
    const float ndcY = 1.0f - (pixelY / viewportHeight) * 2.0f;

    const float aspect = viewportWidth / viewportHeight;

    if (camera.mode == ProjectionMode::Perspective)
    {
        // Camera-space direction at unit forward distance.
        const float halfFovY = camera.fovYRadians * 0.5f;
        const float tanFov   = std::tan(halfFovY);
        const float dx       = ndcX * tanFov * aspect;
        const float dy       = ndcY * tanFov;

        const Vec3 worldDir{
            right.x * dx + up.x * dy + fwd.x,
            right.y * dx + up.y * dy + fwd.y,
            right.z * dx + up.z * dy + fwd.z,
        };

        ray.origin    = pos;
        ray.direction = SafeNormalized(worldDir, fwd);
    }
    else
    {
        // Orthographic: every screen pixel maps to a world-space point
        // on the camera's near plane, and the ray direction equals the
        // camera forward.
        const float halfH = camera.orthoHalfHeight;
        const float halfW = halfH * aspect;
        const float ox    = ndcX * halfW;
        const float oy    = ndcY * halfH;

        const Vec3 origin{
            pos.x + right.x * ox + up.x * oy,
            pos.y + right.y * ox + up.y * oy,
            pos.z + right.z * ox + up.z * oy,
        };

        ray.origin    = origin;
        ray.direction = SafeNormalized(fwd, Vec3{0.0f, 0.0f, -1.0f});
    }

    return ray;
}

// ─── World-to-Screen ──────────────────────────────────────────────────────────

std::optional<std::array<float, 2>> WorldToScreen(const ViewportCamera& camera,
                                                  const Vec3&           point,
                                                  float                 viewportWidth,
                                                  float                 viewportHeight) noexcept
{
    if (viewportWidth <= 0.0f || viewportHeight <= 0.0f) return std::nullopt;
    const Vec3 offset = point - camera.GetPosition();
    const float depth = offset.Dot(camera.GetForward());
    const float aspect = viewportWidth / viewportHeight;
    float ndcX = 0.0f;
    float ndcY = 0.0f;
    if (camera.mode == ProjectionMode::Perspective)
    {
        if (depth <= camera.nearPlane) return std::nullopt;
        const float tanFov = std::tan(camera.fovYRadians * 0.5f);
        ndcX = offset.Dot(camera.GetRight()) / (depth * tanFov * aspect);
        ndcY = offset.Dot(camera.GetUp()) / (depth * tanFov);
    }
    else
    {
        ndcX = offset.Dot(camera.GetRight()) / (camera.orthoHalfHeight * aspect);
        ndcY = offset.Dot(camera.GetUp()) / camera.orthoHalfHeight;
    }
    return std::array<float, 2>{(ndcX + 1.0f) * 0.5f * viewportWidth,
                                (1.0f - ndcY) * 0.5f * viewportHeight};
}

// ─── Plane Intersection ───────────────────────────────────────────────────────

std::optional<float>
IntersectRayPlane(const ViewportRay& ray,
                  const Vec3&        planePoint,
                  const Vec3&        planeNormal) noexcept
{
    return SagaEngine::Math::LinePlaneParameter({ray.origin, ray.direction}, planePoint, planeNormal, kRayEpsilon);
}

// ─── Sphere Intersection ──────────────────────────────────────────────────────

std::optional<float>
IntersectRaySphere(const ViewportRay& ray,
                   const Vec3&        centre,
                   float              radius) noexcept
{
    if (!(radius > 0.0f))
    {
        return std::nullopt;
    }

    return SagaEngine::Math::IntersectUnitRaySphere({ray.origin, ray.direction}, centre, radius);
}

// ─── Closest Point Ray ↔ Segment ──────────────────────────────────────────────

std::optional<RaySegmentClosest>
ClosestRayToSegment(const ViewportRay& ray,
                    const Vec3&        a,
                    const Vec3&        b) noexcept
{
    const auto hit = SagaEngine::Math::ClosestLineSegment({ray.origin, ray.direction}, {a, b}, kRayEpsilon);
    if (!hit) return {};
    return RaySegmentClosest{hit->t, hit->s, hit->distSq};
}

ViewportPickMesh::ViewportPickMesh(std::vector<Vec3> positions, std::vector<std::uint32_t> indices)
    : positions_(std::move(positions)), indices_(std::move(indices))
{
    if (positions_.empty()) return;
    bounds_ = {positions_.front(), positions_.front()};
    for (const auto& p : positions_)
    {
        auto& lo = bounds_.min;
        auto& hi = bounds_.max;
        lo = {std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z)};
        hi = {std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z)};
    }
}

std::optional<MeshSurfaceHit> ViewportPickMesh::Intersect(const ViewportRay& viewRay,
    const SagaEngine::Math::Transform& transform, float minDistance, float maxDistance) const noexcept
{
    namespace Math = SagaEngine::Math;
    const auto origin = transform.InverseTransformPoint(viewRay.origin);
    const auto direction = transform.InverseTransformVector(viewRay.direction);
    const bool local = origin && direction;
    // Do not normalize the transformed direction: t stays in world-distance units.
    const Math::Ray3 ray = local ? Math::Ray3{*origin, *direction}
                                : Math::Ray3{viewRay.origin, viewRay.direction};
    if (local && !Math::IntersectRay(ray, bounds_, maxDistance)) return {};
    std::optional<MeshSurfaceHit> nearest;
    for (std::size_t i = 0; i + 2 < indices_.size(); i += 3)
    {
        const auto a = indices_[i], b = indices_[i + 1], c = indices_[i + 2];
        if (std::max({a, b, c}) >= positions_.size()) continue;
        Math::Triangle3 triangle{positions_[a], positions_[b], positions_[c]};
        // Singular scale can still leave a visible planar surface.
        if (!local)
            triangle = {transform.TransformPoint(triangle.a), transform.TransformPoint(triangle.b),
                        transform.TransformPoint(triangle.c)};
        const auto hit = Math::IntersectTriangle(ray, triangle);
        if (hit && hit->t >= minDistance && hit->t <= maxDistance &&
            (!nearest || hit->t < nearest->distance))
            nearest = MeshSurfaceHit{i / 3, hit->t, hit->weights};
    }
    return nearest;
}

} // namespace SagaEditor
