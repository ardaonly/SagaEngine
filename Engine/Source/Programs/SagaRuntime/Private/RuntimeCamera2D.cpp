// SPDX-License-Identifier: MPL-2.0

#include "RuntimeCamera2D.h"

#include <algorithm>
#include <cmath>

namespace SagaRuntime::Play
{
namespace
{
/// Moves `at` only as far as keeps `target` inside `half` either side of it.
double Follow(double at, double target, double half)
{
    if (target > at + half) return target - half;
    if (target < at - half) return target + half;
    return at;
}

double Clamp(double value, double low, double high)
{
    // A view wider than the bounds sits in their middle.
    return low > high ? (low + high) / 2.0 : std::clamp(value, low, high);
}
} // namespace

RuntimeCamera2DView AdvanceCamera2D(const RuntimeCamera2D& settings, RuntimeCamera2DState& state,
                                    const std::optional<std::array<double, 2>> target,
                                    const double placedX, const double placedY, const double orthographicSize,
                                    double aspect, const int screenHeight, double seconds)
{
    if (!std::isfinite(seconds) || seconds < 0.0) seconds = 0.0;
    if (!(aspect > 0.0) || !std::isfinite(aspect)) aspect = 1.0;
    RuntimeCamera2DView view;
    view.halfHeight = orthographicSize > 0.0 ? orthographicSize : 5.0;
    double scale = 0.0; // screen pixels per meter, when pixel perfect
    if (settings.pixelsPerUnit > 0.0 && screenHeight > 0)
    {
        // The whole-number zoom that shows closest to the camera's own height.
        const auto zoom = std::max(1.0, std::round(screenHeight / (2.0 * view.halfHeight * settings.pixelsPerUnit)));
        scale = settings.pixelsPerUnit * zoom;
        view.halfHeight = screenHeight / (2.0 * scale);
    }

    if (!state.started)
    {
        state.started = true;
        state.x = placedX;
        state.y = placedY;
        // The first frame already looks at what it follows.
        if (target)
        {
            state.x = (*target)[0] + settings.offset[0];
            state.y = (*target)[1] + settings.offset[1];
        }
    }
    else if (target)
    {
        const auto wantX = Follow(state.x, (*target)[0] + settings.offset[0], settings.deadZone[0] / 2.0);
        const auto wantY = Follow(state.y, (*target)[1] + settings.offset[1], settings.deadZone[1] / 2.0);
        // Framerate independent easing: the same share of the way each second.
        const auto share = settings.smoothing > 0.0 ? 1.0 - std::exp(-seconds / settings.smoothing) : 1.0;
        state.x += (wantX - state.x) * share;
        state.y += (wantY - state.y) * share;
    }
    if (settings.bounded)
    {
        const auto halfWidth = view.halfHeight * aspect;
        state.x = Clamp(state.x, settings.boundsMin[0] + halfWidth, settings.boundsMax[0] - halfWidth);
        state.y = Clamp(state.y, settings.boundsMin[1] + view.halfHeight, settings.boundsMax[1] - view.halfHeight);
    }
    view.x = state.x;
    view.y = state.y;
    // Snapped for drawing only, so the easing itself stays smooth.
    if (scale > 0.0)
    {
        view.x = std::round(view.x * scale) / scale;
        view.y = std::round(view.y * scale) / scale;
    }
    return view;
}
} // namespace SagaRuntime::Play
