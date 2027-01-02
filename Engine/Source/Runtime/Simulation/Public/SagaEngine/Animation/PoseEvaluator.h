// SPDX-License-Identifier: MPL-2.0
/// @file PoseEvaluator.h
/// @brief Samples an animation clip and computes the final bone matrices.
///
/// Layer  : SagaEngine / Animation
/// Purpose: The PoseEvaluator is the bridge between animation data and
///          the GPU skinning pipeline.  Given a Skeleton, a Clip, and a
///          playback time, it:
///            1. Samples each channel to produce per-joint local TRS.
///            2. Walks the joint hierarchy to accumulate world matrices.
///            3. Multiplies by inverse bind matrices to produce the final
///               skin matrix palette ready for GPU upload.

#pragma once

#include <optional>
#include <vector>
#include "SagaEngine/Animation/AnimationClip.h"
#include "SagaEngine/Animation/Skeleton.h"

namespace SagaEngine::Animation
{

/// Animation playback state for one skeleton instance.
struct AnimationState
{
    const AnimationClip* clip     = nullptr; ///< Borrowed. Keep its address stable until replaced or stopped.
    float                time     = 0.0f;   ///< Current playback position (seconds).
    float                speed    = 1.0f;   ///< Per-instance multiplier. Negative plays backwards.
    bool                 playing  = false;

    /// Start at zero, or at the end for a reversed one-shot. Selecting the same
    /// pointer preserves time and playing unless restart is true. Zero duration
    /// holds the first pose. Null clips and negative or non-finite durations
    /// return false without changing the selection.
    [[nodiscard]] bool SelectClip(const AnimationClip* next, bool restart = false) noexcept;

    /// Clear the clip and reset the clock and speed. EvaluatePose uses the rest pose.
    void Stop() noexcept;

    /// Advance by elapsed seconds. Ignore nonpositive or invalid steps.
    /// Loops wrap into [0, duration). One-shots hold their final pose.
    void Tick(float dt) noexcept;
};

/// Sample the clip at the current time, compute hierarchy, produce
/// the final skin matrices (world * inverseBind) in outBuffer.skinMatrices.
/// Call after AnimationState::Tick().
void EvaluatePose(const Skeleton&      skeleton,
                  const AnimationState& state,
                  PoseBuffer&           outBuffer) noexcept;

/// The steps of EvaluatePose on their own, for a pose mixed from several clips:
/// sample each clip, blend the local poses, then build the skin palette once.

/// Sample the clip at the state's time into joint-local transforms. Joints the
/// clip does not move, and a state without a clip, keep the rest pose.
void SamplePose(const Skeleton& skeleton, const AnimationState& state, std::vector<LocalPose>& out);

/// Move `pose` towards `target`: 0 leaves it, 1 makes it the target. Rotations
/// turn the short way. Joints that only one of them has are left alone.
void BlendPose(std::vector<LocalPose>& pose, const std::vector<LocalPose>& target, float amount) noexcept;

/// Build skinMatrices from the buffer's localPoses.
void ComputeSkinMatrices(const Skeleton& skeleton, PoseBuffer& buffer);

/// Consecutive shoulder, elbow and hand joints. Both points use the shoulder
/// parent's coordinates (model coordinates when the shoulder is a root).
struct TwoBoneIK
{
    std::uint8_t shoulder, elbow, hand;
    Math::Vec3 target, pole;
    /// Symmetric forearm twist limit relative to the rest rotation (radians).
    std::optional<float> maxTwistRadians{};
};

/// Sample the clip, solve the limb, then build the skin palette once. Rejects
/// invalid chains, zero-length segments and scaled shoulder/elbow poses.
/// On rejection, returns false and produces the ordinary sampled pose.
[[nodiscard]] bool EvaluatePose(const Skeleton& skeleton, const AnimationState& state,
                                PoseBuffer& outBuffer, const TwoBoneIK& ik) noexcept;

} // namespace SagaEngine::Animation
