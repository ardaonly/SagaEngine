// SPDX-License-Identifier: MPL-2.0

#include "SagaEngine/Render/Scene/SpriteFacing.h"

#include <gtest/gtest.h>

namespace
{
using namespace SagaEngine::Math;
using namespace SagaEngine::Render::Scene;

TEST(SpriteFacing, UprightTurnsAtThePivotAndKeepsReflectedScale)
{
    const AffineTransform pose = Transform{{1, 2, 3}, Quat::FromEuler(.2f, .5f, .3f), {-2, 3, 1}};
    Camera camera;
    camera.projection = Mat4::PerspectiveRH_ZO(1, 1, .1f, 100);
    camera.position = {6, 7, 3};
    const auto turned = FaceSprite(pose, camera, true);
    EXPECT_EQ(turned.position, pose.position);
    EXPECT_FLOAT_EQ(turned.xAxis.z, 2.f);
    EXPECT_FLOAT_EQ(turned.yAxis.y, 3.f);
    EXPECT_FLOAT_EQ(turned.zAxis.x, 1.f);
    camera.position = {-4, 7, 3};
    EXPECT_FLOAT_EQ(FaceSprite(pose, camera, true).xAxis.z, -2.f);
    camera.position = pose.position;
    EXPECT_EQ(FaceSprite(pose, camera, true).xAxis.Normalized(), (Vec3{-1, 0, 0}));
}

TEST(SpriteFacing, ScreenFollowsRollAndOrthographicCardsStayParallel)
{
    Camera camera;
    camera.position = {0, 0, 10};
    camera.view = Mat4::LookAtRH(camera.position, Vec3::Zero(), {1, 0, 0});
    camera.projection = Mat4::OrthoRH_ZO(-5, 5, -5, 5, .1f, 100);
    const AffineTransform pose = Transform::FromPosition({4, 2, 0});
    const auto screen = FaceSprite(pose, camera, false);
    EXPECT_EQ(screen.yAxis, (Vec3{1, 0, 0}));
    EXPECT_EQ(screen.xAxis, (Vec3{0, -1, 0}));
    const auto standing = FaceSprite(pose, camera, true);
    EXPECT_EQ(standing.yAxis, Vec3::Up());
    EXPECT_EQ(standing.zAxis, (Vec3{0, 0, 1}));
}
} // namespace
