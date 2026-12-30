// SPDX-License-Identifier: MPL-2.0
/// @file RuntimeScreenFit.h
/// @brief How the game's picture fits the window it is drawn in.

#pragma once

#include <SagaRuntime/Play/RuntimePlayContracts.hpp>

#include <cstdint>

namespace SagaRuntimeApp
{
/// What a frame draws for the project's screen in a window of a given size.
struct RuntimeScreenFit
{
    /// The window's width over its height; every projection uses it.
    float aspect = 1.0f;
    /// How many times taller than the camera's own view the projection is.
    /// Above 1 only when a window is narrower than the game's shape.
    float grow = 1.0f;
    /// The share of the window's width each black bar takes at the sides.
    float sideBars = 0.0f;
    /// The share of the window's height each black bar takes above and below.
    float topBars = 0.0f;
    /// The shape the camera frames: the game's own when the picture keeps
    /// its shape, the window's when it fills it.
    double gameAspect = 1.0;
    /// The height in pixels of the part of the window the game shows.
    std::uint32_t gameHeight = 0;

    [[nodiscard]] bool HasBars() const noexcept { return sideBars > 0.0f || topBars > 0.0f; }
};

/// The fit for a window of `width` by `height` pixels. Without a screen, or
/// when the picture fills the window, the camera sees the window's shape.
[[nodiscard]] RuntimeScreenFit FitGameScreen(std::uint32_t width, std::uint32_t height,
    const SagaRuntime::Play::GameScreenSettings* screen) noexcept;
} // namespace SagaRuntimeApp
