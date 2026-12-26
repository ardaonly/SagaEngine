// SPDX-License-Identifier: MPL-2.0
/// @file RuntimeSpriteAnimator.h
/// @brief Which picture of a sprite's flipbook shows now.

#pragma once

#include <SagaRuntime/Play/RuntimePlayContracts.hpp>

#include <cstddef>

namespace SagaRuntime::Play
{
/// One sprite's place in its flipbook, kept from frame to frame.
struct RuntimeSpriteAnimatorState
{
    std::size_t clip = static_cast<std::size_t>(-1);
    double time = 0.0;
    bool facingLeft = false;
    bool hasLastPosition = false;
    double lastX = 0.0;
    double lastY = 0.0;
};

/// What to draw this frame.
struct RuntimeSpriteFrame
{
    const RuntimeMeshRenderer* picture = nullptr;
    /// Whether to mirror the sprite across, on top of its own flipX, to
    /// face the way it moves.
    bool faceLeft = false;
};

/// Moves the flipbook on by `seconds`. `x` and `y` are where the sprite
/// stands now: with followMotion, how far it moved since the last frame
/// picks the "idle", "run", "jump" or "fall" clip when it has one, and the
/// clip it plays otherwise. A clip that is picked again keeps playing; a new
/// one starts from its first frame. A clip that does not loop stops on its
/// last frame.
[[nodiscard]] RuntimeSpriteFrame AdvanceSpriteAnimation(const RuntimeSpriteAnimation& animation,
                                                        RuntimeSpriteAnimatorState& state,
                                                        double x, double y, double seconds);
} // namespace SagaRuntime::Play
