// SPDX-License-Identifier: MPL-2.0

#include "SagaEditor/Gizmos/TransformGizmo.h"
#include "SagaEngine/Math/MathConstants.h"

#include <gtest/gtest.h>

#include <cmath>
#include <limits>

namespace
{
using SagaEditor::GizmoHandle;
using SagaEditor::GizmoMode;
using SagaEngine::Math::Transform;
using SagaEngine::Math::Vec3;

constexpr float kWidth = 800.0f;
constexpr float kHeight = 600.0f;

SagaEditor::ViewportCamera Camera()
{
    SagaEditor::ViewportCamera camera;
    camera.pivot = {0.0f, 0.0f, 0.0f};
    camera.orbitRadius = 10.0f;
    camera.yawRadians = 0.6;
    camera.pitchRadians = -0.5;
    return camera;
}

/// The mouse ray through the pixel where `point` appears.
SagaEditor::ViewportRay RayAt(const SagaEditor::ViewportCamera& camera, const Vec3& point)
{
    const auto pixel = SagaEditor::WorldToScreen(camera, point, kWidth, kHeight);
    EXPECT_TRUE(pixel.has_value());
    return SagaEditor::ScreenToWorldRay(camera, (*pixel)[0], (*pixel)[1], kWidth, kHeight);
}

SagaEditor::SceneTransformReadModel Identity() { return {}; }
}

TEST(TransformGizmoTests, WorldToScreenInvertsScreenToWorldRay)
{
    const auto camera = Camera();
    const auto ray = SagaEditor::ScreenToWorldRay(camera, 310.0f, 190.0f, kWidth, kHeight);
    const auto pixel = SagaEditor::WorldToScreen(camera, ray.PointAt(7.0f), kWidth, kHeight);
    ASSERT_TRUE(pixel.has_value());
    EXPECT_NEAR((*pixel)[0], 310.0f, 0.05f);
    EXPECT_NEAR((*pixel)[1], 190.0f, 0.05f);
    EXPECT_FALSE(SagaEditor::WorldToScreen(camera, camera.GetPosition() - camera.GetForward(),
                                           kWidth, kHeight).has_value());
}

TEST(TransformGizmoTests, MoveHandleFollowsTheMouseAndSnapsToTheGrid)
{
    const auto camera = Camera();
    const auto config = SagaEditor::TransformGizmo::ConfigFor(camera, {}, kHeight);
    const float grab = config.axisLength * 0.7f;
    SagaEditor::TransformGizmo gizmo;
    ASSERT_TRUE(gizmo.BeginDrag(RayAt(camera, {grab, 0.0f, 0.0f}), Transform{}, Identity(), config));
    EXPECT_EQ(gizmo.ActiveHandle(), GizmoHandle::AxisX);

    auto moved = gizmo.UpdateDrag(RayAt(camera, {grab + 2.2f, 0.0f, 0.0f}), {});
    ASSERT_TRUE(moved.has_value());
    EXPECT_NEAR(moved->position[0], 2.2, 1.0e-3);
    EXPECT_NEAR(moved->position[1], 0.0, 1.0e-4);
    EXPECT_NEAR(moved->position[2], 0.0, 1.0e-4);

    SagaEditor::TransformGizmoSnap snap;
    snap.enabled = true;
    moved = gizmo.UpdateDrag(RayAt(camera, {grab + 2.2f, 0.0f, 0.0f}), snap);
    ASSERT_TRUE(moved.has_value());
    EXPECT_DOUBLE_EQ(moved->position[0], 2.0);
    gizmo.EndDrag();
    EXPECT_FALSE(gizmo.IsDragging());
}

TEST(TransformGizmoTests, OffsetGridSnapsOnlyTheMovablePlane)
{
    SagaEditor::TransformGizmoSnap snap;
    snap.enabled = true;
    snap.translateStep = 0.5f;
    snap.gridOrigin = {0.125f, 0.0f, -0.125f};
    const auto result = snap.SnapTranslation({0, 2.125f, 0}, {0.9f, 8, -0.9f}, {true, false, true});
    ASSERT_TRUE(result);
    EXPECT_FLOAT_EQ(result->x, 1.125f);
    EXPECT_FLOAT_EQ(result->y, 2.125f);
    EXPECT_FLOAT_EQ(result->z, -1.125f);
}

TEST(TransformGizmoTests, DragIncrementsKeepTheOriginalOffsetWithoutAccumulating)
{
    const auto camera = Camera();
    Transform parent;
    parent.position = {0.125f, 0, 0};
    parent.scale = {-2, 1, 1};
    const auto config = SagaEditor::TransformGizmo::ConfigFor(camera, parent.position, kHeight);
    const float grab = parent.position.x + config.axisLength * 0.7f;
    SagaEditor::TransformGizmo gizmo;
    ASSERT_TRUE(gizmo.BeginDrag(RayAt(camera, {grab, 0, 0}), parent, Identity(), config));
    ASSERT_EQ(gizmo.ActiveHandle(), GizmoHandle::AxisX);
    SagaEditor::TransformGizmoSnap snap;
    snap.enabled = true;
    snap.translationMode = SagaEditor::GizmoTranslationSnap::DragIncrement;
    for (const float dx : {0.31f, 0.42f, 0.31f})
    {
        const auto moved = gizmo.UpdateDrag(RayAt(camera, {grab + dx, 0, 0}), snap);
        ASSERT_TRUE(moved);
        EXPECT_NEAR(moved->position[0], -0.25, 1.e-5);
    }
    const auto back = gizmo.UpdateDrag(RayAt(camera, {grab, 0, 0}), snap);
    ASSERT_TRUE(back);
    EXPECT_NEAR(back->position[0], 0.0, 1.e-5);
}

TEST(TransformGizmoTests, TargetWinsAtRadiusBoundaryAndRespectsLockedAxes)
{
    SagaEditor::TransformGizmoSnap snap;
    snap.enabled = true;
    snap.translationTarget = SagaEditor::GizmoSnapTarget{{0.375f, 3.125f, 0}, 0.125f};
    const Vec3 start{0, 3, 0};
    const auto hit = snap.SnapTranslation(start, {0.375f, 0, 0}, {true, false, false});
    ASSERT_TRUE(hit);
    EXPECT_FLOAT_EQ(hit->x, 0.375f);
    EXPECT_FLOAT_EQ(hit->y, 3.f);
    snap.translationTarget->position.y = 8.f;
    const auto miss = snap.SnapTranslation(start, {0.375f, 0, 0}, {true, false, false});
    ASSERT_TRUE(miss);
    EXPECT_FLOAT_EQ(miss->x, 0.5f);
}

TEST(TransformGizmoTests, MovingTargetDoesNotLatchOrChangeTheDragOrigin)
{
    const auto camera = Camera();
    const auto config = SagaEditor::TransformGizmo::ConfigFor(camera, {}, kHeight);
    const float grab = config.axisLength * 0.7f;
    SagaEditor::TransformGizmo gizmo;
    ASSERT_TRUE(gizmo.BeginDrag(RayAt(camera, {grab, 0, 0}), Transform{}, Identity(), config));
    ASSERT_EQ(gizmo.ActiveHandle(), GizmoHandle::AxisX);
    SagaEditor::TransformGizmoSnap snap;
    snap.enabled = true;
    snap.translateStep = 0.f;
    snap.translationTarget = SagaEditor::GizmoSnapTarget{{0.625f, 0, 0}, 0.1f};
    const auto ray = RayAt(camera, {grab + 0.6f, 0, 0});
    const auto hit = gizmo.UpdateDrag(ray, snap);
    ASSERT_TRUE(hit);
    EXPECT_NEAR(hit->position[0], 0.625, 1.e-5);
    snap.translationTarget.reset();
    const auto unsnapped = gizmo.UpdateDrag(ray, snap);
    ASSERT_TRUE(unsnapped);
    EXPECT_NEAR(unsnapped->position[0], 0.6, 1.e-3);
}

TEST(TransformGizmoTests, DisabledSnapAndInvalidSettingsCannotInjectNonFiniteValues)
{
    const float inf = std::numeric_limits<float>::infinity();
    SagaEditor::TransformGizmoSnap snap;
    snap.translationTarget = SagaEditor::GizmoSnapTarget{{1, 0, 0}, 1.f};
    const auto unsnapped = snap.SnapTranslation({}, {0.75f, 0, 0});
    ASSERT_TRUE(unsnapped);
    EXPECT_FLOAT_EQ(unsnapped->x, 0.75f);
    snap.enabled = true;
    snap.translationTarget->radius = inf;
    snap.translateStep = inf;
    const auto skipped = snap.SnapTranslation({}, {0.75f, 0, 0});
    ASSERT_TRUE(skipped);
    EXPECT_FLOAT_EQ(skipped->x, 0.75f);
    snap.translateStep = 0.5f;
    snap.gridOrigin.x = inf;
    EXPECT_FALSE(snap.SnapTranslation({}, {0.75f, 0, 0}));
    EXPECT_FALSE(snap.SnapTranslation({}, {inf, 0, 0}));
}

TEST(TransformGizmoTests, ScaleSnapPreservesTheSignNearZero)
{
    const auto camera = Camera();
    const auto config = SagaEditor::TransformGizmo::ConfigFor(camera, {}, kHeight);
    const float grab = config.axisLength * 0.6f;
    SagaEditor::TransformGizmo gizmo;
    gizmo.SetMode(GizmoMode::Scale);
    ASSERT_TRUE(gizmo.BeginDrag(RayAt(camera, {grab, 0, 0}), Transform{}, Identity(), config));
    ASSERT_EQ(gizmo.ActiveHandle(), GizmoHandle::AxisX);
    SagaEditor::TransformGizmoSnap snap;
    snap.enabled = true;
    const auto moved = gizmo.UpdateDrag(RayAt(camera, {-0.02f * grab, 0, 0}), snap);
    ASSERT_TRUE(moved);
    EXPECT_NEAR(moved->scale[0], -0.001, 1.e-7);
}

namespace
{
using Candidate = SagaEditor::GizmoSnapCandidate;

Candidate Point(std::uint64_t id, float x, float radius = 1.f)
{
    return {id, {{x, 0.f, 0.f}, radius}};
}

SagaEditor::TransformGizmoSnap MagneticSnap()
{
    SagaEditor::TransformGizmoSnap snap;
    snap.enabled = true;
    snap.translateStep = 0.f;
    snap.hysteresis = 0.25f;
    return snap;
}

constexpr std::array<bool, 3> kMoveX{true, false, false};
}

TEST(TransformGizmoTests, CandidateDistanceWinsAndEqualDistancesUseStableIds)
{
    auto snap = MagneticSnap();
    std::optional<std::uint64_t> id;
    const Candidate first[] = {Point(9, -0.5f), Point(0, 0.5f)};
    const Candidate reversed[] = {first[1], first[0]};
    const auto a = snap.SnapTranslation({}, {}, kMoveX, first, &id);
    ASSERT_TRUE(a);
    EXPECT_FLOAT_EQ(a->x, 0.5f);
    EXPECT_EQ(id, 0u);
    id.reset();
    const auto b = snap.SnapTranslation({}, {}, kMoveX, reversed, &id);
    ASSERT_TRUE(b);
    EXPECT_FLOAT_EQ(b->x, 0.5f);
    EXPECT_EQ(id, 0u);
    snap.hysteresis = 0.f;
    const auto closer = snap.SnapTranslation({}, {-0.01f, 0, 0}, kMoveX, reversed, &id);
    ASSERT_TRUE(closer);
    EXPECT_FLOAT_EQ(closer->x, -0.5f);
    EXPECT_EQ(id, 9u);
}

TEST(TransformGizmoTests, HysteresisSuppressesJitterAndAllowsDeliberateSwitches)
{
    const auto snap = MagneticSnap();
    std::optional<std::uint64_t> id;
    const Candidate a[] = {Point(8, 0), Point(1, 1)};
    const Candidate b[] = {a[1], a[0]};
    ASSERT_TRUE(snap.SnapTranslation({}, {0.3f, 0, 0}, kMoveX, a, &id));
    EXPECT_EQ(id, 8u);
    for (float x : {0.51f, 0.49f, 0.55f, 0.625f})
    {
        const auto position = snap.SnapTranslation({}, {x, 0, 0}, kMoveX, b, &id);
        ASSERT_TRUE(position);
        EXPECT_FLOAT_EQ(position->x, 0.f);
        EXPECT_EQ(id, 8u);
    }
    ASSERT_TRUE(snap.SnapTranslation({}, {0.7f, 0, 0}, kMoveX, a, &id));
    EXPECT_EQ(id, 1u);
}

TEST(TransformGizmoTests, ExtendedRadiusOnlyAppliesAfterAcquisition)
{
    const auto snap = MagneticSnap();
    std::optional<std::uint64_t> id;
    const Candidate points[] = {Point(3, 0)};
    ASSERT_TRUE(snap.SnapTranslation({}, {1.125f, 0, 0}, kMoveX, points, &id));
    EXPECT_FALSE(id);
    ASSERT_TRUE(snap.SnapTranslation({}, {1, 0, 0}, kMoveX, points, &id));
    EXPECT_EQ(id, 3u);
    const auto held = snap.SnapTranslation({}, {1.25f, 0, 0}, kMoveX, points, &id);
    ASSERT_TRUE(held);
    EXPECT_FLOAT_EQ(held->x, 0.f);
    const auto freeMove = snap.SnapTranslation({}, {1.26f, 0, 0}, kMoveX, points, &id);
    ASSERT_TRUE(freeMove);
    EXPECT_FLOAT_EQ(freeMove->x, 1.26f);
    EXPECT_FALSE(id);
}

TEST(TransformGizmoTests, MissingCandidateFallsBackToLegacyTargetThenGrid)
{
    auto snap = MagneticSnap();
    snap.translateStep = 0.5f;
    snap.translationTarget = SagaEditor::GizmoSnapTarget{{0.375f, 0, 0}, 1.f};
    std::optional<std::uint64_t> id;
    const Candidate points[] = {Point(4, 0.25f)};
    const Vec3 delta{0.4f, 0, 0};
    const auto first = snap.SnapTranslation({}, delta, kMoveX, points, &id);
    ASSERT_TRUE(first);
    EXPECT_FLOAT_EQ(first->x, 0.25f);
    EXPECT_EQ(id, 4u);
    const auto single = snap.SnapTranslation({}, delta, kMoveX, {}, &id);
    ASSERT_TRUE(single);
    EXPECT_FLOAT_EQ(single->x, 0.375f);
    EXPECT_FALSE(id);
    snap.translationTarget.reset();
    const auto grid = snap.SnapTranslation({}, delta, kMoveX, {}, &id);
    ASSERT_TRUE(grid);
    EXPECT_FLOAT_EQ(grid->x, 0.5f);
}

TEST(TransformGizmoTests, InvalidTargetsAreIgnoredAndLockedAxesStayFixed)
{
    const auto snap = MagneticSnap();
    const float inf = std::numeric_limits<float>::infinity();
    const Candidate points[] = {Point(1, 0, inf), Point(2, inf), Point(3, 0, -1),
                                {4, {{0, 5, 0}, 1}}, {5, {{0.25f, 0.125f, 0}, 1}}};
    std::optional<std::uint64_t> id = 1;
    const auto result = snap.SnapTranslation({}, {0, 5, 0}, kMoveX, points, &id);
    ASSERT_TRUE(result);
    EXPECT_EQ(id, 5u);
    EXPECT_FLOAT_EQ(result->x, 0.25f);
    EXPECT_FLOAT_EQ(result->y, 0.f);
    EXPECT_FALSE(snap.SnapTranslation({}, {inf, 0, 0}, kMoveX, points, &id));
    EXPECT_FALSE(id);
}

TEST(TransformGizmoTests, DragTracksCurrentPositionAndClearsOnDisableOrEnd)
{
    const auto camera = Camera();
    const auto config = SagaEditor::TransformGizmo::ConfigFor(camera, {}, kHeight);
    const float grab = config.axisLength * 0.7f;
    SagaEditor::TransformGizmo gizmo;
    const auto start = RayAt(camera, {grab, 0, 0});
    ASSERT_TRUE(gizmo.BeginDrag(start, Transform{}, Identity(), config));
    ASSERT_EQ(gizmo.ActiveHandle(), GizmoHandle::AxisX);
    const auto ray = RayAt(camera, {grab + 0.4f, 0, 0});
    auto snap = MagneticSnap();
    Candidate points[] = {Point(17, 0.25f)};
    ASSERT_TRUE(gizmo.UpdateDrag(ray, snap, points));
    EXPECT_EQ(gizmo.ActiveSnapId(), 17u);
    points[0] = Point(17, 0.5f);
    const auto moved = gizmo.UpdateDrag(ray, snap, points);
    ASSERT_TRUE(moved);
    EXPECT_NEAR(moved->position[0], 0.5, 1.e-5);
    snap.enabled = false;
    ASSERT_TRUE(gizmo.UpdateDrag(ray, snap, points));
    EXPECT_FALSE(gizmo.ActiveSnapId());
    snap.enabled = true;
    ASSERT_TRUE(gizmo.UpdateDrag(ray, snap, points));
    ASSERT_TRUE(gizmo.ActiveSnapId());
    ASSERT_TRUE(gizmo.UpdateDrag(ray, snap));
    EXPECT_FALSE(gizmo.ActiveSnapId());
    ASSERT_TRUE(gizmo.UpdateDrag(ray, snap, points));
    gizmo.EndDrag();
    EXPECT_FALSE(gizmo.ActiveSnapId());
    ASSERT_TRUE(gizmo.BeginDrag(start, Transform{}, Identity(), config));
    EXPECT_FALSE(gizmo.ActiveSnapId());
}

namespace
{
using SagaEditor::ViewportPickMesh;
using SagaEditor::ViewportRay;

constexpr float kVertexRadius = 0.25f;
constexpr std::uint32_t kInstance = 7u;

const std::vector<Vec3> kCorners{{0, 0, 0}, {2, 0, 0}, {0, 2, 0}, {2, 2, 0}};
const std::vector<std::uint32_t> kFaces{0, 1, 2, 2, 1, 3};

ViewportRay DownRay(float x, float y)
{
    return {{x, y, 5.f}, {0, 0, -1.f}};
}
}

TEST(TransformGizmoTests, PickedFacesKeepSharedVertexIdsAcrossTriangleBoundaries)
{
    const ViewportPickMesh mesh(kCorners, kFaces);
    const auto left = mesh.Intersect(DownRay(0.5f, 0.5f), Transform{}, 0.f, 10.f);
    const auto right = mesh.Intersect(DownRay(1.5f, 1.5f), Transform{}, 0.f, 10.f);
    ASSERT_TRUE(left);
    ASSERT_TRUE(right);
    ASSERT_NE(left->triangleIndex, right->triangleIndex);
    const SagaEditor::GizmoVertexSource source{kCorners, kFaces, Transform{}, kInstance};
    const auto first = source.Candidates(*left, kVertexRadius);
    const auto second = source.Candidates(*right, kVertexRadius);
    ASSERT_TRUE(first);
    ASSERT_TRUE(second);
    auto snap = MagneticSnap();
    std::optional<std::uint64_t> id;
    const auto a = snap.SnapTranslation({}, {1.9f, 0, 0}, kMoveX, *first, &id);
    ASSERT_TRUE(a);
    ASSERT_TRUE(id);
    EXPECT_FLOAT_EQ(a->x, 2.f);
    const auto previous = id;
    // Outside the normal radius but inside the hold radius on the next face.
    const auto b = snap.SnapTranslation({}, {2.28f, 0, 0}, kMoveX, *second, &id);
    ASSERT_TRUE(b);
    EXPECT_EQ(id, previous);
    EXPECT_FLOAT_EQ(b->x, 2.f);
}

TEST(TransformGizmoTests, PickedVertexMovesPivotAndMissingFaceRestoresGrid)
{
    const ViewportPickMesh mesh(kCorners, kFaces);
    Transform world;
    world.position = {0.375f, 0.f, 0.f};
    const auto hit = mesh.Intersect(DownRay(0.5f, 0.1f), world, 0.f, 10.f);
    ASSERT_TRUE(hit);
    const auto camera = Camera();
    const auto config = SagaEditor::TransformGizmo::ConfigFor(camera, {}, kHeight);
    const float grab = config.axisLength * 0.7f;
    SagaEditor::TransformGizmo gizmo;
    ASSERT_TRUE(gizmo.BeginDrag(RayAt(camera, {grab, 0, 0}), Transform{}, Identity(), config));
    ASSERT_EQ(gizmo.ActiveHandle(), GizmoHandle::AxisX);
    const auto drag = RayAt(camera, {grab + 0.4f, 0, 0});
    auto snap = MagneticSnap();
    snap.translateStep = 0.5f;
    const SagaEditor::GizmoVertexSource source{kCorners, kFaces, world, kInstance};
    const auto moved = gizmo.UpdateVertexDrag(drag, snap, source, hit, kVertexRadius);
    ASSERT_TRUE(moved);
    EXPECT_NEAR(moved->position[0], 0.375, 1.e-5);
    EXPECT_TRUE(gizmo.ActiveSnapId());
    const auto miss = mesh.Intersect(DownRay(8.f, 8.f), world, 0.f, 10.f);
    ASSERT_FALSE(miss);
    const auto grid = gizmo.UpdateVertexDrag(drag, snap, source, miss, kVertexRadius);
    ASSERT_TRUE(grid);
    EXPECT_NEAR(grid->position[0], 0.5, 1.e-5);
    EXPECT_FALSE(gizmo.ActiveSnapId());
}

TEST(TransformGizmoTests, VertexIdsSeparateInstancesAndFollowWorldTransforms)
{
    const SagaEditor::MeshSurfaceHit hit{1, 2.f, {0.25f, 0.25f, 0.5f}};
    Transform root, child;
    root.position = {5, 7, 11};
    root.scale = {-2, 3, 0.5f};
    child.rotation = SagaEngine::Math::Quat::FromAxisAngle({0, 0, 1}, 0.78539816f);
    child.position = {3, -1, 0};
    SagaEditor::GizmoVertexSource source{kCorners, kFaces, root.CombineWith(child), kInstance};
    const auto first = source.Candidates(hit, kVertexRadius);
    ASSERT_TRUE(first);
    const Vec3 expected = root.TransformPoint(child.TransformPoint(kCorners[3]));
    const auto& target = (*first)[2].target;
    EXPECT_NEAR(target.position.x, expected.x, 1.e-5f);
    EXPECT_NEAR(target.position.y, expected.y, 1.e-5f);
    EXPECT_NEAR(target.position.z, expected.z, 1.e-5f);
    EXPECT_FLOAT_EQ(target.radius, kVertexRadius);

    source.world = Transform{};
    const auto moved = source.Candidates(hit, kVertexRadius);
    ASSERT_TRUE(moved);
    EXPECT_EQ((*moved)[2].id, (*first)[2].id);
    EXPECT_FLOAT_EQ((*moved)[2].target.position.x, 2.f);
    source.instance = 0xffffffffu;
    const auto other = source.Candidates(hit, kVertexRadius);
    ASSERT_TRUE(other);
    EXPECT_NE((*other)[2].id, (*first)[2].id);
}

TEST(TransformGizmoTests, RejectsBadVertexRangesBeforeReadingCorners)
{
    SagaEditor::GizmoVertexSource source{kCorners, kFaces, Transform{}, kInstance};
    SagaEditor::MeshSurfaceHit hit{};
    hit.triangleIndex = (std::numeric_limits<std::size_t>::max)();
    EXPECT_FALSE(source.Candidates(hit, 1.f));
    hit.triangleIndex = 2;
    EXPECT_FALSE(source.Candidates(hit, 1.f));
    hit.triangleIndex = 0;
    const std::uint32_t outside[]{0, 1, 4};
    source.indices = outside;
    EXPECT_FALSE(source.Candidates(hit, 1.f));
    const std::uint32_t repeated[]{0, 1, 0};
    source.indices = repeated;
    EXPECT_FALSE(source.Candidates(hit, 1.f));
    source.indices = std::span<const std::uint32_t>{kFaces}.first(4);
    EXPECT_FALSE(source.Candidates(hit, 1.f));
    source.indices = {};
    EXPECT_FALSE(source.Candidates(hit, 1.f));
}

TEST(TransformGizmoTests, BadRadiusOrNonfiniteCornerCannotProducePartialTargets)
{
    auto positions = kCorners;
    const auto inf = std::numeric_limits<float>::infinity();
    const SagaEditor::GizmoVertexSource source{positions, kFaces, Transform{}, kInstance};
    const SagaEditor::MeshSurfaceHit hit{};
    EXPECT_FALSE(source.Candidates(hit, 0.f));
    EXPECT_FALSE(source.Candidates(hit, -1.f));
    EXPECT_FALSE(source.Candidates(hit, inf));
    EXPECT_FALSE(source.Candidates(hit, std::numeric_limits<float>::quiet_NaN()));
    positions[2].x = inf;
    EXPECT_FALSE(source.Candidates(hit, 1.f));
    positions[2].x = 0.f;
    positions[3].y = inf;
    EXPECT_TRUE(source.Candidates(hit, 1.f)); // An unrelated triangle is not inspected.
}

TEST(TransformGizmoTests, MeshHitResolvesOriginalIndicesAfterBvhPartitioning)
{
    std::vector<Vec3> positions;
    std::vector<std::uint32_t> indices;
    // Deliberately alternate spatial order. BVH leaf order is not a face ID.
    for (std::uint32_t i = 0; i < 32; ++i)
    {
        const float x = 3.f * static_cast<float>((i * 13u) % 32u);
        positions.push_back({x, 0, 0});
        positions.push_back({x + 1.f, 0, 0});
        positions.push_back({x, 1, 0});
        indices.insert(indices.end(), {3u * i, 3u * i + 1u, 3u * i + 2u});
    }
    const ViewportPickMesh mesh(positions, indices);
    const SagaEditor::GizmoVertexSource source{positions, indices, Transform{}, kInstance};
    for (std::size_t i = 0; i < positions.size(); i += 3)
    {
        const float x = positions[i].x;
        const auto hit = mesh.Intersect(DownRay(x + 0.25f, 0.25f), Transform{}, 0.f, 10.f);
        ASSERT_TRUE(hit);
        const auto points = source.Candidates(*hit, kVertexRadius);
        ASSERT_TRUE(points);
        EXPECT_FLOAT_EQ((*points)[0].target.position.x, x);
        EXPECT_EQ((*points)[0].id, (std::uint64_t{kInstance} << 32) | i);
    }
}

namespace
{
using SagaEditor::GizmoEdgeMode;
using SagaEditor::GizmoVertexSource;
using SagaEditor::MeshSurfaceHit;
}

TEST(TransformGizmoTests, NearestEdgePointClampsAtBothEndsAndMidpointStaysFixed)
{
    const GizmoVertexSource source{kCorners, kFaces, Transform{}, kInstance};
    const MeshSurfaceHit hit{};
    for (float x : {-1.f, 0.375f, 3.f})
    {
        const Vec3 pivot{x, 0.125f, 0};
        const auto nearest = source.EdgeCandidates(hit, 1.f, pivot, GizmoEdgeMode::Nearest);
        const auto middle = source.EdgeCandidates(hit, 1.f, pivot, GizmoEdgeMode::Midpoint);
        ASSERT_TRUE(nearest);
        ASSERT_TRUE(middle);
        const float expected = x < 0.f ? 0.f : (x > 2.f ? 2.f : x);
        EXPECT_FLOAT_EQ((*nearest)[0].target.position.x, expected);
        EXPECT_FLOAT_EQ((*nearest)[0].target.position.y, 0.f);
        EXPECT_FLOAT_EQ((*middle)[0].target.position.x, 1.f);
        EXPECT_EQ((*middle)[0].id, (*nearest)[0].id);
    }
}

TEST(TransformGizmoTests, OppositeWindingsAgreeOnSharedEdgeAndRetainIt)
{
    const GizmoVertexSource source{kCorners, kFaces, Transform{}, kInstance};
    MeshSurfaceHit left{}, right{};
    right.triangleIndex = 1;
    const auto a = source.EdgeCandidates(left, 0.25f, {1, 1, 0}, GizmoEdgeMode::Nearest);
    const auto b = source.EdgeCandidates(right, 0.25f, {1.2f, 1.2f, 0}, GizmoEdgeMode::Nearest);
    ASSERT_TRUE(a);
    ASSERT_TRUE(b);
    EXPECT_EQ((*a)[1].id, (*b)[0].id);
    EXPECT_NE((*a)[0].id, (*b)[0].id);
    auto snap = MagneticSnap();
    std::optional<std::uint64_t> id;
    constexpr std::array<bool, 3> xy{true, true, false};
    ASSERT_TRUE(snap.SnapTranslation({}, {1, 1, 0}, xy, *a, &id));
    ASSERT_EQ(id, (*a)[1].id);
    const auto held = snap.SnapTranslation({}, {1.2f, 1.2f, 0}, xy, *b, &id);
    ASSERT_TRUE(held);
    EXPECT_EQ(id, (*a)[1].id);
    EXPECT_NEAR(held->x, 1.f, 1.e-6f);
    EXPECT_NEAR(held->y, 1.f, 1.e-6f);
}

TEST(TransformGizmoTests, EdgeProjectionUsesWorldMetricAndPreservesLockedAxes)
{
    Transform world;
    world.position = {10, 0, 0};
    world.scale = {-2, 1, 1};
    const GizmoVertexSource source{kCorners, kFaces, world, kInstance};
    // The diagonal runs from (6,0) to (10,2). Projection of (8,0) is (7.6,0.8).
    const auto points = source.EdgeCandidates({}, 1.f, {8, 0, 0}, GizmoEdgeMode::Nearest);
    ASSERT_TRUE(points);
    const auto& diagonal = (*points)[1];
    EXPECT_NEAR(diagonal.target.position.x, 7.6f, 1.e-5f);
    EXPECT_NEAR(diagonal.target.position.y, 0.8f, 1.e-5f);
    const auto result = MagneticSnap().SnapTranslation({}, {8, 0, 0}, kMoveX, {&diagonal, 1});
    ASSERT_TRUE(result);
    EXPECT_NEAR(result->x, 7.6f, 1.e-5f);
    EXPECT_FLOAT_EQ(result->y, 0.f);
}

TEST(TransformGizmoTests, CollapsedEdgesAndInvalidInputsAreNotTargets)
{
    auto vertices = kCorners;
    const GizmoVertexSource source{vertices, kFaces, Transform{}, kInstance};
    const auto mode = GizmoEdgeMode::Nearest;
    MeshSurfaceHit hit{};
    EXPECT_FALSE(source.EdgeCandidates(hit, 0.f, {}, mode));
    EXPECT_FALSE(source.EdgeCandidates(hit, 1.f, {0, std::numeric_limits<float>::infinity(), 0}, mode));
    hit.triangleIndex = 2;
    EXPECT_FALSE(source.EdgeCandidates(hit, 1.f, {}, mode));
    hit.triangleIndex = 0;
    vertices[1] = vertices[0];
    const auto edges = source.EdgeCandidates(hit, 1.f, {}, mode);
    ASSERT_TRUE(edges);
    EXPECT_FLOAT_EQ((*edges)[0].target.radius, 0.f);
    EXPECT_FLOAT_EQ((*edges)[1].target.radius, 1.f);
    vertices[2] = vertices[0];
    EXPECT_FALSE(source.EdgeCandidates(hit, 1.f, {}, mode));
}

TEST(TransformGizmoTests, EdgeProjectionAvoidsFloatOverflowAcrossVeryLongSegments)
{
    const float huge = 2.e38f;
    const Vec3 positions[] = {{-huge, 0, 0}, {huge, 0, 0}, {0, 2, 0}};
    const std::uint32_t indices[] = {0, 1, 2};
    const GizmoVertexSource source{positions, indices, Transform{}, kInstance};
    const auto edges = source.EdgeCandidates({}, 1.f, {}, GizmoEdgeMode::Nearest);
    ASSERT_TRUE(edges);
    EXPECT_FLOAT_EQ((*edges)[0].target.position.x, 0.f);
    for (const auto& edge : *edges) EXPECT_TRUE(edge.target.position.IsFinite());
}

TEST(TransformGizmoTests, EdgeDragScopesTheLatchToInstanceModeAndLifetime)
{
    const auto camera = Camera();
    const auto config = SagaEditor::TransformGizmo::ConfigFor(camera, {}, kHeight);
    const float grab = config.axisLength * 0.7f;
    SagaEditor::TransformGizmo gizmo;
    ASSERT_TRUE(gizmo.BeginDrag(RayAt(camera, {grab, 0, 0}), Transform{}, Identity(), config));
    ASSERT_EQ(gizmo.ActiveHandle(), GizmoHandle::AxisX);
    GizmoVertexSource source{kCorners, kFaces, Transform{}, 0u};
    const auto snap = MagneticSnap();
    const auto middle = GizmoEdgeMode::Midpoint;
    const auto ray = [&](float x) { return RayAt(camera, {grab + x, 0, 0}); };
    const MeshSurfaceHit hit{};
    const auto move = [&](float x)
    {
        return gizmo.UpdateEdgeDrag(ray(x), snap, source, hit, 0.25f, middle);
    };
    const auto first = move(0.9f);
    ASSERT_TRUE(first);
    EXPECT_NEAR(first->position[0], 1.0, 1.e-5);
    EXPECT_EQ(gizmo.ActiveEdgeInstance(), 0u);
    const auto held = move(1.28f);
    ASSERT_TRUE(held);
    EXPECT_NEAR(held->position[0], 1.0, 1.e-5);
    source.instance = 1u;
    const auto freeMove = move(1.28f);
    ASSERT_TRUE(freeMove);
    EXPECT_NEAR(freeMove->position[0], 1.28, 1.e-3);
    EXPECT_FALSE(gizmo.ActiveSnapId());
    EXPECT_FALSE(gizmo.ActiveEdgeInstance());
    ASSERT_TRUE(gizmo.UpdateEdgeDrag(ray(1.28f), snap, source, hit, 0.25f));
    ASSERT_TRUE(gizmo.ActiveSnapId());
    ASSERT_TRUE(move(1.28f));
    EXPECT_FALSE(gizmo.ActiveSnapId());
    ASSERT_TRUE(move(1.f));
    ASSERT_TRUE(gizmo.UpdateEdgeDrag(ray(1.f), snap, source, std::nullopt, 0.25f));
    EXPECT_FALSE(gizmo.ActiveSnapId());
    EXPECT_FALSE(gizmo.ActiveEdgeInstance());
    ASSERT_TRUE(move(1.f));
    ASSERT_TRUE(gizmo.UpdateDrag(ray(1.f), snap));
    EXPECT_FALSE(gizmo.ActiveEdgeInstance());
    ASSERT_TRUE(move(1.f));
    gizmo.EndDrag();
    EXPECT_FALSE(gizmo.ActiveEdgeInstance());
    EXPECT_FALSE(gizmo.ActiveSnapId());
}

TEST(TransformGizmoTests, SurfaceUsesWorldHitDistanceAndFacesTheViewer)
{
    Transform world;
    world.position = {1.f, 0.f, 1.f};
    world.scale = {2.f, 3.f, 0.25f};
    const ViewportPickMesh mesh(kCorners, kFaces);
    const GizmoVertexSource source{kCorners, kFaces, world, kInstance};
    const auto ray = DownRay(2.f, 1.f);
    const auto hit = mesh.Intersect(ray, world, 0.f, 10.f);
    ASSERT_TRUE(hit);
    const auto surface = source.SurfaceAt(ray, *hit);
    ASSERT_TRUE(surface);
    EXPECT_NEAR(surface->point.x, 2.f, 1.e-5f);
    EXPECT_NEAR(surface->point.y, 1.f, 1.e-5f);
    EXPECT_NEAR(surface->point.z, 1.f, 1.e-5f);
    EXPECT_FLOAT_EQ(surface->normal.z, 1.f);
    const ViewportRay back{{2, 1, -3}, {0, 0, 1}};
    const auto reverse = source.SurfaceAt(back, *hit);
    ASSERT_TRUE(reverse);
    EXPECT_FLOAT_EQ(reverse->normal.z, -1.f);
}

TEST(TransformGizmoTests, MirroredSlopesUseTransformedEdges)
{
    const Vec3 vertices[] = {{0, 0, 0}, {1, 0, 0}, {0, 1, 1}};
    const std::uint32_t indices[] = {0, 1, 2};
    Transform world;
    world.scale = {-3, 2, 1};
    const GizmoVertexSource source{vertices, indices, world, kInstance};
    const MeshSurfaceHit hit{0, 4.75f, {0.5f, 0.25f, 0.25f}};
    const auto result = source.SurfaceAt(DownRay(-0.75f, 0.5f), hit);
    ASSERT_TRUE(result);
    EXPECT_NEAR(result->normal.Length(), 1.f, 1.e-6f);
    EXPECT_NEAR(result->normal.y, -1.f / std::sqrt(5.f), 1.e-6f);
    EXPECT_NEAR(result->normal.z, 2.f / std::sqrt(5.f), 1.e-6f);
}

TEST(TransformGizmoTests, SurfaceRejectsBadRaysStaleDistancesAndCollapsedFaces)
{
    auto vertices = kCorners;
    const GizmoVertexSource source{vertices, kFaces, Transform{}, kInstance};
    const auto ray = DownRay(0.5f, 0.5f);
    MeshSurfaceHit hit{0, 5.f, {0.5f, 0.25f, 0.25f}};
    ASSERT_TRUE(source.SurfaceAt(ray, hit));
    EXPECT_FALSE(source.SurfaceAt({{0, 0, 0}, {1, 0, 0}}, hit));
    EXPECT_FALSE(source.SurfaceAt({ray.origin, {0, 0, -2}}, hit));
    for (float distance : {-1.f, 4.f, std::numeric_limits<float>::infinity()})
    {
        hit.distance = distance;
        EXPECT_FALSE(source.SurfaceAt(ray, hit));
    }
    hit.distance = 5.f;
    hit.triangleIndex = 2;
    EXPECT_FALSE(source.SurfaceAt(ray, hit));
    hit.triangleIndex = 0;
    vertices[2] = {4, 0, 0};
    EXPECT_FALSE(source.SurfaceAt(ray, hit));
}

TEST(TransformGizmoTests, SurfacePreviewUsesFullPivotAndSignedWorldOffset)
{
    const auto camera = Camera();
    const auto config = SagaEditor::TransformGizmo::ConfigFor(camera, {}, kHeight);
    const float grab = config.axisLength * 0.7f;
    auto initial = Identity();
    initial.scale = {2, 3, 4};
    const auto q = SagaEngine::Math::Quat::FromAxisAngle({0, 1, 0}, 0.7f);
    initial.rotation = {q.x, q.y, q.z, q.w};
    SagaEditor::TransformGizmo gizmo;
    ASSERT_TRUE(gizmo.BeginDrag(RayAt(camera, {grab, 0, 0}), Transform{}, initial, config));
    ASSERT_EQ(gizmo.ActiveHandle(), GizmoHandle::AxisX);
    const GizmoVertexSource source{kCorners, kFaces, Transform{}, kInstance};
    const auto ray = DownRay(0.375f, 0.5f);
    const MeshSurfaceHit hit{0, 5.f, {0.5625f, 0.1875f, 0.25f}};
    auto snap = MagneticSnap();
    snap.translateStep = 1.f;
    for (float offset : {0.25f, -0.125f, 0.f})
    {
        const auto preview = gizmo.UpdateSurfaceDrag(ray, snap, source, hit, {offset, false});
        ASSERT_TRUE(preview);
        EXPECT_NEAR(preview->position[0], 0.375, 1.e-6);
        EXPECT_NEAR(preview->position[1], 0.5, 1.e-6);
        EXPECT_NEAR(preview->position[2], offset, 1.e-6);
        EXPECT_EQ(preview->rotation, initial.rotation);
        EXPECT_EQ(preview->scale, initial.scale);
    }
    EXPECT_FALSE(gizmo.UpdateSurfaceDrag(ray, snap, source, hit,
        {std::numeric_limits<float>::quiet_NaN(), false}));
    gizmo.EndDrag();
    EXPECT_FALSE(gizmo.UpdateSurfaceDrag(ray, snap, source, hit));
}

TEST(TransformGizmoTests, SurfaceAlignmentAccountsForParentAndSignedLocalScale)
{
    const auto camera = Camera();
    const auto config = SagaEditor::TransformGizmo::ConfigFor(camera, {}, kHeight);
    const float grab = config.axisLength * 0.7f;
    Transform parent;
    parent.rotation = SagaEngine::Math::Quat::FromAxisAngle({1, 0, 0}, 0.6f);
    parent.scale = {2, 3, 0.5f};
    const GizmoVertexSource source{kCorners, kFaces, Transform{}, kInstance};
    const MeshSurfaceHit hit{0, 5.f, {0.5f, 0.25f, 0.25f}};
    const auto ray = DownRay(0.5f, 0.5f);
    for (float y : {1.f, -2.f})
    {
        SagaEditor::TransformGizmo gizmo;
        auto initial = Identity();
        initial.scale[1] = y;
        ASSERT_TRUE(gizmo.BeginDrag(RayAt(camera, {grab, 0, 0}), parent, initial, config));
        const auto preview = gizmo.UpdateSurfaceDrag(ray, MagneticSnap(), source, hit, {0.25f, true});
        ASSERT_TRUE(preview);
        const auto& p = preview->position;
        const auto world = parent.TransformPoint({float(p[0]), float(p[1]), float(p[2])});
        EXPECT_NEAR(world.x, 0.5f, 1.e-4f);
        EXPECT_NEAR(world.y, 0.5f, 1.e-4f);
        EXPECT_NEAR(world.z, 0.25f, 1.e-4f);
        const auto& q = preview->rotation;
        Transform child;
        child.rotation = {float(q[0]), float(q[1]), float(q[2]), float(q[3])};
        const auto up = parent.TransformPoint(child.TransformPoint({0, y, 0}));
        EXPECT_NEAR(up.x, 0.f, 1.e-4f);
        EXPECT_NEAR(up.y, 0.f, 1.e-4f);
        EXPECT_GT(up.z, 0.f);
        EXPECT_EQ(preview->scale, initial.scale);
        const auto again = gizmo.UpdateSurfaceDrag(ray, MagneticSnap(), source, hit, {0.25f, true});
        ASSERT_TRUE(again);
        EXPECT_EQ(again->rotation, preview->rotation);
    }
}

TEST(TransformGizmoTests, LeavingSurfaceModeClearsEdgesAndRestoresOrdinaryDrag)
{
    const auto camera = Camera();
    const auto config = SagaEditor::TransformGizmo::ConfigFor(camera, {}, kHeight);
    const float grab = config.axisLength * 0.7f;
    SagaEditor::TransformGizmo gizmo;
    ASSERT_TRUE(gizmo.BeginDrag(RayAt(camera, {grab, 0, 0}), Transform{}, Identity(), config));
    const GizmoVertexSource source{kCorners, kFaces, Transform{}, kInstance};
    auto snap = MagneticSnap();
    snap.translateStep = 0.5f;
    const auto drag = RayAt(camera, {grab + 0.4f, 0, 0});
    const MeshSurfaceHit hit{0, 5.f, {0.5f, 0.25f, 0.25f}};
    ASSERT_TRUE(gizmo.UpdateEdgeDrag(drag, snap, source, hit, 0.1f));
    ASSERT_TRUE(gizmo.ActiveEdgeInstance());
    ASSERT_TRUE(gizmo.UpdateSurfaceDrag(DownRay(0.5f, 0.5f), snap, source, hit, {0.f, true}));
    EXPECT_FALSE(gizmo.ActiveEdgeInstance());
    EXPECT_FALSE(gizmo.ActiveSnapId());
    const auto grid = gizmo.UpdateSurfaceDrag(drag, snap, source, std::nullopt);
    ASSERT_TRUE(grid);
    EXPECT_NEAR(grid->position[0], 0.5, 1.e-5);
    EXPECT_EQ(grid->rotation, Identity().rotation);
    snap.enabled = false;
    const auto raw = gizmo.UpdateSurfaceDrag(drag, snap, source, hit);
    ASSERT_TRUE(raw);
    EXPECT_NEAR(raw->position[0], 0.4, 1.e-3);
    EXPECT_NEAR(raw->position[1], 0.0, 1.e-5);
}

TEST(TransformGizmoTests, UpsideDownSurfaceAlignmentHandlesOppositeAxes)
{
    const auto camera = Camera();
    const auto config = SagaEditor::TransformGizmo::ConfigFor(camera, {}, kHeight);
    const float grab = config.axisLength * 0.7f;
    const Vec3 vertices[] = {{0, 0, 0}, {2, 0, 0}, {0, 0, 2}};
    const std::uint32_t indices[] = {0, 1, 2};
    const GizmoVertexSource source{vertices, indices, Transform{}, kInstance};
    const ViewportRay ray{{0.5f, -2.f, 0.5f}, {0, 1, 0}};
    const MeshSurfaceHit hit{0, 2.f, {0.5f, 0.25f, 0.25f}};
    SagaEditor::TransformGizmo gizmo;
    ASSERT_TRUE(gizmo.BeginDrag(RayAt(camera, {grab, 0, 0}), Transform{}, Identity(), config));
    const auto preview = gizmo.UpdateSurfaceDrag(ray, MagneticSnap(), source, hit, {0.125f, true});
    ASSERT_TRUE(preview);
    const auto& q = preview->rotation;
    Transform rotated;
    rotated.rotation = {float(q[0]), float(q[1]), float(q[2]), float(q[3])};
    const auto up = rotated.TransformPoint({0, 1, 0});
    EXPECT_NEAR(up.y, -1.f, 1.e-5f);
    EXPECT_NEAR(preview->position[1], -0.125, 1.e-6);
}

namespace
{
using SagaEditor::DropToGround;

const Vec3 kDropBox[] = {
    {-1,-1,-1}, {1,-1,-1}, {-1,-1,1}, {1,-1,1},
    {-1, 1,-1}, {1, 1,-1}, {-1, 1,1}, {1, 1,1}};
constexpr std::uint32_t kDropBoxIndices[] = {
    0,1,2, 2,1,3, 4,6,5, 5,6,7, 0,4,1, 1,4,5,
    2,3,6, 6,3,7, 0,2,4, 4,2,6, 1,5,3, 3,5,7};
const Vec3 kDropFloor[] = {{-10,0,-10}, {10,0,-10}, {-10,0,10}, {10,0,10}};
constexpr std::uint32_t kDropTriangle[] = {0, 1, 2};

GizmoVertexSource GroundAt(float y, std::uint32_t token = 2)
{
    Transform world;
    world.position = {0, y, 0};
    return {kDropFloor, kFaces, world, token};
}

GizmoVertexSource BoxAt(float y)
{
    Transform world;
    world.position = {0, y, 0};
    return {kDropBox, kDropBoxIndices, world, 1u};
}

SagaEditor::SceneTransformReadModel LocalAt(float y)
{
    auto local = Identity();
    local.position[1] = y;
    return local;
}
}

TEST(TransformGizmoTests, DropStopsAtBoxBottomAndIsIdempotent)
{
    const GizmoVertexSource floor[] = {GroundAt(0)};
    const auto first = DropToGround(LocalAt(5), Transform{}, BoxAt(5), floor, 4.f);
    ASSERT_TRUE(first);
    EXPECT_DOUBLE_EQ(first->distance, 4.0);
    EXPECT_DOUBLE_EQ(first->local.position[1], 1.0);
    EXPECT_FLOAT_EQ(first->contact.y, 0.f);
    EXPECT_FALSE(DropToGround(LocalAt(5), Transform{}, BoxAt(5), floor, 3.99f));
    const auto again = DropToGround(first->local, Transform{}, BoxAt(1), floor, 0.f);
    ASSERT_TRUE(again);
    EXPECT_DOUBLE_EQ(again->distance, 0.0);
    EXPECT_EQ(again->local.position, first->local.position);
}

TEST(TransformGizmoTests, DropFindsSmallPlatformAwayFromPivotAndAllBoxCorners)
{
    const Vec3 ledge[] = {{0.25f,2,0.25f}, {0.75f,2,0.25f}, {0.25f,2,0.75f}};
    const GizmoVertexSource platform{ledge, kDropTriangle, Transform{}, 7u};
    const auto box = BoxAt(5);
    const GizmoVertexSource scene[] = {box, GroundAt(0), GroundAt(9), platform};
    const auto result = DropToGround(LocalAt(5), Transform{}, box, scene, 10.f);
    ASSERT_TRUE(result);
    EXPECT_EQ(result->groundInstance, 7u);
    EXPECT_DOUBLE_EQ(result->distance, 2.0);
    EXPECT_GE(result->contact.x, 0.25f);
    EXPECT_GE(result->contact.z, 0.25f);
}

TEST(TransformGizmoTests, DropFindsCrossingEdgesWithNoContainedCorners)
{
    const Vec3 beam[] = {{-3,0,-0.1f}, {3,0,-0.1f}, {0,0,0.1f}};
    const Vec3 rail[] = {{0.4f,1,-3}, {0.6f,1,-3}, {0.5f,1,3}};
    Transform world;
    world.position = {0,4,0};
    const GizmoVertexSource moving{beam, kDropTriangle, world, 1u};
    const GizmoVertexSource scene[] = {{rail, kDropTriangle, Transform{}, 2u}};
    const auto result = DropToGround(LocalAt(4), Transform{}, moving, scene, 5.f);
    ASSERT_TRUE(result);
    EXPECT_NEAR(result->distance, 3.0, 1.e-6);
    EXPECT_GE(result->contact.x, 0.4f);
    EXPECT_LE(result->contact.x, 0.6f);
}

TEST(TransformGizmoTests, DropChoosesHighestPointOfSlopeUnderFootprintInEitherWinding)
{
    const Vec3 ramp[] = {{-8,-3,-8}, {8,5,-8}, {0,1,8}};
    const std::uint32_t reversed[] = {2, 1, 0};
    const GizmoVertexSource a{ramp, kDropTriangle, Transform{}, 8u};
    const GizmoVertexSource b{ramp, reversed, Transform{}, 5u};
    for (const auto& surface : {a, b})
    {
        const auto hit = DropToGround(LocalAt(5), Transform{}, BoxAt(5), {&surface, 1}, 10.f);
        ASSERT_TRUE(hit);
        EXPECT_NEAR(hit->distance, 2.5, 1.e-6);
        EXPECT_NEAR(hit->contact.x, 1.f, 1.e-6f);
        EXPECT_NEAR(hit->contact.y, 1.5f, 1.e-6f);
    }
}

TEST(TransformGizmoTests, DropPreservesRotationAndScaleThroughMirroredParent)
{
    Transform parent, child;
    parent.position = {0, 10, 0};
    parent.scale = {2, -3, 1};
    parent.rotation = SagaEngine::Math::Quat::FromAxisAngle({0,0,1}, 1.57079633f);
    child.scale = {-1.5f, 1, 1};
    child.rotation = SagaEngine::Math::Quat::FromAxisAngle({0,0,1}, 0.78539816f);
    auto local = Identity();
    local.scale[0] = -1.5;
    local.rotation = {child.rotation.x, child.rotation.y, child.rotation.z, child.rotation.w};
    const GizmoVertexSource moving{kDropBox, kDropBoxIndices, parent.CombineWith(child), 1u};
    const GizmoVertexSource scene[] = {GroundAt(0)};
    const auto hit = DropToGround(local, parent, moving, scene, 20.f);
    ASSERT_TRUE(hit);
    EXPECT_EQ(hit->local.rotation, local.rotation);
    EXPECT_EQ(hit->local.scale, local.scale);
    const auto& p = hit->local.position;
    child.position = {float(p[0]), float(p[1]), float(p[2])};
    const auto pivot = parent.TransformPoint(child.position);
    EXPECT_NEAR(pivot.x, 0.f, 1.e-4f);
    EXPECT_NEAR(pivot.z, 0.f, 1.e-4f);
    float bottom = std::numeric_limits<float>::infinity();
    for (const auto& point : kDropBox)
        bottom = (std::min)(bottom, parent.TransformPoint(child.TransformPoint(point)).y);
    EXPECT_NEAR(bottom, 0.f, 1.e-4f);
}

TEST(TransformGizmoTests, DropIgnoresSelfWallsAndOverheadSurfacesAndBreaksTiesByToken)
{
    const Vec3 wall[] = {{0,0,-1}, {0,9,-1}, {0,0,1}};
    const auto box = BoxAt(5);
    const GizmoVertexSource blockers[] = {box, GroundAt(10), {wall, kDropTriangle, Transform{}, 4u}};
    EXPECT_FALSE(DropToGround(LocalAt(5), Transform{}, box, blockers, 20.f));
    const GizmoVertexSource scene[] = {GroundAt(0, 9), GroundAt(0, 3)};
    const auto hit = DropToGround(LocalAt(5), Transform{}, box, scene, 10.f);
    ASSERT_TRUE(hit);
    EXPECT_EQ(hit->groundInstance, 3u);
    EXPECT_EQ(hit->groundTriangle, 0u);
}

TEST(TransformGizmoTests, DropRejectsCrossingsSingularParentsAndBrokenInput)
{
    const auto box = BoxAt(5);
    const auto local = LocalAt(5);
    const GizmoVertexSource crossing[] = {GroundAt(0), GroundAt(5)};
    EXPECT_FALSE(DropToGround(local, Transform{}, box, crossing, 10.f));
    const GizmoVertexSource floor[] = {GroundAt(0)};
    Transform singular;
    singular.scale = {1,0,1};
    EXPECT_FALSE(DropToGround(local, singular, box, floor, 10.f));
    EXPECT_FALSE(DropToGround(local, Transform{}, box, floor, -1.f));
    EXPECT_FALSE(DropToGround(local, Transform{}, box, floor, std::numeric_limits<float>::quiet_NaN()));
    EXPECT_FALSE(DropToGround(local, Transform{}, box, {}, 10.f));
    auto broken = box;
    const std::uint32_t bad[] = {0, 1, 99};
    broken.indices = bad;
    EXPECT_FALSE(DropToGround(local, Transform{}, broken, floor, 10.f));
    broken.indices = {};
    EXPECT_FALSE(DropToGround(local, Transform{}, broken, floor, 10.f));
}

namespace
{
using SagaEditor::AlignSelection;
using SagaEditor::DistributeSelection;
using SagaEditor::DropSelectionToGround;
using SagaEditor::GizmoAlignment;
using SagaEditor::GizmoDistribution;
using SagaEditor::GizmoLayoutAxis;
using SagaEditor::GizmoSelectionRoot;

GizmoVertexSource LayoutBox(std::uint32_t token, float x, float halfWidth = 1.f, float y = 0.f)
{
    Transform world;
    world.position = {x, y, 0};
    world.scale = {halfWidth, 1, 1};
    return {kDropBox, kDropBoxIndices, world, token};
}

GizmoSelectionRoot LayoutRoot(const GizmoVertexSource& box, float x, float y = 0.f)
{
    auto local = LocalAt(y);
    local.position[0] = x;
    return {box.instance, local, Transform{}, {&box, 1}};
}
}

TEST(TransformGizmoTests, AlignmentUsesMeshExtentsAndKeepsReferenceAndInputOrder)
{
    const auto a = LayoutBox(10, 2, 2);
    const auto b = LayoutBox(20, 9, 1);
    const GizmoSelectionRoot roots[] = {LayoutRoot(b, 9), LayoutRoot(a, 2)};
    for (auto kind : {GizmoAlignment::Minimum, GizmoAlignment::Center, GizmoAlignment::Maximum})
    {
        const auto edits = AlignSelection(roots, GizmoLayoutAxis::X, kind, 10);
        ASSERT_TRUE(edits);
        ASSERT_EQ(edits->size(), 2u);
        EXPECT_EQ((*edits)[0].id, 20u);
        EXPECT_EQ((*edits)[1].id, 10u);
        const double expected = kind == GizmoAlignment::Minimum ? 1.0 :
                                (kind == GizmoAlignment::Center ? 2.0 : 3.0);
        EXPECT_DOUBLE_EQ((*edits)[0].local.position[0], expected);
        EXPECT_EQ((*edits)[1].local.position, roots[1].local.position);
    }
    EXPECT_DOUBLE_EQ(roots[0].local.position[0], 9.0);
    EXPECT_FALSE(AlignSelection(roots, GizmoLayoutAxis::X, GizmoAlignment::Center, 99));
}

TEST(TransformGizmoTests, CompoundMeshBoundsProduceOneEditPerRoot)
{
    // A child extends the first root's world bounds from [-1,1] to [-1,6].
    const GizmoVertexSource family[] = {LayoutBox(1, 0), LayoutBox(2, 5)};
    const auto other = LayoutBox(3, 10);
    const GizmoSelectionRoot roots[] = {{100, Identity(), Transform{}, family}, LayoutRoot(other, 10)};
    const auto edits = AlignSelection(roots, GizmoLayoutAxis::X, GizmoAlignment::Maximum, 3);
    ASSERT_TRUE(edits);
    ASSERT_EQ(edits->size(), 2u);
    EXPECT_EQ(edits->front().id, 100u);
    EXPECT_DOUBLE_EQ(edits->front().local.position[0], 5.0);
    EXPECT_EQ(edits->back().local.position, roots[1].local.position);
}

TEST(TransformGizmoTests, EqualGapsAndEqualCentersDifferForUnequalWidths)
{
    const auto a = LayoutBox(1, 0);
    const auto b = LayoutBox(2, 3, 2);
    const auto c = LayoutBox(3, 12, 3);
    const GizmoSelectionRoot roots[] = {LayoutRoot(c, 12), LayoutRoot(a, 0), LayoutRoot(b, 3)};
    const auto gaps = DistributeSelection(roots, GizmoLayoutAxis::X, GizmoDistribution::EqualGaps);
    const auto centers = DistributeSelection(roots, GizmoLayoutAxis::X, GizmoDistribution::EqualCenters);
    ASSERT_TRUE(gaps);
    ASSERT_TRUE(centers);
    // [-1,1], [3,7], [9,15] leave two gaps of 2.
    EXPECT_DOUBLE_EQ(gaps->back().local.position[0], 5.0);
    EXPECT_DOUBLE_EQ(centers->back().local.position[0], 6.0);
    for (std::size_t i = 0; i < 2; ++i)
    {
        EXPECT_EQ((*gaps)[i].local.position, roots[i].local.position);
        EXPECT_EQ((*centers)[i].local.position, roots[i].local.position);
    }
}

TEST(TransformGizmoTests, DistributionUsesStableIdsForTiedCenters)
{
    const auto a = LayoutBox(1, 0), b = LayoutBox(2, 5), c = LayoutBox(3, 5), d = LayoutBox(4, 12);
    const GizmoSelectionRoot roots[] = {LayoutRoot(d, 12), LayoutRoot(c, 5), LayoutRoot(a, 0), LayoutRoot(b, 5)};
    const auto edits = DistributeSelection(roots, GizmoLayoutAxis::X, GizmoDistribution::EqualCenters);
    ASSERT_TRUE(edits);
    EXPECT_DOUBLE_EQ((*edits)[1].local.position[0], 8.0);
    EXPECT_DOUBLE_EQ((*edits)[3].local.position[0], 4.0);
}

TEST(TransformGizmoTests, InsufficientGapSpaceReturnsNoPartialPreview)
{
    const auto a = LayoutBox(1, 0), b = LayoutBox(2, 2, 2), c = LayoutBox(3, 4);
    const GizmoSelectionRoot roots[] = {LayoutRoot(a, 0), LayoutRoot(b, 2), LayoutRoot(c, 4)};
    EXPECT_FALSE(DistributeSelection(roots, GizmoLayoutAxis::X, GizmoDistribution::EqualGaps));
    EXPECT_TRUE(DistributeSelection(roots, GizmoLayoutAxis::X, GizmoDistribution::EqualCenters));
    EXPECT_FALSE(DistributeSelection({roots, 2}, GizmoLayoutAxis::X, GizmoDistribution::EqualGaps));
}

TEST(TransformGizmoTests, GroupDropExcludesSelectionAndKeepsUnsupportedMembersInFormation)
{
    const auto a = LayoutBox(11, 0, 1, 5);
    const auto b = LayoutBox(12, 0, 1, 9);
    const auto c = LayoutBox(13, 30, 1, 3);
    const GizmoSelectionRoot roots[] = {LayoutRoot(a, 0, 5), LayoutRoot(b, 0, 9), LayoutRoot(c, 30, 3)};
    const GizmoVertexSource scene[] = {a, b, c, GroundAt(0)};
    const auto result = DropSelectionToGround(roots, scene, 8.f);
    ASSERT_TRUE(result);
    ASSERT_EQ(result->edits.size(), 3u);
    EXPECT_DOUBLE_EQ(result->distance, 4.0);
    EXPECT_EQ(result->groundInstance, 2u);
    EXPECT_DOUBLE_EQ(result->edits[0].local.position[1], 1.0);
    EXPECT_DOUBLE_EQ(result->edits[1].local.position[1], 5.0);
    EXPECT_DOUBLE_EQ(result->edits[2].local.position[1], -1.0);
    EXPECT_FALSE(DropSelectionToGround(roots, {scene, 3}, 8.f));
    EXPECT_FALSE(DropSelectionToGround(roots, scene, 3.9f));
}

TEST(TransformGizmoTests, GroupDropUsesEachParentInverseAndFirstContact)
{
    const auto a = LayoutBox(11, 0, 1, 5);
    const auto b = LayoutBox(12, 4, 1, 8);
    Transform parent;
    parent.position = {4, 8, 0};
    parent.rotation = SagaEngine::Math::Quat::FromAxisAngle({0,0,1}, 1.57079633f);
    parent.scale = {-2, 1, 1};
    auto transformed = b;
    transformed.world = parent;
    const GizmoSelectionRoot roots[] = {LayoutRoot(a, 0, 5), {12, Identity(), parent, {&transformed, 1}}};
    const GizmoVertexSource floor[] = {GroundAt(0)};
    const auto result = DropSelectionToGround(roots, floor, 10.f);
    ASSERT_TRUE(result);
    EXPECT_DOUBLE_EQ(result->distance, 4.0);
    const auto& local = result->edits[1].local;
    const auto& p = local.position;
    const auto pivot = parent.TransformPoint({float(p[0]), float(p[1]), float(p[2])});
    EXPECT_NEAR(pivot.x, 4.f, 1.e-4f);
    EXPECT_NEAR(pivot.y, 4.f, 1.e-4f);
    EXPECT_EQ(local.rotation, roots[1].local.rotation);
    EXPECT_EQ(local.scale, roots[1].local.scale);
}

TEST(TransformGizmoTests, InvalidSelectionRejectsEveryEdit)
{
    const auto a = LayoutBox(1, 0), b = LayoutBox(2, 4);
    GizmoSelectionRoot roots[] = {LayoutRoot(a, 0), LayoutRoot(b, 4)};
    const auto align = [&] { return AlignSelection(roots, GizmoLayoutAxis::Y, GizmoAlignment::Minimum, 1); };
    ASSERT_TRUE(align());
    roots[1].id = 1;
    EXPECT_FALSE(align());
    roots[1].id = 2;
    roots[1].meshes = roots[0].meshes;
    EXPECT_FALSE(align());
    roots[1].meshes = {&b, 1};
    Transform singular;
    singular.scale = {1, 0, 1};
    roots[1].parentWorld = singular;
    EXPECT_FALSE(align());
    roots[1].parentWorld = Transform{};
    roots[1].local.position[0] = std::numeric_limits<float>::quiet_NaN();
    EXPECT_FALSE(align());
    roots[1].local = Identity();
    roots[1].meshes = {};
    EXPECT_FALSE(align());
}

TEST(TransformGizmoTests, MovingAChildWritesItsLocalPosition)
{
    const auto camera = Camera();
    Transform parent;
    parent.position = {1.0f, 0.0f, 0.0f};
    parent.scale = {2.0f, 2.0f, 2.0f};
    // The child sits at local (0, 0, 0): world (1, 0, 0).
    const auto config = SagaEditor::TransformGizmo::ConfigFor(camera, parent.position, kHeight);
    const float grab = config.axisLength * 0.7f;
    SagaEditor::TransformGizmo gizmo;
    ASSERT_TRUE(gizmo.BeginDrag(RayAt(camera, {1.0f + grab, 0.0f, 0.0f}), parent, Identity(), config));
    const auto moved = gizmo.UpdateDrag(RayAt(camera, {3.0f + grab, 0.0f, 0.0f}), {});
    ASSERT_TRUE(moved.has_value());
    EXPECT_NEAR(moved->position[0], 1.0, 1.0e-3) << "two world units are one local unit";
}

TEST(TransformGizmoTests, MoveUndoesParentRotationBeforeNonUniformScale)
{
    const auto camera = Camera();
    Transform parent;
    parent.position = {1.f, 0.f, 0.f};
    parent.rotation = SagaEngine::Math::Quat::FromAxisAngle({0, 0, 1}, SagaEngine::Math::kHalfPi);
    const auto config = SagaEditor::TransformGizmo::ConfigFor(camera, parent.position, kHeight);
    const float grab = config.axisLength * 0.7f;
    for (float scale : {2.f, -2.f})
    {
        parent.scale = {scale, 1.f, 1.f};
        SagaEditor::TransformGizmo gizmo;
        ASSERT_TRUE(gizmo.BeginDrag(RayAt(camera, {1.f, grab, 0.f}), parent, Identity(), config));
        ASSERT_EQ(gizmo.ActiveHandle(), GizmoHandle::AxisY);
        const auto moved = gizmo.UpdateDrag(RayAt(camera, {1.f, grab + 2.f, 0.f}), {});
        ASSERT_TRUE(moved);
        EXPECT_NEAR(moved->position[0], 2.f / scale, 1e-4);
        EXPECT_NEAR(moved->position[1], 0, 1e-4);
        EXPECT_NEAR(moved->position[2], 0, 1e-4);
    }
}

TEST(TransformGizmoTests, MoveSkipsSingularParent)
{
    const auto camera = Camera();
    Transform parent;
    parent.scale = {0.f, 1.f, 1.f};
    const auto config = SagaEditor::TransformGizmo::ConfigFor(camera, {}, kHeight);
    const float grab = config.axisLength * 0.7f;
    SagaEditor::TransformGizmo gizmo;
    ASSERT_TRUE(gizmo.BeginDrag(RayAt(camera, {grab, 0, 0}), parent, Identity(), config));
    EXPECT_FALSE(gizmo.UpdateDrag(RayAt(camera, {grab + 1.f, 0, 0}), {}));
}

TEST(TransformGizmoTests, RotateRingTurnsAroundItsAxisInSnapSteps)
{
    const auto camera = Camera();
    const auto config = SagaEditor::TransformGizmo::ConfigFor(camera, {}, kHeight);
    const float a = config.axisLength / std::sqrt(2.0f);
    SagaEditor::TransformGizmo gizmo;
    gizmo.SetMode(GizmoMode::Rotate);
    ASSERT_TRUE(gizmo.BeginDrag(RayAt(camera, {a, 0.0f, a}), Transform{}, Identity(), config));
    EXPECT_EQ(gizmo.ActiveHandle(), GizmoHandle::RotationY);
    SagaEditor::TransformGizmoSnap snap;
    snap.enabled = true;
    const auto turned = gizmo.UpdateDrag(RayAt(camera, {-a, 0.0f, a * 1.05f}), snap);
    ASSERT_TRUE(turned.has_value());
    const auto degrees = SagaEditor::RotationToEulerDegrees(turned->rotation);
    EXPECT_NEAR(degrees[1], -90.0, 0.01);
    EXPECT_NEAR(degrees[0], 0.0, 0.01);
    EXPECT_NEAR(degrees[2], 0.0, 0.01);
}

TEST(TransformGizmoTests, ScaleHandlesStretchOneAxisOrAll)
{
    const auto camera = Camera();
    const auto config = SagaEditor::TransformGizmo::ConfigFor(camera, {}, kHeight);
    const float grab = config.axisLength * 0.6f;
    SagaEditor::TransformGizmo gizmo;
    gizmo.SetMode(GizmoMode::Scale);
    ASSERT_TRUE(gizmo.BeginDrag(RayAt(camera, {grab, 0.0f, 0.0f}), Transform{}, Identity(), config));
    EXPECT_EQ(gizmo.ActiveHandle(), GizmoHandle::AxisX);
    const auto stretched = gizmo.UpdateDrag(RayAt(camera, {grab * 2.0f, 0.0f, 0.0f}), {});
    ASSERT_TRUE(stretched.has_value());
    EXPECT_NEAR(stretched->scale[0], 2.0, 1.0e-3);
    EXPECT_DOUBLE_EQ(stretched->scale[1], 1.0);
    gizmo.EndDrag();

    ASSERT_TRUE(gizmo.BeginDrag(RayAt(camera, {}), Transform{}, Identity(), config));
    EXPECT_EQ(gizmo.ActiveHandle(), GizmoHandle::ScaleUniform);
}

TEST(TransformGizmoTests, DrawingShowsEachModeAndHighlightsTheHotHandle)
{
    const auto camera = Camera();
    const auto config = SagaEditor::TransformGizmo::ConfigFor(camera, {}, kHeight);
    SagaEditor::TransformGizmo gizmo;
    const auto move = gizmo.Draw(camera, {}, config, kWidth, kHeight, GizmoHandle::AxisY);
    EXPECT_EQ(move.size(), 3U * 3U + 6U) << "three arrows and three plane corners";
    const auto origin = SagaEditor::WorldToScreen(camera, {}, kWidth, kHeight);
    const auto tip = SagaEditor::WorldToScreen(camera, {config.axisLength, 0.0f, 0.0f}, kWidth, kHeight);
    const float pixels = std::hypot((*tip)[0] - (*origin)[0], (*tip)[1] - (*origin)[1]);
    EXPECT_GT(pixels, 40.0f);
    EXPECT_LT(pixels, 120.0f);
    gizmo.SetMode(GizmoMode::Rotate);
    EXPECT_EQ(gizmo.Draw(camera, {}, config, kWidth, kHeight, GizmoHandle::None).size(), 3U * 64U);
}

TEST(TransformGizmoTests, TranslationInvertsTheEntireParentChain)
{
    const auto camera = Camera();
    const auto config = SagaEditor::TransformGizmo::ConfigFor(camera, {}, kHeight);
    const float grab = config.axisLength * .6f;
    Transform root, joint;
    root.scale = {2,1,1};
    joint.rotation = SagaEngine::Math::Quat::FromAxisAngle({0,0,1}, .78539816f);
    SagaEditor::TransformGizmo gizmo;
    ASSERT_TRUE(gizmo.BeginDrag(RayAt(camera, {grab,0,0}), root.CombineWith(joint), Identity(), config));
    const auto result = gizmo.UpdateDrag(RayAt(camera, {grab + 2,0,0}), {});
    ASSERT_TRUE(result);
    const Vec3 local{float(result->position[0]), float(result->position[1]), float(result->position[2])};
    const auto world = root.TransformPoint(joint.TransformPoint(local));
    EXPECT_NEAR(world.x, 2, 1.e-4f);
    EXPECT_NEAR(world.y, 0, 1.e-4f);
}
