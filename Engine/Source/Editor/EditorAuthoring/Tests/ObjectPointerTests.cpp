// SPDX-License-Identifier: MPL-2.0

#include "SagaEditor/Gizmos/ObjectPointer.h"

#include "SagaEditor/Viewport/ViewportRay.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>

namespace
{
SagaEditor::ViewportCamera Camera()
{
    SagaEditor::ViewportCamera camera;
    camera.pivot = {0.0f, 0.0f, 0.0f};
    camera.orbitRadius = 12.0f;
    camera.pitchRadians = -0.6;
    return camera;
}

/// How far the corners stand from the object's middle, across the screen.
float Reach(const std::vector<SagaEditor::TransformGizmoLine>& lines, float middle)
{
    float reach = 0.0f;
    for (const auto& line : lines) reach = std::max(reach, std::abs(line.from[0] - middle));
    return reach;
}
} // namespace

TEST(ObjectPointerTests, FourCornersStandAroundTheObject)
{
    const auto camera = Camera();
    const auto middle = SagaEditor::WorldToScreen(camera, {0.0f, 0.0f, 0.0f}, 800, 600);
    ASSERT_TRUE(middle);
    const auto oneMeter = SagaEditor::ObjectPointerOverlay(camera, {0.0f, 0.0f, 0.0f}, 1.0f, 800, 600, 1.0f);
    const auto twoMeters = SagaEditor::ObjectPointerOverlay(camera, {0.0f, 0.0f, 0.0f}, 2.0f, 800, 600, 1.0f);
    EXPECT_EQ(oneMeter.size(), 16u) << "two lines at each corner, each with a dark edge";
    EXPECT_GT(Reach(twoMeters, (*middle)[0]), Reach(oneMeter, (*middle)[0])) << "a larger object gets a larger frame";
}

TEST(ObjectPointerTests, TheCornersCanBeSeenAndNeverLeaveTheView)
{
    const auto camera = Camera();
    const auto middle = SagaEditor::WorldToScreen(camera, {0.0f, 0.0f, 0.0f}, 800, 600);
    ASSERT_TRUE(middle);
    EXPECT_NEAR(Reach(SagaEditor::ObjectPointerOverlay(camera, {}, 0.0f, 800, 600, 1.0f), (*middle)[0]), 16.0f, 0.01f);
    EXPECT_LE(Reach(SagaEditor::ObjectPointerOverlay(camera, {}, 1000.0f, 800, 600, 1.0f), (*middle)[0]), 300.0f);
}

TEST(ObjectPointerTests, AnObjectBehindTheCameraIsNotMarked)
{
    const auto camera = Camera();
    const auto behind = camera.GetPosition() - camera.GetForward() * 5.0f;
    EXPECT_TRUE(SagaEditor::ObjectPointerOverlay(camera, behind, 1.0f, 800, 600, 1.0f).empty());
}
