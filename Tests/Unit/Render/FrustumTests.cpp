// SPDX-License-Identifier: MPL-2.0
/// @file FrustumTests.cpp
/// @brief Frustum plane extraction and intersection tests.
///
/// Layer  : SagaEngine / Render / Scene
/// Purpose: The Gribb/Hartmann plane extraction and the sphere / AABB
///          tests are the CPU culling hot path. A subtle sign flip here
///          would silently drop every entity from view; these tests lock
///          behaviour down with hand-built matrices whose frustum shape
///          is easy to reason about.

#include "SagaEngine/Render/Scene/Camera.h"
#include "SagaEngine/Render/Scene/Frustum.h"
#include "SagaEngine/Render/Materials/TerrainMesh.h"

#include <gtest/gtest.h>

using SagaEngine::Render::Scene::Camera;
using SagaEngine::Render::Scene::Frustum;
using SagaEngine::Render::Scene::Plane;
using SagaEngine::Math::Mat4;
using SagaEngine::Math::Vec3;

// ─── Frustum primitive tests (hand-built unit cube) ───────────────────

namespace
{
/// Build the frustum corresponding to the clip-space unit cube
/// [-1, 1]^3. Planes have inward-facing normals: each plane passes
/// through ±1 on its axis.
Frustum UnitCubeFrustum() noexcept
{
    Frustum f{};
    // Left   x >= -1 : n = (+1, 0, 0), d = +1  (n·x + d >= 0 when x >= -1)
    f.planes[Frustum::Left  ] = {Vec3{ 1, 0, 0}, 1.0f};
    // Right  x <= +1 : n = (-1, 0, 0), d = +1
    f.planes[Frustum::Right ] = {Vec3{-1, 0, 0}, 1.0f};
    // Bottom y >= -1
    f.planes[Frustum::Bottom] = {Vec3{ 0, 1, 0}, 1.0f};
    // Top    y <= +1
    f.planes[Frustum::Top   ] = {Vec3{ 0,-1, 0}, 1.0f};
    // Near   z >= -1
    f.planes[Frustum::Near  ] = {Vec3{ 0, 0, 1}, 1.0f};
    // Far    z <= +1
    f.planes[Frustum::Far   ] = {Vec3{ 0, 0,-1}, 1.0f};
    return f;
}
} // namespace

TEST(Frustum, SphereAtOriginIsInside)
{
    const auto f = UnitCubeFrustum();
    EXPECT_TRUE(f.IntersectsSphere(Vec3{0, 0, 0}, 0.1f));
}

TEST(Frustum, SphereWellOutsideIsRejected)
{
    const auto f = UnitCubeFrustum();
    EXPECT_FALSE(f.IntersectsSphere(Vec3{5, 0, 0}, 0.1f));
    EXPECT_FALSE(f.IntersectsSphere(Vec3{0, -5, 0}, 0.4f));
}

TEST(Frustum, SphereStraddlingPlaneIsConservativelyInside)
{
    // Centre at x=1.5 is 0.5 outside the right plane (x<=1). Sphere with
    // radius 0.6 crosses the plane and must be treated as inside.
    const auto f = UnitCubeFrustum();
    EXPECT_TRUE(f.IntersectsSphere(Vec3{1.5f, 0, 0}, 0.6f));
    // Radius only 0.3 → fully outside, rejected.
    EXPECT_FALSE(f.IntersectsSphere(Vec3{1.5f, 0, 0}, 0.3f));
}

TEST(Frustum, SphereExactlyOnPlaneCountsAsInside)
{
    const auto f = UnitCubeFrustum();
    // Signed distance is zero on the plane — conservative test keeps it.
    EXPECT_TRUE(f.IntersectsSphere(Vec3{1.0f, 0, 0}, 0.0f));
}

TEST(Frustum, RotatedBoxUsesProjectedExtentAndKeepsTouchingFaces)
{
    const auto f = UnitCubeFrustum();
    SagaEngine::Math::Obb3 box{{2.f, 0, 0}, {1.f, 0.1f, 0.1f}};
    EXPECT_TRUE(f.IntersectsObb(box));
    box.axes = {Vec3::Up(), -Vec3::Right(), Vec3::Back()};
    EXPECT_FALSE(f.IntersectsObb(box));
    box.centre.x = 1.05f;
    EXPECT_TRUE(f.IntersectsObb(box));
    box.axes[0] = {};
    EXPECT_TRUE(f.IntersectsObb(box));
}

TEST(Frustum, AabbInsideAndOutside)
{
    const auto f = UnitCubeFrustum();
    // Fully inside.
    EXPECT_TRUE(f.IntersectsAabb(Vec3{-0.5f, -0.5f, -0.5f},
                                   Vec3{ 0.5f,  0.5f,  0.5f}));
    // Fully outside (entirely past +X).
    EXPECT_FALSE(f.IntersectsAabb(Vec3{2.0f, -0.5f, -0.5f},
                                    Vec3{3.0f,  0.5f,  0.5f}));
    // Overlap on +X — positive-vertex test keeps it.
    EXPECT_TRUE(f.IntersectsAabb(Vec3{0.5f, -0.5f, -0.5f},
                                   Vec3{2.0f,  0.5f,  0.5f}));
}

// ─── Camera plane extraction ──────────────────────────────────────────

TEST(CameraFrustum, IdentityViewProjExtractsUnitCube)
{
    Camera cam{};
    cam.view       = Mat4::Identity();
    cam.projection = Mat4::Identity();
    cam.RecomputeViewProj();
    cam.RecomputeFrustum();

    // Origin is inside.
    EXPECT_TRUE(cam.frustum.IntersectsSphere(Vec3{0, 0, 0}, 0.01f));
    // Points just outside each face are rejected when the sphere is tiny.
    EXPECT_FALSE(cam.frustum.IntersectsSphere(Vec3{ 1.2f, 0, 0}, 0.05f));
    EXPECT_FALSE(cam.frustum.IntersectsSphere(Vec3{-1.2f, 0, 0}, 0.05f));
    EXPECT_FALSE(cam.frustum.IntersectsSphere(Vec3{0,  1.2f, 0}, 0.05f));
    EXPECT_FALSE(cam.frustum.IntersectsSphere(Vec3{0, -1.2f, 0}, 0.05f));
    EXPECT_FALSE(cam.frustum.IntersectsSphere(Vec3{0, 0,  1.2f}, 0.05f));
    EXPECT_FALSE(cam.frustum.IntersectsSphere(Vec3{0, 0, -1.2f}, 0.05f));
}

TEST(CameraFrustum, RecomputeViewProjMultipliesPtimesV)
{
    Camera cam{};
    cam.view       = Mat4::Identity();
    cam.projection = Mat4::Identity();
    cam.RecomputeViewProj();
    for (int i = 0; i < 16; ++i)
    {
        const float expected = (i % 5 == 0) ? 1.0f : 0.0f;  // identity pattern
        EXPECT_FLOAT_EQ(cam.viewProj.data[i], expected);
    }
}

TEST(CameraFrustum, FrustumFollowsViewProjMutations)
{
    Camera cam{};
    cam.view       = Mat4::Identity();
    cam.projection = Mat4::Identity();
    cam.RecomputeViewProj();
    cam.RecomputeFrustum();
    EXPECT_TRUE(cam.frustum.IntersectsSphere(Vec3{0, 0, 0}, 0.01f));

    // Scale the projection so the frustum shrinks to [-0.5, 0.5]^3.
    // A "scale" matrix with diag (2,2,2,1) halves clip-space coverage.
    Mat4 scale = Mat4::Identity();
    scale.data[0]  = 2.0f;   // m00
    scale.data[5]  = 2.0f;   // m11
    scale.data[10] = 2.0f;   // m22
    cam.projection = scale;
    cam.RecomputeViewProj();
    cam.RecomputeFrustum();

    // A point that was inside the unit cube frustum (x=0.8) is now outside.
    EXPECT_FALSE(cam.frustum.IntersectsSphere(Vec3{0.8f, 0, 0}, 0.05f));
    // A point deeper inside the new frustum is still inside.
    EXPECT_TRUE (cam.frustum.IntersectsSphere(Vec3{0.1f, 0, 0}, 0.05f));
}

TEST(CameraFrustum, WorldViewAndCullingSurviveOriginChange)
{
    using namespace SagaEngine::Math;
    WorldOrigin origin{{1e12, 0, -1e12}};
    const Vec3d eye = origin.position + Vec3d{16.5, 0, -4};
    const WorldAabb inside{eye + Vec3d{0.5,0,0}, eye + Vec3d{0.75,0.5,0.5}};
    const WorldAabb outside{eye + Vec3d{1.25,0,0}, eye + Vec3d{1.5,0.5,0.5}};
    Camera camera;
    for (int frame = 0; frame < 2; ++frame)
    {
        if (frame) ASSERT_TRUE(RebaseNear(origin, eye, 8));
        ASSERT_TRUE(camera.SetWorldView(origin, eye, Quat::Identity()));
        const auto a = inside.ToLocal(origin), b = outside.ToLocal(origin);
        ASSERT_TRUE(a && b);
        EXPECT_TRUE(camera.frustum.IntersectsAabb(a->min, a->max));
        EXPECT_FALSE(camera.frustum.IntersectsAabb(b->min, b->max));
        EXPECT_EQ(camera.viewProj.TransformPoint(a->min), (Vec3{0.5f,0,0}));
    }
}

TEST(CameraFrustum, SeparateViewsAndInvalidInputs)
{
    using namespace SagaEngine::Math;
    const Vec3d eye{1.e9,0,-1.e9};
    Camera a, b;
    const Quat q = Quat::FromAxisAngle(Vec3::Up(), 0.75f);
    ASSERT_TRUE(a.SetWorldView({eye}, eye, q));
    ASSERT_TRUE(b.SetWorldView({eye + Vec3d{8,0,0}}, eye, q));
    const Vec3 forward = q.Rotate(Vec3::Forward());
    EXPECT_LT(a.view.TransformPoint(forward).DistanceTo(Vec3::Forward()), 1e-5f);
    EXPECT_LT(b.view.TransformPoint(b.position + forward).DistanceTo(Vec3::Forward()), 1e-5f);
    EXPECT_FALSE(b.SetWorldView({}, eye, {0,0,0,0}));
    EXPECT_EQ(b.position, (Vec3{-8,0,0}));
    EXPECT_EQ(a.position, Vec3::Zero());
}

TEST(CameraFrustum, AutoRebasePublishesOnlyValidFrames)
{
    using namespace SagaEngine::Math;
    Camera camera;
    WorldOrigin origin{};
    const Vec3d eye{1024000000.25,5,-1024000000};
    ASSERT_TRUE(camera.SetRebasedWorldView(origin,eye,Quat::Identity(),32));
    EXPECT_EQ(origin.generation,1u);
    EXPECT_EQ(camera.position,(Vec3{.25f,5,0}));
    ASSERT_TRUE(camera.SetRebasedWorldView(origin,eye,Quat::Identity(),32));
    EXPECT_EQ(origin.generation,1u);
    const auto next = eye + Vec3d{32,0,0};
    EXPECT_FALSE(camera.SetRebasedWorldView(origin,next,{0,0,0,0},32));
    EXPECT_FALSE(camera.SetRebasedWorldView(origin,next,Quat::Identity(),0));
    EXPECT_EQ(origin.generation,1u);
    EXPECT_EQ(camera.position,(Vec3{.25f,5,0}));
    ASSERT_TRUE(camera.SetRebasedWorldView(origin,next,Quat::Identity(),32));
    EXPECT_EQ(origin.generation,2u);
    const auto point = origin.ToLocal(next + Vec3d{.5,0,0});
    ASSERT_TRUE(point);
    EXPECT_EQ(camera.view.TransformPoint(*point),(Vec3{.5f,0,0}));
    origin.generation = UINT64_MAX;
    EXPECT_TRUE(camera.SetRebasedWorldView(origin,eye,Quat::Identity(),32));
    const auto boundary = eye - Vec3d{.25,0,0};
    EXPECT_FALSE(camera.SetRebasedWorldView(origin,boundary,Quat::Identity(),32));
}

TEST(TerrainMesh, AdjacentTilesShareWorldEdgesAndNormalsAcrossRebases)
{
    using namespace SagaEngine::Math;
    using SagaEngine::Render::TerrainMesh;
    FractalNoise field{871};
    const auto left = TerrainMesh::Build(field,{1023999968,-32,33,33,1,0,8},1);
    const auto right = TerrainMesh::Build(field,{1024000000,-32,33,33,1,0,8},2);
    ASSERT_TRUE(left && right);
    const auto& a = left->Asset().lods[0];
    const auto& b = right->Asset().lods[0];
    EXPECT_EQ(a.vertices.size(),1089u);
    EXPECT_EQ(a.indices.size(),6144u);
    WorldOrigin origin{};
    Camera camera;
    for (double offset : {-32., 0., 32.})
    {
        ASSERT_TRUE(camera.SetRebasedWorldView(origin,{1024000000.+offset,6,-16},Quat::Identity(),32));
        const auto l = origin.ToLocal(left->Anchor()), r = origin.ToLocal(right->Anchor());
        ASSERT_TRUE(l && r);
        for (int z = 0; z <= 32; ++z)
        {
            const auto& u = a.vertices[z*33+32];
            const auto& v = b.vertices[z*33];
            EXPECT_EQ(l->x + u.position.x, r->x + v.position.x);
            EXPECT_EQ(u.position.y,v.position.y);
            EXPECT_EQ(u.normal.x,v.normal.x);
            EXPECT_EQ(u.normal.y,v.normal.y);
            EXPECT_EQ(u.normal.z,v.normal.z);
            EXPECT_EQ(left->HeightAt(1024000000.,z-32),right->HeightAt(1024000000.,z-32));
        }
    }
}

TEST(TerrainMesh, HeightFollowsTheRenderedDiagonalAndRejectsInvalidCoordinates)
{
    using SagaEngine::Render::TerrainMesh;
    const auto tile = TerrainMesh::Build({42},{-1,2,2,2,2,10,30},9);
    ASSERT_TRUE(tile);
    const auto& lod = tile->Asset().lods[0];
    EXPECT_EQ(lod.indices,(std::vector<std::uint32_t>{0,2,1,1,2,3}));
    const auto y = [&](int n) { return double(lod.vertices[n].position.y); };
    EXPECT_EQ(tile->HeightAt(-1.5,4.5),float(.5*y(0)+.25*y(1)+.25*y(2)));
    EXPECT_EQ(tile->HeightAt(-.5,5.5),float(.5*y(3)+.25*y(1)+.25*y(2)));
    EXPECT_EQ(tile->HeightAt(0,6),float(y(3)));
    EXPECT_FALSE(tile->HeightAt(1,5));
    EXPECT_FALSE(tile->HeightAt(NAN,5));
    EXPECT_FALSE(TerrainMesh::Build({}, {0,0,1,2},1));
    EXPECT_FALSE(TerrainMesh::Build({}, {0,0,1026,1026},1));
    EXPECT_FALSE(TerrainMesh::Build({}, {0,0,2,2,0},1));
}

TEST(TerrainMesh, FractionalSpacingKeepsBothSidesOfASharedEdgeQueryable)
{
    using SagaEngine::Render::TerrainMesh;
    const auto left = TerrainMesh::Build({42},{0,-5,10,10,.1},1);
    const auto right = TerrainMesh::Build({42},{9,-5,10,10,.1},2);
    ASSERT_TRUE(left && right);
    const double edge = right->Anchor().x;
    ASSERT_TRUE(left->HeightAt(edge,.25));
    EXPECT_EQ(left->HeightAt(edge,.25),right->HeightAt(edge,.25));
    EXPECT_FALSE(left->HeightAt(std::nextafter(edge,1.),.25));
    EXPECT_FALSE(right->HeightAt(std::nextafter(edge,0.),.25));
}

TEST(TerrainMesh, SurfaceQueriesUseTheUploadedTrianglesAtLargeCoordinates)
{
    using SagaEngine::Render::TerrainMesh;
    const auto tile = TerrainMesh::Build({71},{1024000000,-1024000000,17,11,1,3,8},1);
    ASSERT_TRUE(tile);
    const auto& grid = tile->Surface();
    const auto& lod = tile->Asset().lods[0];
    for (std::size_t i = 0; i < lod.indices.size(); i += 3)
    {
        const auto a = lod.vertices[lod.indices[i]].position;
        const auto b = lod.vertices[lod.indices[i+1]].position;
        const auto c = lod.vertices[lod.indices[i+2]].position;
        const float x = (a.x+b.x+c.x)/3, z = (a.z+b.z+c.z)/3;
        const auto hit = grid.RaycastLocal({{x,16,z},{0,-1,0}});
        const auto sample = grid.Sample(tile->Anchor().x+x,tile->Anchor().z+z);
        ASSERT_TRUE(hit && sample);
        ASSERT_EQ(hit->triangleIndex,i/3);
        EXPECT_EQ(sample->triangleIndex,i/3);
        EXPECT_EQ(hit->normal,sample->normal);
        EXPECT_NEAR(16-hit->t,(a.y+b.y+c.y)/3,3e-6f);
        EXPECT_NEAR(16-hit->t,sample->height,3e-6f);
    }
}
