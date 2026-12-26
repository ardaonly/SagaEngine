// SPDX-License-Identifier: MPL-2.0
/// @file RuntimeCamera2D.h
/// @brief Where a 2D camera looks from, frame by frame.

#pragma once

#include <SagaRuntime/Play/RuntimePlayContracts.hpp>

#include <optional>

namespace SagaRuntime::Play
{
/// A camera's place on the X/Y plane, kept from frame to frame.
struct RuntimeCamera2DState
{
    bool started = false;
    double x = 0.0;
    double y = 0.0;
};

/// What the camera shows this frame.
struct RuntimeCamera2DView
{
    double x = 0.0;
    double y = 0.0;
    /// Half the height it shows, in meters.
    double halfHeight = 1.0;
};

/// Moves the camera on by `seconds` towards what it follows (`target`,
/// when the object exists), from where it was put (`placedX`, `placedY`)
/// on the first frame. The followed object may move inside the dead zone
/// before the camera moves; smoothing eases the camera after it; the view
/// stays inside the bounds. With pixels per unit the view's height is
/// chosen so each art pixel is a whole number of screen pixels, close to
/// the camera's own size, and the camera moves by whole screen pixels.
[[nodiscard]] RuntimeCamera2DView AdvanceCamera2D(const RuntimeCamera2D& settings, RuntimeCamera2DState& state,
                                                  std::optional<std::array<double, 2>> target,
                                                  double placedX, double placedY, double orthographicSize,
                                                  double aspect, int screenHeight, double seconds);
} // namespace SagaRuntime::Play
