// SPDX-License-Identifier: MPL-2.0

#include "SagaEditor/Gizmos/RangeRing.h"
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

std::size_t CountColored(const std::vector<SagaEditor::TransformGizmoLine>& lines, std::uint32_t color)
{
    return static_cast<std::size_t>(std::count_if(lines.begin(), lines.end(),
        [color](const auto& line) { return line.colorRgba8 == color; }));
}
} // namespace

TEST(RangeRingTests, TheLabelReadsTheDistanceWithOneDecimal)
{
    EXPECT_EQ(SagaEditor::RangeRingLabel(3.0f), "3.0 m");
    EXPECT_EQ(SagaEditor::RangeRingLabel(2.25f), "2.2 m");
    EXPECT_EQ(SagaEditor::RangeRingLabel(10.0f), "10.0 m");
}

TEST(RangeRingTests, ARingLiesOnTheGroundAroundItsObjectIn3D)
{
    const auto camera = Camera();
    const auto lines = SagaEditor::RangeRingOverlay(camera, {0.0f, 0.0f, 0.0f}, 3.0f, false, 800, 600, 1.0f);
    ASSERT_FALSE(lines.empty());
    // Every piece of the ring is 3 m from the centre, on the ground: its
    // points are where the ground points 3 m away appear.
    const auto east = SagaEditor::WorldToScreen(camera, {3.0f, 0.0f, 0.0f}, 800, 600);
    ASSERT_TRUE(east);
    const bool reaches = std::any_of(lines.begin(), lines.end(), [&](const auto& line)
    {
        return std::hypot(line.from[0] - (*east)[0], line.from[1] - (*east)[1]) < 0.5f;
    });
    EXPECT_TRUE(reaches) << "the ring passes 3 m east of its object";
    EXPECT_GE(CountColored(lines, 0xFFFF5E1Fu), 96u) << "the ring, and the label's box, in the accent";
    EXPECT_GT(CountColored(lines, 0xFFFFFFFFu), 10u) << "the label's numbers";
}

TEST(RangeRingTests, A2DRingIsDrawnOnTheScreensPlane)
{
    auto camera = Camera();
    camera.pitchRadians = 0.0; // a 2D scene is seen from the front
    const auto lines = SagaEditor::RangeRingOverlay(camera, {0.0f, 0.0f, 0.0f}, 2.0f, true, 800, 600, 1.0f);
    ASSERT_FALSE(lines.empty());
    const auto above = SagaEditor::WorldToScreen(camera, {0.0f, 2.0f, 0.0f}, 800, 600);
    ASSERT_TRUE(above);
    const bool reaches = std::any_of(lines.begin(), lines.end(), [&](const auto& line)
    {
        return std::hypot(line.from[0] - (*above)[0], line.from[1] - (*above)[1]) < 0.5f;
    });
    EXPECT_TRUE(reaches) << "in 2D the ring goes above the object, not into the screen";
}

TEST(RangeRingTests, NoSizeDrawsNothing)
{
    EXPECT_TRUE(SagaEditor::RangeRingOverlay(Camera(), {}, 0.0f, false, 800, 600, 1.0f).empty());
    EXPECT_TRUE(SagaEditor::RangeRingOverlay(Camera(), {}, -1.0f, false, 800, 600, 1.0f).empty());
}
