// SPDX-License-Identifier: MPL-2.0
/// @file PoseEvaluator.cpp
/// @brief Animation sampling and skin matrix computation.

#include "SagaEngine/Animation/PoseEvaluator.h"

#include "SagaEngine/Math/MathScalar.h"
#include "SagaEngine/Math/Motion.h"
#include <algorithm>
#include <cmath>

namespace SagaEngine::Animation
{

// ─── AnimationState ──────────────────────────────────────────────────────────

bool AnimationState::SelectClip(const AnimationClip* next, bool restart) noexcept
{
    if (!next || !std::isfinite(next->duration) || next->duration < 0.0f) return false;
    if (clip == next && !restart) return true;

    clip = next;
    time = speed < 0.0f && !clip->looping ? clip->duration : 0.0f;
    playing = clip->duration > 0.0f;
    return true;
}

void AnimationState::Stop() noexcept
{
    *this = {};
}

void AnimationState::Tick(float dt) noexcept
{
    if (!playing || !clip || dt <= 0.0f || speed == 0.0f) return;
    const float duration = clip->duration;
    if (duration <= 0.0f || !std::isfinite(duration)) return;

    const float next = time + dt * speed;
    if (!std::isfinite(next)) return;

    if (clip->looping)
    {
        time = Math::Repeat(next, duration);
    }
    else
    {
        time = std::clamp(next, 0.0f, duration);
        playing = speed > 0.0f ? time < duration : time > 0.0f;
    }
}

// ─── Pose evaluation ─────────────────────────────────────────────────────────

namespace
{
bool SolveLimb(const Skeleton& skeleton, PoseBuffer& pose, const TwoBoneIK& ik) noexcept
{
    using Math::Quat;
    using Math::Vec3;
    if (ik.hand >= pose.JointCount() || ik.shoulder >= ik.elbow || ik.elbow >= ik.hand ||
        skeleton.joints[ik.elbow].parent != ik.shoulder || skeleton.joints[ik.hand].parent != ik.elbow)
        return false;

    if (ik.maxTwistRadians && !(*ik.maxTwistRadians >= 0 && *ik.maxTwistRadians <= Math::kPi))
        return false;
    auto& shoulder = pose.localPoses[ik.shoulder];
    auto& elbow = pose.localPoses[ik.elbow];
    const auto& hand = pose.localPoses[ik.hand];
    const Vec3 unitScale{1, 1, 1};
    if (shoulder.scale != unitScale || elbow.scale != unitScale)
        return false;

    const Vec3 upper = shoulder.rotation.Rotate(elbow.position);
    const Vec3 lower = (shoulder.rotation * elbow.rotation).Rotate(hand.position);
    const Vec3 offset = ik.target - shoulder.position;
    const Vec3 pole = ik.pole - shoulder.position;
    const double a = upper.Length(), b = lower.Length(), distance = offset.Length();
    if (!(a > 0 && b > 0) || !std::isfinite(a + b + distance) || !std::isfinite(pole.LengthSq()))
        return false;

    const Vec3 axis = distance > 0 ? offset / float(distance) : upper / float(a);
    Vec3 bend = pole.ProjectOnPlane(axis);
    if (bend.LengthSq() <= 1e-10f * pole.LengthSq())
    {
        bend = upper.ProjectOnPlane(axis);
        if (bend.LengthSq() <= 1e-10f * upper.LengthSq())
        {
            const auto basis = Math::OrthonormalBasis(axis);
            if (!basis) return false;
            bend = basis->tangent;
        }
    }
    bend = bend.Normalized();

    // Law of cosines in the plane defined by the target axis and pole.
    const double reach = std::clamp(distance, std::abs(a - b), a + b);
    const double along = reach > 0 ? std::clamp(((a - b) * (a + b) / reach + reach) * 0.5, -a, a) : 0;
    const double height = std::sqrt(std::max(0.0, (a - along) * (a + along)));
    const Vec3 newUpper = axis * float(along) + bend * float(height);
    const Vec3 newLower = axis * float(reach) - newUpper;
    const Quat swing = Quat::FromToRotation(upper, newUpper);
    const Quat newShoulder = (swing * shoulder.rotation).Normalized();
    const Quat elbowSwing = Quat::FromToRotation(swing.Rotate(lower), newLower);
    elbow.rotation = (newShoulder.Conjugate() * elbowSwing * newShoulder * elbow.rotation).Normalized();
    if (ik.maxTwistRadians)
    {
        const auto rest = skeleton.joints[ik.elbow].restRotation;
        const auto axisLocal = hand.position.Normalized();
        const auto parts = Math::DecomposeSwingTwist(rest.Conjugate() * elbow.rotation, axisLocal);
        const float angle = std::clamp(parts.twistAngle, -*ik.maxTwistRadians, *ik.maxTwistRadians);
        elbow.rotation = (rest * parts.swing * Quat::FromAxisAngle(axisLocal, angle)).Normalized();
    }
    shoulder.rotation = newShoulder;
    return true;
}

bool Evaluate(const Skeleton& skeleton, const AnimationState& state,
              PoseBuffer& outBuffer, const TwoBoneIK* ik) noexcept
{
    const auto jointCount = skeleton.JointCount();
    outBuffer.Resize(jointCount);

    // 1. Initialize local poses from rest pose.
    for (std::uint8_t i = 0; i < jointCount; ++i)
    {
        outBuffer.localPoses[i].position = skeleton.joints[i].restPosition;
        outBuffer.localPoses[i].rotation = skeleton.joints[i].restRotation;
        outBuffer.localPoses[i].scale    = skeleton.joints[i].restScale;
    }

    // 2. Sample animation channels and overwrite affected joints.
    if (state.clip && std::isfinite(state.time))
    {
        const float t = state.time;

        for (const auto& ch : state.clip->channels)
        {
            if (ch.jointIndex >= jointCount) continue;

            auto& pose = outBuffer.localPoses[ch.jointIndex];

            switch (ch.target)
            {
            case ChannelTarget::Position:
                pose.position = SampleVec3(ch.vec3Keys, t);
                break;
            case ChannelTarget::Rotation:
                pose.rotation = SampleQuat(ch.quatKeys, t);
                break;
            case ChannelTarget::Scale:
                pose.scale = SampleVec3(ch.vec3Keys, t);
                break;
            }
        }
    }

    const bool solved = ik && SolveLimb(skeleton, outBuffer, *ik);

    // 3. Forward-pass: accumulate local → world matrices.
    //    Joints are sorted parent-before-child, so a single pass suffices.
    Math::Mat4 worldMatrices[kMaxBones];

    for (std::uint8_t i = 0; i < jointCount; ++i)
    {
        const auto& lp = outBuffer.localPoses[i];

        Math::Mat4 local = Math::Mat4::FromTransform({lp.position, lp.rotation, lp.scale});

        const auto parent = skeleton.joints[i].parent;
        if (parent != kNoParent && parent < i)
            worldMatrices[i] = worldMatrices[parent] * local;
        else
            worldMatrices[i] = local;
    }

    // 4. Multiply by inverse bind matrix → final skin matrices.
    //    skinMatrix[i] = worldAnimated[i] * inverseBindPose[i]
    for (std::uint8_t i = 0; i < jointCount; ++i)
    {
        outBuffer.skinMatrices[i] = worldMatrices[i]
                                  * skeleton.joints[i].inverseBindMatrix;
    }
    return solved;
}
} // namespace

void EvaluatePose(const Skeleton& skeleton, const AnimationState& state, PoseBuffer& outBuffer) noexcept
{
    Evaluate(skeleton, state, outBuffer, nullptr);
}

bool EvaluatePose(const Skeleton& skeleton, const AnimationState& state,
                  PoseBuffer& outBuffer, const TwoBoneIK& ik) noexcept
{
    return Evaluate(skeleton, state, outBuffer, &ik);
}

} // namespace SagaEngine::Animation
