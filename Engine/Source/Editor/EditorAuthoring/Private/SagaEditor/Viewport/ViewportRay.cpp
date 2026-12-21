// SPDX-License-Identifier: MPL-2.0
/// @file ViewportRay.cpp
/// @brief Implementation of viewport ray construction and intersection helpers.

#include "SagaEditor/Viewport/ViewportRay.h"

#include "SagaEngine/Math/SurfaceQueries.h"

#include <cmath>
#include <limits>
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

constexpr float kMinRayLength = 1.0e-3f;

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
    const Vec3 forwardRay = fwd.TryNormalize(kMinRayLength).value_or(Vec3::Forward());
    const Vec3 right = camera.GetRight();
    const Vec3 up    = camera.GetUp();
    const Vec3 pos   = camera.GetPosition();

    if (viewportWidth <= 0.0f || viewportHeight <= 0.0f ||
        !std::isfinite(viewportWidth) || !std::isfinite(viewportHeight) ||
        !std::isfinite(pixelX) || !std::isfinite(pixelY))
    {
        // Degenerate viewport — return a ray that points straight ahead.
        ray.origin    = pos;
        ray.direction = forwardRay;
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
        ray.direction = worldDir.TryNormalize(kMinRayLength).value_or(forwardRay);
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
        ray.direction = forwardRay;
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

std::optional<SagaEngine::Math::Aabb3> ViewportWorldBounds(
    const SagaEngine::Math::Aabb3& local, const SagaEngine::Math::AffineTransform& world) noexcept
{
    const auto& lo = local.min;
    const auto& hi = local.max;
    if (!lo.IsFinite() || !hi.IsFinite() || lo.x > hi.x || lo.y > hi.y || lo.z > hi.z)
        return {};

    // Each column contributes independently, even under reflection and shear.
    using SagaEngine::Math::Min;
    using SagaEngine::Math::Max;
    const Vec3 x0 = world.xAxis * lo.x, x1 = world.xAxis * hi.x;
    const Vec3 y0 = world.yAxis * lo.y, y1 = world.yAxis * hi.y;
    const Vec3 z0 = world.zAxis * lo.z, z1 = world.zAxis * hi.z;
    const Vec3 lower = Min(x0, x1) + Min(y0, y1) + Min(z0, z1) + world.position;
    const Vec3 upper = Max(x0, x1) + Max(y0, y1) + Max(z0, z1) + world.position;

    // Bounds and triangle transforms may contract different multiply-adds.
    // Cover both rounding paths using the absolute terms before cancellation.
    // Only the broad phase grows. Placement still tests the original triangles.
    const auto magnitude = [](Vec3 v) { return Max(v, -v); };
    const Vec3 terms = Max(magnitude(x0), magnitude(x1)) + Max(magnitude(y0), magnitude(y1)) +
                       Max(magnitude(z0), magnitude(z1)) + magnitude(world.position);
    constexpr float slack = 8.f * std::numeric_limits<float>::epsilon();
    constexpr float tiny = 8.f * (std::numeric_limits<float>::min)();
    const Vec3 pad = terms * slack + Vec3{tiny, tiny, tiny};
    const SagaEngine::Math::Aabb3 result{lower - pad, upper + pad};
    if (!result.min.IsFinite() || !result.max.IsFinite()) return {};
    return result;
}

ViewportPickMesh::ViewportPickMesh(std::vector<Vec3> positions, std::vector<std::uint32_t> indices)
    : mesh_(std::move(positions), std::move(indices))
{
}

std::optional<MeshSurfaceHit> ViewportPickMesh::Intersect(const ViewportRay& viewRay,
    const SagaEngine::Math::AffineTransform& transform, float minDistance, float maxDistance) const noexcept
{
    const auto hit = mesh_.IntersectTransformed({viewRay.origin, viewRay.direction},
                                                transform, minDistance, maxDistance);
    if (!hit) return {};
    return MeshSurfaceHit{hit->triangleIndex, hit->t, hit->weights};
}

} // namespace SagaEditor
