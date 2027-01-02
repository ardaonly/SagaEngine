// SPDX-License-Identifier: MPL-2.0
/// @file RuntimeCharacterAnimator.h
/// @brief Which animations of a character show now, and the pose they make.

#pragma once

#include <SagaEngine/Animation/Skeleton.h>
#include <SagaEngine/Resources/Formats/CharacterModel.h>
#include <SagaRuntime/Play/RuntimePlayContracts.hpp>

#include <cstddef>
#include <deque>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace SagaRuntime::Play
{
/// One character's place in its animations, kept from frame to frame.
struct RuntimeCharacterAnimatorState
{
    static constexpr std::size_t kNone = static_cast<std::size_t>(-1);

    /// The clip a script keeps playing; empty for the character's own choice.
    std::string held;
    double heldSpeed = 1.0;
    /// The clip a script plays once over it; empty when it is over.
    std::string once;
    double onceSpeed = 1.0;
    /// How fast all of its clips run.
    double pace = 1.0;
    bool paused = false;
    /// The seconds the next change takes, when a script chose them.
    std::optional<double> nextChange;

    /// The clip that shows, whether it plays once over another, where in it
    /// the character is and how long it is, in seconds.
    std::size_t clip = kNone;
    bool clipOnce = false;
    bool finished = false;
    double time = 0.0;
    double length = 0.0;

    /// The clip it changes from, which keeps moving while the other comes in;
    /// kNone when it changes from `still`, the pose an interrupted change left.
    std::size_t previous = kNone;
    bool previousLoops = false;
    double previousTime = 0.0;
    double previousSpeed = 1.0;
    std::vector<SagaEngine::Animation::LocalPose> still;
    double changeSeconds = 0.0; ///< 0 when it is not changing.
    double changed = 0.0;

    /// Clips that ended and no script asked about yet, oldest first.
    std::deque<std::string> ended;

    /// The joints now; skinMatrices is empty before the first frame.
    SagaEngine::Animation::PoseBuffer pose;
};

/// Ended clips kept for a character that no script asks about; older ones go.
inline constexpr std::size_t kMaximumEndedClips = 32;
inline constexpr double kMaximumCharacterSpeed = 10.0;
inline constexpr double kMaximumCharacterChange = 5.0;

/// Moves the character on by `seconds` and makes its pose. Its own choice
/// plays until a script keeps another clip, and a clip played once goes over
/// both. Each change moves softly from one to the other. A clip that does not
/// repeat rests on its last pose.
void AdvanceCharacter(const RuntimeCharacterAnimation& animation, const SagaEngine::Resources::CharacterRig& rig,
                      RuntimeCharacterAnimatorState& state, double seconds);

/// Keeps playing `clip` from now on. Asking for the clip that is kept already
/// only changes its speed, so a script may ask every frame. False, and nothing
/// changes, for an unknown clip or a speed that is not above 0 and up to 10.
bool KeepCharacterClip(const RuntimeCharacterAnimation& animation, RuntimeCharacterAnimatorState& state,
                       std::string_view clip, double speed);
/// Plays `clip` once, then goes back to what the character did.
bool PlayCharacterClipOnce(const RuntimeCharacterAnimation& animation, RuntimeCharacterAnimatorState& state,
                           std::string_view clip, double speed);
/// Gives the choice of clip back to the character.
void StopCharacterClip(RuntimeCharacterAnimatorState& state);
/// Whether `clip` is what the character does now and it is not over.
[[nodiscard]] bool CharacterClipShowing(const RuntimeCharacterAnimation& animation,
                                        const RuntimeCharacterAnimatorState& state, std::string_view clip);
/// How much of the clip that shows is over, from 0 to 1.
[[nodiscard]] double CharacterClipProgress(const RuntimeCharacterAnimatorState& state);
/// Takes one end of `clip`; false when it did not end since the last look.
bool TakeEndedCharacterClip(RuntimeCharacterAnimatorState& state, std::string_view clip);
} // namespace SagaRuntime::Play
