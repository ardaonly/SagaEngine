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
