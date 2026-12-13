// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEngine/Math/HeightField.h"
#include "SagaEngine/Physics/PhysicsTypes.h"
#include <cmath>
#include <cstdint>

namespace SagaEngine::Simulation
{
struct TerrainMotionConfig
{
    double gravity = Physics::kDefaultGravity;
    double jumpSpeed = 5.0;
    double snapDown = 0.15; // Stick to small downhill changes, fall off larger drops.
};

/// Vertical point-foot controller alongside horizontal motion. Sample the tile
/// containing the destination XZ once per fixed tick. No lateral blocking,
/// body radius, or rigid-body contacts. Y is floating point, separate from Q32.32.
struct TerrainMotion
{
    double footY{};
    double velocityY{};
    bool grounded{};

    /// Jump is a one-tick request. Missing terrain or invalid state/settings
    /// leave the controller unchanged. The caller owns tile selection.
    [[nodiscard]] bool Step(const Math::HeightField& terrain, double x, double z,
                            std::uint32_t hz, bool jump = false,
                            const TerrainMotionConfig& cfg = {}) noexcept
    {
        if (!hz || !std::isfinite(footY) || !std::isfinite(velocityY) ||
            !std::isfinite(cfg.gravity) || cfg.gravity > 0 ||
            !std::isfinite(cfg.jumpSpeed) || cfg.jumpSpeed < 0 ||
            !std::isfinite(cfg.snapDown) || cfg.snapDown < 0) return false;
        const auto sample = terrain.Sample(x,z);
        if (!sample) return false;

        const bool takeoff = grounded && jump && cfg.jumpSpeed > 0;
        const double v = takeoff ? cfg.jumpSpeed : velocityY;
        const double dt = 1.0/hz;
        const double nextV = v + cfg.gravity*dt;
        const double nextY = footY + (v + 0.5*cfg.gravity*dt)*dt;
        if (!std::isfinite(nextY) || !std::isfinite(nextV)) return false;
        const bool follow = grounded && !takeoff && footY-sample->height <= cfg.snapDown;
        if (follow || nextY <= sample->height)
            *this = {sample->height,0,true};
        else
            *this = {nextY,nextV,false};
        return true;
    }
};
} // namespace SagaEngine::Simulation
