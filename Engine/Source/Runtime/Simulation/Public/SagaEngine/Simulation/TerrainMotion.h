// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEngine/Math/HeightField.h"
#include "SagaEngine/Physics/PhysicsTypes.h"
#include "SagaEngine/Simulation/FixedMotion.h"
#include <cmath>
#include <cstdint>
#include <optional>
#include <span>

namespace SagaEngine::Simulation
{
struct TerrainMotionConfig
{
    double gravity = Physics::kDefaultGravity;
    double jumpSpeed = 5.0;
    double snapDown = 0.15; // Stick to small downhill changes, fall off larger drops.
    float maxSlopeDegrees = 50.f; // Move only, measured from horizontal.
};

struct TerrainMoveResult
{
    bool blocked{};
    Math::Vec3 normal{}; // First blocking surface, even after sliding.
};

/// Point-foot controller. Horizontal integration uses Q32.32, terrain contact
/// and vertical motion use floating point. No body radius or rigid contacts.
struct TerrainMotion
{
    double footY{};
    double velocityY{};
    bool grounded{};

    /// Integrate XZ, sweep every crossed face and slide once along a steep
    /// contour. Pass contiguous, non-overlapping tiles with matching seams.
    /// Invalid input or missing terrain returns nullopt without changing either
    /// state. A blocked move still advances gravity and consumes the tick.
    [[nodiscard]] std::optional<TerrainMoveResult> Move(
        FixedMotion& horizontal, std::span<const Math::HeightField* const> tiles,
        Math::Deterministic::FixedVec3 input, Math::Deterministic::Fixed16 speed,
        std::uint32_t hz, bool jump = false, const TerrainMotionConfig& cfg = {}) noexcept;

    /// Vertical-only compatibility path for callers that already resolved XZ.
    /// Jump is a one-tick request. Missing terrain or invalid state/settings
    /// leave the controller unchanged. The caller owns tile selection.
    [[nodiscard]] bool Step(const Math::HeightField& terrain, double x, double z,
                            std::uint32_t hz, bool jump = false,
                            const TerrainMotionConfig& cfg = {}) noexcept
    {
        const auto sample = terrain.Sample(x,z);
        const auto flight = Flight(hz,jump,cfg);
        if (!sample || !flight) return false;
        Land(*flight,sample->height,cfg);
        return true;
    }

private:
    struct VerticalStep { double footY, velocityY; bool followGround; };
    [[nodiscard]] std::optional<VerticalStep> Flight(std::uint32_t hz, bool jump,
                                                   const TerrainMotionConfig& cfg) const noexcept
    {
        if (!hz || !std::isfinite(footY) || !std::isfinite(velocityY) ||
            !std::isfinite(cfg.gravity) || cfg.gravity > 0 ||
            !std::isfinite(cfg.jumpSpeed) || cfg.jumpSpeed < 0 ||
            !std::isfinite(cfg.snapDown) || cfg.snapDown < 0) return {};

        const bool takeoff = grounded && jump && cfg.jumpSpeed > 0;
        const double v = takeoff ? cfg.jumpSpeed : velocityY;
        const double dt = 1.0/hz;
        const double nextV = v + cfg.gravity*dt;
        const double nextY = footY + (v + 0.5*cfg.gravity*dt)*dt;
        if (!std::isfinite(nextY) || !std::isfinite(nextV)) return {};
        return VerticalStep{nextY,nextV,grounded && !takeoff};
    }

    void Land(VerticalStep flight, float height, const TerrainMotionConfig& cfg) noexcept
    {
        if ((flight.followGround && footY-height <= cfg.snapDown) || flight.footY <= height)
            *this = {height,0,true};
        else
            *this = {flight.footY,flight.velocityY,false};
    }
};
} // namespace SagaEngine::Simulation
