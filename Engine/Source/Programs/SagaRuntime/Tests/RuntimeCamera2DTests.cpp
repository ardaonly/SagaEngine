// SPDX-License-Identifier: MPL-2.0

#include "RuntimeCamera2D.h"

#include <gtest/gtest.h>

using namespace SagaRuntime::Play;

TEST(RuntimeCamera2DTests, TheCameraFollowsPastItsDeadZoneEasesAndStaysInBounds)
{
    RuntimeCamera2D settings;
    settings.followEntityId = "hero";
    settings.deadZone = {2.0, 0.0};
    RuntimeCamera2DState state;
    // The first frame looks straight at the hero, wherever the camera was put.
    auto view = AdvanceCamera2D(settings, state, std::array<double, 2>{3.0, 1.0}, 0, 0, 5.0, 2.0, 0, 0.0);
    EXPECT_DOUBLE_EQ(view.x, 3.0);
    EXPECT_DOUBLE_EQ(view.y, 1.0);
    EXPECT_DOUBLE_EQ(view.halfHeight, 5.0);
    // Inside the dead zone the camera holds; past it, it keeps the hero at its edge.
    view = AdvanceCamera2D(settings, state, std::array<double, 2>{3.8, 1.0}, 0, 0, 5.0, 2.0, 0, 0.1);
    EXPECT_DOUBLE_EQ(view.x, 3.0);
    view = AdvanceCamera2D(settings, state, std::array<double, 2>{6.0, 2.0}, 0, 0, 5.0, 2.0, 0, 0.1);
    EXPECT_DOUBLE_EQ(view.x, 5.0);
    EXPECT_DOUBLE_EQ(view.y, 2.0);

    // Smoothing goes part of the way, more the longer the frame.
    settings.smoothing = 0.5;
    settings.deadZone = {0.0, 0.0};
    RuntimeCamera2DState eased;
    (void)AdvanceCamera2D(settings, eased, std::array<double, 2>{0.0, 0.0}, 0, 0, 5.0, 2.0, 0, 0.0);
    view = AdvanceCamera2D(settings, eased, std::array<double, 2>{10.0, 0.0}, 0, 0, 5.0, 2.0, 0, 0.1);
    EXPECT_GT(view.x, 0.0);
    EXPECT_LT(view.x, 10.0);
    const auto first = view.x;
    view = AdvanceCamera2D(settings, eased, std::array<double, 2>{10.0, 0.0}, 0, 0, 5.0, 2.0, 0, 0.1);
    EXPECT_GT(view.x, first);

    // Bounds keep the whole view inside: 10 m tall, 20 m wide here.
    settings.smoothing = 0.0;
    settings.bounded = true;
    settings.boundsMin = {0.0, 0.0};
    settings.boundsMax = {100.0, 20.0};
    RuntimeCamera2DState held;
    view = AdvanceCamera2D(settings, held, std::array<double, 2>{-50.0, -50.0}, 0, 0, 5.0, 2.0, 0, 0.0);
    EXPECT_DOUBLE_EQ(view.x, 10.0);
    EXPECT_DOUBLE_EQ(view.y, 5.0);
    // With nothing to follow it stays where it was put, still in bounds.
    RuntimeCamera2DState still;
    view = AdvanceCamera2D(settings, still, std::nullopt, 40.0, 8.0, 5.0, 2.0, 0, 0.0);
    EXPECT_DOUBLE_EQ(view.x, 40.0);
    EXPECT_DOUBLE_EQ(view.y, 8.0);
}

TEST(RuntimeCamera2DTests, PixelArtIsEnlargedByAWholeNumberAndMovesByWholePixels)
{
    RuntimeCamera2D settings;
    settings.pixelsPerUnit = 16.0;
    RuntimeCamera2DState state;
    // A 720 pixel tall window and a 10 m view: 72 screen pixels a meter is
    // 4.5 times the art; it is shown 5 times, a little closer.
    auto view = AdvanceCamera2D(settings, state, std::array<double, 2>{1.03, 0.0}, 0, 0, 5.0, 16.0 / 9.0, 720, 0.0);
    EXPECT_DOUBLE_EQ(view.halfHeight, 720.0 / (2.0 * 80.0));
    EXPECT_DOUBLE_EQ(view.x, 82.0 / 80.0);
    // A tiny window still shows the art at least once.
    RuntimeCamera2DState small;
    view = AdvanceCamera2D(settings, small, std::nullopt, 0, 0, 50.0, 1.0, 100, 0.0);
    EXPECT_DOUBLE_EQ(view.halfHeight, 100.0 / 32.0);
}
