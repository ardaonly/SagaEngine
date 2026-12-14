// SPDX-License-Identifier: MPL-2.0
/// @file ViewportRayTests.cpp
/// @brief GoogleTest coverage for `ViewportRay` and gizmo handle hit-testing.

#include "SagaEditor/Viewport/GizmoHandle.h"
#include "SagaEditor/Viewport/ViewportCamera.h"
#include "SagaEditor/Viewport/ViewportRay.h"

#include "SagaEngine/Math/MathConstants.h"

#include <gtest/gtest.h>

#include <cmath>
#include <limits>
#include <string>

namespace
{

using namespace SagaEditor;
using SagaEngine::Math::Vec3;

constexpr float kEps = 1.0e-3f;

[[nodiscard]] bool VecApprox(const Vec3& a, const Vec3& b, float eps = kEps) noexcept
{
    return std::fabs(a.x - b.x) < eps &&
           std::fabs(a.y - b.y) < eps &&
           std::fabs(a.z - b.z) < eps;
}

// ─── ViewportRay ──────────────────────────────────────────────────────────────

TEST(ViewportRayTest, PointAtScalesDirection)
{
    ViewportRay r;
    r.origin    = Vec3{1.0f, 2.0f, 3.0f};
    r.direction = Vec3{0.0f, 0.0f, -1.0f};

    EXPECT_TRUE(VecApprox(r.PointAt(0.0f), Vec3{1.0f, 2.0f,  3.0f}));
    EXPECT_TRUE(VecApprox(r.PointAt(2.0f), Vec3{1.0f, 2.0f,  1.0f}));
}

TEST(ViewportRayTest, InvalidScreenPointUsesForward)
{
    ViewportCamera cam;
    cam.yawRadians = 0.5;
    for (auto mode : {ProjectionMode::Perspective, ProjectionMode::Orthographic})
    {
        cam.mode = mode;
        const auto ray = ScreenToWorldRay(cam, std::numeric_limits<float>::quiet_NaN(), 0, 800, 600);
        EXPECT_EQ(ray.origin, cam.GetPosition());
        EXPECT_TRUE(VecApprox(ray.direction, cam.GetForward()));
    }
}

TEST(ViewportRayTest, ScreenCenterPointsThroughCameraForward)
{
    ViewportCamera cam;
    cam.pivot       = Vec3{0.0f, 0.0f, 0.0f};
    cam.orbitRadius = 5.0f;

    const auto ray = ScreenToWorldRay(cam, 640.0f, 360.0f, 1280.0f, 720.0f);
    // Camera forward = -Z by default, ray direction must point along it.
    EXPECT_TRUE(VecApprox(ray.direction, cam.GetForward()));
    EXPECT_TRUE(VecApprox(ray.origin,    cam.GetPosition()));
}

TEST(ViewportRayTest, ScreenEdgesProduceDifferentDirections)
{
    ViewportCamera cam;
    const auto centre = ScreenToWorldRay(cam, 640.0f, 360.0f, 1280.0f, 720.0f);
    const auto left   = ScreenToWorldRay(cam,   0.0f, 360.0f, 1280.0f, 720.0f);
    const auto right  = ScreenToWorldRay(cam,1280.0f, 360.0f, 1280.0f, 720.0f);

    EXPECT_FALSE(VecApprox(centre.direction, left.direction));
    EXPECT_FALSE(VecApprox(centre.direction, right.direction));
    // Left and right rays are mirror images across the camera forward.
    EXPECT_NEAR(left.direction.x, -right.direction.x, kEps);
}

TEST(ViewportRayTest, DegenerateViewportProducesForwardRay)
{
    ViewportCamera cam;
    const auto ray = ScreenToWorldRay(cam, 0.0f, 0.0f, 0.0f, 0.0f);
    EXPECT_TRUE(VecApprox(ray.direction, cam.GetForward()));
    EXPECT_TRUE(VecApprox(ray.origin,    cam.GetPosition()));
}

TEST(ViewportRayTest, OrthoModeRayDirectionEqualsCameraForward)
{
    ViewportCamera cam;
    cam.SnapToAxis(AxisSnap::Front); // mode = Orthographic, forward = -Z
    const auto ray = ScreenToWorldRay(cam, 100.0f, 100.0f, 1000.0f, 1000.0f);
    EXPECT_TRUE(VecApprox(ray.direction, Vec3{0.0f, 0.0f, -1.0f}, 5.0e-3f));
}

// ─── Plane Intersection ───────────────────────────────────────────────────────

TEST(ViewportRayTest, RayHitsHorizontalGroundPlane)
{
    ViewportRay r;
    r.origin    = Vec3{0.0f, 5.0f, 0.0f};
    r.direction = Vec3{0.0f, -1.0f, 0.0f};

    const auto t = IntersectRayPlane(r, Vec3{0.0f, 0.0f, 0.0f},
                                        Vec3{0.0f, 1.0f, 0.0f});
    ASSERT_TRUE(t.has_value());
    EXPECT_NEAR(*t, 5.0f, kEps);
}

TEST(ViewportRayTest, RayParallelToPlaneReturnsNullopt)
{
    ViewportRay r;
    r.origin    = Vec3{0.0f, 5.0f, 0.0f};
    r.direction = Vec3{1.0f, 0.0f, 0.0f};
    EXPECT_FALSE(IntersectRayPlane(r, Vec3{}, Vec3{0.0f, 1.0f, 0.0f}).has_value());
}

TEST(ViewportRayTest, RayBehindPlaneReturnsNegativeT)
{
    ViewportRay r;
    r.origin    = Vec3{0.0f, -5.0f, 0.0f};
    r.direction = Vec3{0.0f, -1.0f, 0.0f};
    const auto t = IntersectRayPlane(r, Vec3{}, Vec3{0.0f, 1.0f, 0.0f});
    ASSERT_TRUE(t.has_value());
    EXPECT_LT(*t, 0.0f);
}

// ─── Sphere Intersection ──────────────────────────────────────────────────────

TEST(ViewportRayTest, RayHitsSphereInFront)
{
    ViewportRay r;
    r.origin    = Vec3{0.0f, 0.0f,  5.0f};
    r.direction = Vec3{0.0f, 0.0f, -1.0f};
    const auto t = IntersectRaySphere(r, Vec3{0.0f, 0.0f, 0.0f}, 1.0f);
    ASSERT_TRUE(t.has_value());
    EXPECT_NEAR(*t, 4.0f, kEps);
}

TEST(ViewportRayTest, RayMissesSphere)
{
    ViewportRay r;
    r.origin    = Vec3{0.0f, 5.0f,  5.0f};
    r.direction = Vec3{0.0f, 0.0f, -1.0f};
    EXPECT_FALSE(IntersectRaySphere(r, Vec3{0.0f, 0.0f, 0.0f}, 1.0f).has_value());
}

TEST(ViewportRayTest, RayInsideSphereReturnsFarHit)
{
    ViewportRay r;
    r.origin    = Vec3{0.0f, 0.0f, 0.0f};
    r.direction = Vec3{0.0f, 0.0f, -1.0f};
    const auto t = IntersectRaySphere(r, Vec3{0.0f, 0.0f, 0.0f}, 2.0f);
    ASSERT_TRUE(t.has_value());
    EXPECT_NEAR(*t, 2.0f, kEps);
}

TEST(ViewportRayTest, NonPositiveRadiusReturnsNullopt)
{
    ViewportRay r;
    r.origin    = Vec3{0.0f, 0.0f,  5.0f};
    r.direction = Vec3{0.0f, 0.0f, -1.0f};
    EXPECT_FALSE(IntersectRaySphere(r, Vec3{0.0f, 0.0f, 0.0f},  0.0f).has_value());
    EXPECT_FALSE(IntersectRaySphere(r, Vec3{0.0f, 0.0f, 0.0f}, -1.0f).has_value());
}

// ─── Ray ↔ Segment ────────────────────────────────────────────────────────────

TEST(ViewportRayTest, ClosestRayToSegmentParallelDirectionRejected)
{
    ViewportRay r;
    r.origin    = Vec3{0.0f, 1.0f, 0.0f};
    r.direction = Vec3{1.0f, 0.0f, 0.0f};
    EXPECT_FALSE(ClosestRayToSegment(r, Vec3{0.0f, 0.0f, 0.0f},
                                         Vec3{5.0f, 0.0f, 0.0f}).has_value());
}

TEST(ViewportRayTest, ClosestRayToSegmentMeasuresPerpendicularDistance)
{
    ViewportRay r;
    r.origin    = Vec3{0.0f, 1.0f,  5.0f};
    r.direction = Vec3{0.0f, 0.0f, -1.0f};

    const auto closest = ClosestRayToSegment(r, Vec3{-5.0f, 0.0f, 0.0f},
                                                Vec3{ 5.0f, 0.0f, 0.0f});
    ASSERT_TRUE(closest.has_value());
    // Ray runs through (0, 1, 0) when t=5; segment passes (0,0,0) at s=0.5.
    EXPECT_NEAR(closest->s, 0.5f, kEps);
    EXPECT_NEAR(closest->distSq, 1.0f, kEps);
}

TEST(ViewportRayTest, ClosestRayToSegmentClampsBeyondEndpoint)
{
    ViewportRay r;
    r.origin    = Vec3{10.0f, 1.0f,  5.0f};
    r.direction = Vec3{ 0.0f, 0.0f, -1.0f};

    const auto closest = ClosestRayToSegment(r, Vec3{-5.0f, 0.0f, 0.0f},
                                                Vec3{ 5.0f, 0.0f, 0.0f});
    ASSERT_TRUE(closest.has_value());
    // Closest segment point is the +X endpoint (s = 1).
    EXPECT_NEAR(closest->s, 1.0f, kEps);
}

// ─── Gizmo Hit-Test ───────────────────────────────────────────────────────────

TEST(GizmoHandleTest, IdsAreNonEmptyAndUnique)
{
    const GizmoHandle all[] = {
        GizmoHandle::AxisX, GizmoHandle::AxisY, GizmoHandle::AxisZ,
        GizmoHandle::PlaneXY, GizmoHandle::PlaneYZ, GizmoHandle::PlaneXZ,
        GizmoHandle::RotationX, GizmoHandle::RotationY, GizmoHandle::RotationZ,
        GizmoHandle::ScaleUniform,
    };
    EXPECT_EQ(std::string(GizmoHandleId(GizmoHandle::None)), "");

    std::string seen[std::size(all)];
    for (size_t i = 0; i < std::size(all); ++i)
    {
        seen[i] = GizmoHandleId(all[i]);
        EXPECT_FALSE(seen[i].empty());
        for (size_t j = 0; j < i; ++j)
        {
            EXPECT_NE(seen[i], seen[j]);
        }
    }
}

TEST(GizmoHandleTest, TranslateGizmoXAxisHit)
{
    GizmoHitConfig cfg;
    cfg.axisLength       = 1.0f;
    cfg.axisHitTolerance = 0.05f;

    ViewportRay r;
    r.origin    = Vec3{0.5f, 0.0f,  5.0f};
    r.direction = Vec3{0.0f, 0.0f, -1.0f};

    const auto hit = HitTestTranslateGizmo(r, Vec3{0.0f, 0.0f, 0.0f}, cfg);
    ASSERT_TRUE(hit.has_value());
    EXPECT_EQ(hit->handle, GizmoHandle::AxisX);
    EXPECT_GT(hit->rayT, 0.0f);
}

TEST(GizmoHandleTest, TranslateGizmoYAxisHit)
{
    GizmoHitConfig cfg;
    cfg.axisLength       = 1.0f;
    cfg.axisHitTolerance = 0.05f;

    ViewportRay r;
    r.origin    = Vec3{0.0f, 0.5f,  5.0f};
    r.direction = Vec3{0.0f, 0.0f, -1.0f};

    const auto hit = HitTestTranslateGizmo(r, Vec3{0.0f, 0.0f, 0.0f}, cfg);
    ASSERT_TRUE(hit.has_value());
    EXPECT_EQ(hit->handle, GizmoHandle::AxisY);
}

TEST(GizmoHandleTest, TranslateGizmoMissReturnsNullopt)
{
    GizmoHitConfig cfg;
    cfg.axisLength       = 1.0f;
    cfg.axisHitTolerance = 0.02f;
    cfg.planeHalfExtent  = 0.0f;
    cfg.planeHitTolerance = 0.0f;

    ViewportRay r;
    r.origin    = Vec3{ 5.0f, 5.0f,  5.0f};
    r.direction = Vec3{ 0.0f, 0.0f, -1.0f};
    EXPECT_FALSE(HitTestTranslateGizmo(r, Vec3{0.0f, 0.0f, 0.0f}, cfg).has_value());
}

TEST(GizmoHandleTest, TranslateGizmoBehindCameraRejected)
{
    GizmoHitConfig cfg;
    cfg.axisLength       = 1.0f;
    cfg.axisHitTolerance = 0.05f;
    cfg.planeHalfExtent  = 0.0f;
    cfg.planeHitTolerance = 0.0f;

    ViewportRay r;
    r.origin    = Vec3{0.5f, 0.0f, -5.0f}; // behind the gizmo on -Z
    r.direction = Vec3{0.0f, 0.0f, -1.0f}; // walking even further away
    EXPECT_FALSE(HitTestTranslateGizmo(r, Vec3{0.0f, 0.0f, 0.0f}, cfg).has_value());
}

TEST(GizmoHandleTest, TranslateGizmoPlaneXYHit)
{
    GizmoHitConfig cfg;
    cfg.axisLength        = 1.0f;
    cfg.planeHalfExtent   = 0.25f;
    cfg.axisHitTolerance  = 0.01f;
    cfg.planeHitTolerance = 0.01f;

    // Aim a ray straight down +Z direction's negative through the
    // middle of the XY plane handle (which spans X in [0, 0.5], Y in
    // [0, 0.5]).
    ViewportRay r;
    r.origin    = Vec3{0.25f, 0.25f,  5.0f};
    r.direction = Vec3{0.0f,  0.0f,  -1.0f};

    const auto hit = HitTestTranslateGizmo(r, Vec3{0.0f, 0.0f, 0.0f}, cfg);
    ASSERT_TRUE(hit.has_value());
    EXPECT_EQ(hit->handle, GizmoHandle::PlaneXY);
}

TEST(GizmoHandleTest, RotateGizmoZRingHit)
{
    GizmoHitConfig cfg;
    cfg.axisLength       = 1.0f;
    cfg.axisHitTolerance = 0.05f;

    // Ray running down -Z, crossing the Z=0 plane at radius 1 from
    // the gizmo origin → rotation-Z ring hit.
    ViewportRay r;
    r.origin    = Vec3{ 1.0f, 0.0f,  5.0f};
    r.direction = Vec3{ 0.0f, 0.0f, -1.0f};
    const auto hit = HitTestRotateGizmo(r, Vec3{0.0f, 0.0f, 0.0f}, cfg);
    ASSERT_TRUE(hit.has_value());
    EXPECT_EQ(hit->handle, GizmoHandle::RotationZ);
}

TEST(GizmoHandleTest, ScaleGizmoUniformCentreHit)
{
    GizmoHitConfig cfg;
    cfg.axisLength       = 1.0f;
    cfg.axisHitTolerance = 0.10f;

    // Ray pointed straight at the gizmo origin from along +Z hits
    // the uniform-scale sphere first.
    ViewportRay r;
    r.origin    = Vec3{0.0f, 0.0f,  5.0f};
    r.direction = Vec3{0.0f, 0.0f, -1.0f};
    const auto hit = HitTestScaleGizmo(r, Vec3{0.0f, 0.0f, 0.0f}, cfg);
    ASSERT_TRUE(hit.has_value());
    EXPECT_EQ(hit->handle, GizmoHandle::ScaleUniform);
}

TEST(GizmoHandleTest, ScaleGizmoFallsBackToAxisOnGrazingMiss)
{
    GizmoHitConfig cfg;
    cfg.axisLength       = 1.0f;
    cfg.axisHitTolerance = 0.05f;

    // A ray offset along +X cannot hit the uniform sphere (radius
    // ~0.075) but lies on the +X axis arrow.
    ViewportRay r;
    r.origin    = Vec3{0.5f, 0.0f,  5.0f};
    r.direction = Vec3{0.0f, 0.0f, -1.0f};
    const auto hit = HitTestScaleGizmo(r, Vec3{0.0f, 0.0f, 0.0f}, cfg);
    ASSERT_TRUE(hit.has_value());
    EXPECT_EQ(hit->handle, GizmoHandle::AxisX);
}

TEST(ViewportRayTest, MeshPicksClosestTriangleAndReusesScaledGeometry)
{
    const ViewportPickMesh mesh({{0,0,0},{1,0,0},{0,1,0},{0,0,1},{1,0,1},{0,1,1}},
                                {0,1,2, 3,4,5});
    SagaEngine::Math::Transform transform;
    transform.scale = {-2,3,4};
    const ViewportRay ray{{-.5f,.75f,10},{0,0,-1}};
    const auto hit = mesh.Intersect(ray, transform, 0, 100);
    ASSERT_TRUE(hit);
    EXPECT_EQ(hit->triangleIndex, 1u);
    EXPECT_FLOAT_EQ(hit->distance, 6);
    EXPECT_TRUE(VecApprox(hit->weights, {.5f,.25f,.25f}));
    EXPECT_FALSE(mesh.Intersect(ray, transform, 0, 5));
    const auto behind = mesh.Intersect(ray, transform, 7, 100);
    ASSERT_TRUE(behind);
    EXPECT_FLOAT_EQ(behind->distance, 10);
    EXPECT_FALSE(mesh.Intersect({{-1.5f,2.5f,10},{0,0,-1}}, transform, 0, 100));
    transform.scale.z = 0;
    const auto flattened = mesh.Intersect(ray, transform, 0, 100);
    ASSERT_TRUE(flattened);
    EXPECT_FLOAT_EQ(flattened->distance, 10);
}

TEST(ViewportRayTest, MeshTreeIsReusedAcrossRotatedMirroredAndFlatInstances)
{
    using SagaEngine::Math::Quat;
    using SagaEngine::Math::Transform;
    std::vector<Vec3> positions;
    std::vector<std::uint32_t> indices;
    for (std::uint32_t i = 0; i < 24; ++i)
    {
        const float z = float(i);
        positions.insert(positions.end(), {{0, 0, z}, {1, 0, z}, {0, 1, z}});
        indices.insert(indices.end(), {3 * i, 3 * i + 1, 3 * i + 2});
    }
    const ViewportPickMesh mesh(positions, indices);
    const Transform instance{{1, 3, -4}, Quat::FromEuler(0.2f, 0.7f, 0.1f), {-2, 3, 0.5f}};
    const ViewportRay ray{instance.TransformPoint({0.25f, 0.25f, 30}),
                          instance.TransformDirection(Vec3::Forward())};
    const auto hit = mesh.Intersect(ray, instance, 4.25f, 20);
    ASSERT_TRUE(hit);
    EXPECT_EQ(hit->triangleIndex, 21u);
    EXPECT_NEAR(hit->distance, 4.5f, 1e-4f);
    EXPECT_TRUE(VecApprox(hit->weights, {0.5f, 0.25f, 0.25f}));

    Transform flat;
    flat.scale.z = 0;
    const ViewportRay front{{0.25f, 0.25f, 30}, Vec3::Forward()};
    const auto planar = mesh.Intersect(front, flat, 30, 30);
    ASSERT_TRUE(planar);
    EXPECT_EQ(planar->triangleIndex, 0u);
    const auto original = mesh.Intersect(front, {}, 0, 30);
    ASSERT_TRUE(original);
    EXPECT_EQ(original->triangleIndex, 23u);
    EXPECT_EQ(original->distance, 7.f);
}

TEST(ViewportRayTest, PickingUsesTheRenderedShearedTriangleAndWorldRayDistance)
{
    const ViewportPickMesh mesh({{.9f,-.1f,0},{1.1f,-.1f,0},{1,.1f,0}}, {0,1,2});
    SagaEngine::Math::Transform parent, child;
    parent.scale = {2,1,1};
    child.rotation = SagaEngine::Math::Quat::FromAxisAngle({0,0,1}, .78539816f);
    const auto world = parent.CombineWith(child);
    const ViewportRay ray{{1.41421356f, .70710678f, 3}, {0,0,-1}};
    const auto hit = mesh.Intersect(ray, world, 0, 4);
    ASSERT_TRUE(hit);
    EXPECT_NEAR(hit->distance, 3, 1.e-5f);
    EXPECT_FALSE(mesh.Intersect(ray, world, 0, 2));
    EXPECT_FALSE(mesh.Intersect({{1.41421356f, 1.41421356f, 3}, {0,0,-1}}, world, 0, 4));
}

TEST(ViewportRayTest, PixelSweepAcrossDiagonalKeepsWorldPositionContinuous)
{
    const ViewportPickMesh mesh({{-1,-1,0},{1,-1,0},{1,1,0},{-1,1,0}}, {0,1,2, 0,2,3});
    ViewportCamera camera;
    camera.pivot = {};
    camera.pitchRadians = camera.yawRadians = 0;
    for (const auto mode : {ProjectionMode::Perspective, ProjectionMode::Orthographic})
    {
        camera.mode = mode;
        for (int x = 319; x <= 321; ++x)
        {
            const auto ray = ScreenToWorldRay(camera, float(x), 180, 640, 360);
            const auto hit = mesh.Intersect(ray, {}, 0, 100);
            ASSERT_TRUE(hit);
            EXPECT_EQ(hit->triangleIndex, x < 320 ? 1u : 0u);
            const auto point = ray.PointAt(hit->distance);
            EXPECT_NEAR(point.z, 0, kEps);
            const auto pixel = WorldToScreen(camera, point, 640, 360);
            ASSERT_TRUE(pixel);
            EXPECT_NEAR((*pixel)[0], float(x), kEps);
        }
    }
}

} // namespace
