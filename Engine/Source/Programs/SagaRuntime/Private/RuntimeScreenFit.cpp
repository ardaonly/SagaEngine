// SPDX-License-Identifier: MPL-2.0
#include "RuntimeScreenFit.h"

#include <cmath>

namespace SagaRuntimeApp
{
RuntimeScreenFit FitGameScreen(const std::uint32_t width, const std::uint32_t height,
    const SagaRuntime::Play::GameScreenSettings* screen) noexcept
{
    RuntimeScreenFit fit;
    if (!width || !height) return fit;
    const double window = static_cast<double>(width) / static_cast<double>(height);
    fit.aspect = static_cast<float>(window);
    fit.gameAspect = window;
    fit.gameHeight = height;
    if (!screen || screen->scaling != SagaRuntime::Play::GameScreenScaling::KeepAspect) return fit;
    const double game = screen->Aspect();
    if (!(game > 0.0) || !std::isfinite(game)) return fit;
    fit.gameAspect = game;
    // A difference smaller than a pixel needs no bar.
    if (std::abs(window - game) * static_cast<double>(height) < 1.0) return fit;
    if (window > game)
        fit.sideBars = static_cast<float>((1.0 - game / window) * 0.5);
    else
    {
        fit.grow = static_cast<float>(game / window);
        fit.topBars = static_cast<float>((1.0 - window / game) * 0.5);
        fit.gameHeight = static_cast<std::uint32_t>(std::lround(height * window / game));
    }
    return fit;
}
} // namespace SagaRuntimeApp
