// SPDX-License-Identifier: MPL-2.0
#include <SagaEngine/UI/UiViewport.h>
#include <gtest/gtest.h>

namespace SagaEngine::UI
{
TEST(UiViewportTests, BorderBoxMustFitCompletelyInPhysicalViewport)
{
    const UiElementBounds exact{0.5f, 1.5f, 9.5f, 8.5f};
    EXPECT_TRUE(exact.FitsViewport(10, 10));
    EXPECT_FALSE(exact.FitsViewport(9, 10));
    EXPECT_FALSE(exact.FitsViewport(10, 9));
    EXPECT_FALSE(exact.FitsViewport(0, 0));
    using Limits = std::numeric_limits<float>;
    for (auto box : {UiElementBounds{-1, 0, 2, 2}, UiElementBounds{0, 0, 0, 2},
                     UiElementBounds{0, 0, 1, -1}, UiElementBounds{Limits::quiet_NaN(), 0, 2, 2},
                     UiElementBounds{0, 0, Limits::infinity(), 2},
                     UiElementBounds{Limits::max(), 0, Limits::max(), 2}})
        EXPECT_FALSE(box.FitsViewport(10, 10));
}

TEST(UiViewportTests, DensitySeparatesNativeAndReferenceScaling)
{
    UiViewport viewport{3440, 1440, 2.0f};
    auto& p = viewport.scaling;
    EXPECT_FLOAT_EQ(viewport.Density(), 2);
    p.mode = UiScaleMode::Fixed;
    EXPECT_FLOAT_EQ(viewport.Density(), 1);
    p.mode = UiScaleMode::MatchWidth;
    EXPECT_FLOAT_EQ(viewport.Density(), 3440.f / 1920);
    for (auto mode : {UiScaleMode::MatchHeight, UiScaleMode::ShortestSide, UiScaleMode::Fit})
    {
        p.mode = mode;
        EXPECT_FLOAT_EQ(viewport.Density(), 1440.f / 1080);
    }
    p.userScale = 1.5f;
    EXPECT_FLOAT_EQ(viewport.Density(), 2);
    viewport.width = 480;
    EXPECT_FLOAT_EQ(viewport.Density(), 0.75f * 1.5f);
    p.mode = UiScaleMode::MatchHeight;
    p.maximum = 1.25f;
    EXPECT_FLOAT_EQ(viewport.Density(), 1.25f * 1.5f);
    p.referenceHeight = 0;
    EXPECT_FLOAT_EQ(viewport.Density(), 3);
    p.userScale = std::numeric_limits<float>::quiet_NaN();
    viewport.pixelRatio = 0;
    EXPECT_FLOAT_EQ(viewport.Density(), 1);
}

TEST(UiViewportTests, PointerUsesActualPixelsPerAxisAndIgnoresPlayerZoom)
{
    UiViewport viewport{1920, 1080, 1.5f};
    viewport.scaling.userScale = 2;
    int x = 640, y = 360;
    auto map = UiViewportMapping::Fit(viewport, 1280, 720, 1920, 1080);
    ASSERT_TRUE(map.MapPointer(x, y));
    EXPECT_EQ(x, 960);
    EXPECT_EQ(y, 540);
    map = UiViewportMapping::Fit(viewport, 1280, 900, 1920, 1080);
    x = -1;
    y = 450;
    ASSERT_TRUE(map.MapPointer(x, y));
    EXPECT_EQ(x, -2);
    EXPECT_EQ(y, 540);
    map = UiViewportMapping::Fit(viewport, 1280, 720, 0, 0);
    EXPECT_FALSE(map.MapPointer(x, y));
}

TEST(UiViewportTests, PreviewPreservesAspectAndDoesNotClampLetterboxClicks)
{
    UiViewport viewport{1920, 1080};
    auto map = UiViewportMapping::Fit(viewport, 1280, 960, 2560, 1920);
    EXPECT_NEAR(map.top, 240, 0.01f);
    int x = 640, y = 119;
    ASSERT_TRUE(map.MapPointer(x, y));
    EXPECT_LT(y, 0);
    const auto safe = viewport.SafeBounds(0.05f);
    EXPECT_FLOAT_EQ(safe.x, 96);
    EXPECT_FLOAT_EQ(safe.y, 54);
    EXPECT_FLOAT_EQ(safe.width, 1728);
    EXPECT_FLOAT_EQ(safe.height, 972);
    EXPECT_EQ(viewport.SafeBounds(-1).width, 1920);
}

TEST(UiViewportTests, ResolutionAndDensityMatrixKeepsPreviewCenterStable)
{
    for (auto viewport : {UiViewport{1024, 768}, UiViewport{1280, 720},
                          UiViewport{1920, 1080}, UiViewport{1920, 1200},
                          UiViewport{2560, 1440}, UiViewport{3440, 1440},
                          UiViewport{3840, 2160}})
    {
        for (float density : {1.f, 1.25f, 1.5f, 2.f})
        {
            viewport.pixelRatio = density;
            EXPECT_FLOAT_EQ(viewport.Density(), density);
            auto map = UiViewportMapping::Fit(viewport, 1280, 720, 1920, 1080);
            int x = 640, y = 360;
            ASSERT_TRUE(map.MapPointer(x, y));
            EXPECT_NEAR(x, viewport.width / 2, 1);
            EXPECT_NEAR(y, viewport.height / 2, 1);
        }
    }
}
} // namespace SagaEngine::UI
