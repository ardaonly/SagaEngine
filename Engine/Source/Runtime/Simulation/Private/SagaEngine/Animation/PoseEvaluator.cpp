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

} // namespace

void SamplePose(const Skeleton& skeleton, const AnimationState& state, std::vector<LocalPose>& out)
{
    const auto jointCount = skeleton.JointCount();
    out.resize(jointCount);
    for (std::uint8_t i = 0; i < jointCount; ++i)
    {
        const auto& joint = skeleton.joints[i];
        out[i] = {joint.restPosition, joint.restRotation, joint.restScale};
    }
    if (!state.clip || !std::isfinite(state.time)) return;

    for (const auto& channel : state.clip->channels)
    {
        if (channel.jointIndex >= jointCount) continue;
        auto& pose = out[channel.jointIndex];
        switch (channel.target)
        {
        case ChannelTarget::Position: pose.position = SampleVec3(channel.vec3Keys, state.time); break;
        case ChannelTarget::Rotation: pose.rotation = SampleQuat(channel.quatKeys, state.time); break;
        case ChannelTarget::Scale:    pose.scale = SampleVec3(channel.vec3Keys, state.time); break;
        }
    }
}

void BlendPose(std::vector<LocalPose>& pose, const std::vector<LocalPose>& target, float amount) noexcept
{
    if (!(amount > 0.0f)) return;
    const auto count = std::min(pose.size(), target.size());
    for (std::size_t i = 0; i < count; ++i)
    {
        if (amount >= 1.0f)
        {
            pose[i] = target[i];
            continue;
        }
        // q and -q are the same turn; the nearer one is the short way round.
        auto rotation = target[i].rotation;
        if (pose[i].rotation.Dot(rotation) < 0.0f)
            rotation = {-rotation.x, -rotation.y, -rotation.z, -rotation.w};
        pose[i].position = pose[i].position.Lerp(target[i].position, amount);
        pose[i].rotation = pose[i].rotation.Slerp(rotation, amount).Normalized();
        pose[i].scale = pose[i].scale.Lerp(target[i].scale, amount);
    }
}

void ComputeSkinMatrices(const Skeleton& skeleton, PoseBuffer& buffer)
{
    // Joints are sorted parent-before-child, so a single pass suffices.
    const auto jointCount = skeleton.JointCount();
    buffer.Resize(jointCount);
    Math::Mat4 world[kMaxBones];
    for (std::uint8_t i = 0; i < jointCount; ++i)
    {
        const auto& joint = skeleton.joints[i];
        const auto& pose = buffer.localPoses[i];
        const auto local = Math::Mat4::FromTransform({pose.position, pose.rotation, pose.scale});
        world[i] = joint.parent != kNoParent && joint.parent < i ? world[joint.parent] * local : local;
        buffer.skinMatrices[i] = world[i] * joint.inverseBindMatrix;
    }
}

void EvaluatePose(const Skeleton& skeleton, const AnimationState& state, PoseBuffer& outBuffer) noexcept
{
    SamplePose(skeleton, state, outBuffer.localPoses);
    ComputeSkinMatrices(skeleton, outBuffer);
}

bool EvaluatePose(const Skeleton& skeleton, const AnimationState& state,
                  PoseBuffer& outBuffer, const TwoBoneIK& ik) noexcept
{
    SamplePose(skeleton, state, outBuffer.localPoses);
    const bool solved = SolveLimb(skeleton, outBuffer, ik);
    ComputeSkinMatrices(skeleton, outBuffer);
    return solved;
}

} // namespace SagaEngine::Animation
