// SPDX-License-Identifier: MPL-2.0

#include "SagaEditor/Gizmos/TransformGizmo.h"
#include "SagaEngine/Math/MathConstants.h"

#include <gtest/gtest.h>

#include <cmath>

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
