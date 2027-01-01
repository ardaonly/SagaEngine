// SPDX-License-Identifier: MPL-2.0
/// @file RuntimeGameClock.h
/// @brief Converts real time into fixed simulation steps for a single scene.
#pragma once

#include <algorithm>
#include <cmath>

namespace SagaRuntimeApp
{
class RuntimeGameClock final
{
public:
    static constexpr double MaxSpeed = 4.0;
    [[nodiscard]] double Speed() const noexcept { return paused_ || freeze_ > 0.0 ? 0.0 : speed_; }
    [[nodiscard]] double RealSeconds() const noexcept { return realSeconds_; }

    bool SetSpeed(double speed) noexcept
    {
        if (!std::isfinite(speed) || speed < 0.0 || speed > MaxSpeed) return false;
        if (speed > 0.0) speed_ = speed;
        paused_ = speed == 0.0;
        freeze_ = 0.0;
        return true;
    }

    void Resume() noexcept { paused_ = false; freeze_ = 0.0; }

    bool Freeze(double seconds) noexcept
    {
        if (!std::isfinite(seconds) || seconds <= 0.0) return false;
        freeze_ = seconds;
        return true;
    }

    /// A timed freeze spends real seconds even when the game is at a standstill.
    /// Preserve the part of the last interval after the freeze expires.
    double Advance(double seconds) noexcept
    {
        realSeconds_ += seconds;
        const auto frozen = std::min(freeze_, seconds);
        freeze_ -= frozen;
        // C# sends floats. Round away the residual of e.g. 0.1f after six ticks.
        if (freeze_ < 1e-7) freeze_ = 0.0;
        return (seconds - frozen) * Speed();
    }

private:
    double speed_ = 1.0;
    double freeze_ = 0.0;
    double realSeconds_ = 0.0;
    bool paused_ = false;
};
} // namespace SagaRuntimeApp
