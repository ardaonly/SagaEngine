// SPDX-License-Identifier: MPL-2.0

#include "RuntimeScreenFit.h"

#include <gtest/gtest.h>

using SagaRuntime::Play::GameScreenScaling;
using SagaRuntime::Play::GameScreenSettings;
using SagaRuntimeApp::FitGameScreen;

TEST(RuntimeScreenFitTests, WithoutAScreenThePictureFillsTheWindow)
{
    const auto fit = FitGameScreen(1600, 900, nullptr);
    EXPECT_FLOAT_EQ(fit.aspect, 16.0f / 9.0f);
    EXPECT_FLOAT_EQ(fit.grow, 1.0f);
    EXPECT_FALSE(fit.HasBars());
    EXPECT_EQ(fit.gameHeight, 900U);

    GameScreenSettings square;
    square.width = square.height = 1000;
    const auto filled = FitGameScreen(1600, 900, &square);
    EXPECT_FALSE(filled.HasBars()) << "Fill shows more to the sides";
    EXPECT_DOUBLE_EQ(filled.gameAspect, 1600.0 / 900.0);
}

TEST(RuntimeScreenFitTests, AWiderWindowGetsBarsAtTheSides)
{
    GameScreenSettings screen;
    screen.width = 1024;
    screen.height = 768;
    screen.scaling = GameScreenScaling::KeepAspect;
    const auto fit = FitGameScreen(1920, 1080, &screen);
    EXPECT_FLOAT_EQ(fit.grow, 1.0f);
    // A 4:3 picture is 1440 of the 1920 pixels; 240 on each side are bars.
    EXPECT_NEAR(fit.sideBars, 240.0f / 1920.0f, 1e-6f);
    EXPECT_FLOAT_EQ(fit.topBars, 0.0f);
    EXPECT_DOUBLE_EQ(fit.gameAspect, 4.0 / 3.0);
    EXPECT_EQ(fit.gameHeight, 1080U);
}

TEST(RuntimeScreenFitTests, ATallerWindowSeesTheSameWidthWithBarsAboveAndBelow)
{
    GameScreenSettings screen;
    screen.scaling = GameScreenScaling::KeepAspect; // 1280 by 720
    const auto fit = FitGameScreen(1000, 1000, &screen);
    // The view grows taller so the game's whole width still fits.
    EXPECT_NEAR(fit.grow, 16.0f / 9.0f, 1e-6f);
    EXPECT_NEAR(fit.topBars, (1.0f - 9.0f / 16.0f) * 0.5f, 1e-6f);
    EXPECT_FLOAT_EQ(fit.sideBars, 0.0f);
    EXPECT_EQ(fit.gameHeight, 563U);
}

TEST(RuntimeScreenFitTests, TheGamesOwnShapeNeedsNoBars)
{
    GameScreenSettings screen;
    screen.scaling = GameScreenScaling::KeepAspect;
    EXPECT_FALSE(FitGameScreen(1920, 1080, &screen).HasBars());
    EXPECT_FALSE(FitGameScreen(1281, 720, &screen).HasBars()) << "less than a pixel off";
    EXPECT_FALSE(FitGameScreen(0, 0, &screen).HasBars());
}
