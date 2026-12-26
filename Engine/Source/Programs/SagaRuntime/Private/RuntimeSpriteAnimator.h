// SPDX-License-Identifier: MPL-2.0
/// @file RuntimeSpriteAnimator.h
/// @brief Which picture of a sprite's flipbook shows now.

#pragma once

#include <SagaRuntime/Play/RuntimePlayContracts.hpp>

#include <cstddef>
#include <deque>
#include <string>
#include <string_view>

namespace SagaRuntime::Play
{
/// Which way a sprite seen from above last faced.
enum class RuntimeSpriteFacing
{
    Down,
    Up,
    Side,
};

/// One sprite's place in its flipbook, kept from frame to frame.
struct RuntimeSpriteAnimatorState
{
    static constexpr std::size_t kNone = static_cast<std::size_t>(-1);

    std::size_t clip = kNone;
    double time = 0.0;
    bool facingLeft = false;
    RuntimeSpriteFacing facing = RuntimeSpriteFacing::Down;
    bool hasLastPosition = false;
    double lastX = 0.0;
    double lastY = 0.0;
    /// The clip a script plays, by name; empty while the animation chooses.
    std::string played;
    /// How fast a played clip runs; 1 as made.
    double speed = 1.0;
    /// The clip's frame shown last, from 0; kNone before one shows.
    std::size_t frame = kNone;
    /// Events shown and not yet taken by a script, oldest first.
    std::deque<std::string> events;
};

/// What to draw this frame.
struct RuntimeSpriteFrame
{
    const RuntimeMeshRenderer* picture = nullptr;
    /// Whether to mirror the sprite across, on top of its own flipX, to
    /// face the way it moves.
    bool faceLeft = false;
};

/// Events kept for a sprite that no script asks about; older ones go.
inline constexpr std::size_t kMaximumSpriteEvents = 32;

/// Moves the flipbook on by `seconds`. `x` and `y` are where the sprite
/// stands now: with followMotion, how far it moved since the last frame
/// picks the "idle", "run", "jump" or "fall" clip when it has one (seen from
/// above, "walk-" and "idle-" with "up", "down" or "side"), and the clip it
/// plays otherwise. A clip a script plays comes first. A clip that is picked
/// again keeps playing; a new one starts from its first frame. A clip that
/// does not loop stops on its last frame, or, when a script played it, hands
/// the choice back. Each frame that shows adds its events to the state.
[[nodiscard]] RuntimeSpriteFrame AdvanceSpriteAnimation(const RuntimeSpriteAnimation& animation,
                                                        RuntimeSpriteAnimatorState& state,
                                                        double x, double y, double seconds);

/// Plays the clip `clip` at `speed`, ahead of what the animation would
/// choose. Playing the clip that already plays only changes its speed.
/// False, and nothing changes, when there is no such clip or the speed is
/// not from above 0 to 10.
bool PlaySpriteClip(const RuntimeSpriteAnimation& animation, RuntimeSpriteAnimatorState& state,
                    std::string_view clip, double speed);
/// Gives the choice of clip back to the animation.
void StopSpriteClip(RuntimeSpriteAnimatorState& state);
/// Whether `clip` is the clip that shows now, or a script just played it.
[[nodiscard]] bool SpriteClipShowing(const RuntimeSpriteAnimation& animation,
                                     const RuntimeSpriteAnimatorState& state, std::string_view clip);
/// The frame showing now, from 1; 0 before one shows.
[[nodiscard]] int SpriteFrameShowing(const RuntimeSpriteAnimatorState& state);
/// Takes the oldest event `name` that showed; false when none is waiting.
bool TakeSpriteEvent(RuntimeSpriteAnimatorState& state, std::string_view name);
} // namespace SagaRuntime::Play
