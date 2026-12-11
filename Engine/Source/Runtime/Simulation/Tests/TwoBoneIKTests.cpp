// SPDX-License-Identifier: MPL-2.0
#include <SagaEngine/Animation/PoseEvaluator.h>
#include <gtest/gtest.h>
#include <algorithm>
#include <limits>

namespace
{
using namespace SagaEngine::Animation;
using SagaEngine::Math::Vec3;

Skeleton Limb(float upper = 1, float lower = 1)
{
    Skeleton skeleton;
    skeleton.joints.resize(3);
    skeleton.joints[1].parent = 0;
    skeleton.joints[1].restPosition = {0, upper, 0};
    skeleton.joints[2].parent = 1;
    skeleton.joints[2].restPosition = {0, lower, 0};
    return skeleton;
}

// Identity inverse bind matrices make the palette directly observable in model space.
Vec3 Point(const PoseBuffer& pose, unsigned joint)
{
    return pose.skinMatrices[joint].TransformPoint({});
}

TEST(TwoBoneIKPose, TracksMovingTargetAndPreservesSegmentLengths)
{
    auto skeleton = Limb();
    skeleton.joints[0].restPosition = {2, 1, 3};
    skeleton.joints[0].restRotation = SagaEngine::Math::Quat::FromEuler(.3f, 1.f, -.5f);
    skeleton.joints[1].restRotation = SagaEngine::Math::Quat::FromEuler(-.6f, .1f, .2f);
    PoseBuffer pose;
    for (float x : {-0.75f, 0.f, 0.75f})
    {
        const Vec3 target{2 + x, 2, 3.5f};
        ASSERT_TRUE(EvaluatePose(skeleton, {}, pose, {0, 1, 2, target, {3, 1, 3}}));
        EXPECT_LT((Point(pose, 2) - target).Length(), 1e-5f);
        EXPECT_NEAR((Point(pose, 1) - Point(pose, 0)).Length(), 1, 1e-5f);
        EXPECT_NEAR((Point(pose, 2) - Point(pose, 1)).Length(), 1, 1e-5f);
    }
}

TEST(TwoBoneIKPose, UsesShoulderParentSpaceAfterClipSampling)
{
    auto skeleton = Limb();
    skeleton.joints.insert(skeleton.joints.begin(), Joint{});
    skeleton.joints[1].parent = 0;
    skeleton.joints[2].parent = 1;
    skeleton.joints[3].parent = 2;
    skeleton.joints[0].restPosition = {3, 0, -1};

    AnimationClip clip;
    AnimationChannel turn;
    turn.jointIndex = 0;
    turn.target = ChannelTarget::Rotation;
    turn.quatKeys = {{0.f, {}}, {1.f, SagaEngine::Math::Quat::FromEuler(0, 1.f, 0)}};
    clip.channels.push_back(turn);
    AnimationState state;
    state.clip = &clip;
    state.time = 0.5f;

    PoseBuffer pose;
    Vec3 target{0.5f, 1.f, 0.5f};
    ASSERT_TRUE(EvaluatePose(skeleton, state, pose, {1, 2, 3, target, {2, 1, 0}}));
    EXPECT_LT((Point(pose, 3) - pose.skinMatrices[0].TransformPoint(target)).Length(), 1e-5f);
    EXPECT_GT((Point(pose, 3) - (skeleton.joints[0].restPosition + target)).Length(), .1f);
}

TEST(TwoBoneIKPose, PoleChoosesElbowSide)
{
    PoseBuffer pose;
    for (float side : {-1.f, 1.f})
    {
        ASSERT_TRUE(EvaluatePose(Limb(), {}, pose, {0, 1, 2, {0, 1, 0}, {side, 0, 0}}));
        EXPECT_GT(side * Point(pose, 1).x, .8f);
    }
}

TEST(TwoBoneIKPose, HandlesFarNearCoincidentAndCollinearInputs)
{
    PoseBuffer pose;
    for (float distance : {0.f, .2f, 2.f, 5.f})
    {
        ASSERT_TRUE(EvaluatePose(Limb(1, 2), {}, pose, {0, 1, 2, {0, distance, 0}, {0, 3, 0}}));
        EXPECT_NEAR(Point(pose, 2).y, std::clamp(distance, 1.f, 3.f), 1e-5f);
        EXPECT_NEAR((Point(pose, 2) - Point(pose, 1)).Length(), 2, 1e-5f);
    }
    ASSERT_TRUE(EvaluatePose(Limb(), {}, pose, {0, 1, 2, {}, {}}));
    EXPECT_LT(Point(pose, 2).Length(), 1e-5f);
}

TEST(TwoBoneIKPose, InvalidInputsKeepSampledPose)
{
    PoseBuffer pose;
    const auto skeleton = Limb();
    for (const auto& ik : {TwoBoneIK{0, 1, 3, {}, {}}, TwoBoneIK{0, 2, 1, {}, {}},
                           TwoBoneIK{0, 1, 2, {std::numeric_limits<float>::infinity(), 0, 0}, {}}})
    {
        EXPECT_FALSE(EvaluatePose(skeleton, {}, pose, ik));
        EXPECT_EQ(Point(pose, 2), Vec3(0, 2, 0));
    }
    EXPECT_FALSE(EvaluatePose(Limb(0, 1), {}, pose, {0, 1, 2, {}, {}}));
    auto scaled = Limb();
    scaled.joints[1].restScale = {2, 1, 1};
    EXPECT_FALSE(EvaluatePose(scaled, {}, pose, {0, 1, 2, {}, {}}));
}
}

TEST(TwoBoneIKPose, TwistLimitPreservesReachAndRespectsRestRotation)
{
    using namespace SagaEngine::Math;
    auto skeleton = Limb();
    skeleton.joints[1].restRotation = Quat::FromAxisAngle(Vec3::Up(), .3f);
    AnimationClip clip;
    AnimationChannel channel;
    channel.jointIndex = 1;
    channel.target = ChannelTarget::Rotation;
    channel.quatKeys.push_back({0, Quat::FromAxisAngle(Vec3::Up(), 1.4f)});
    clip.channels.push_back(channel);
    AnimationState state;
    state.clip = &clip;
    PoseBuffer pose;
    TwoBoneIK ik{0,1,2,{0,2,0},{1,0,0}};
    ASSERT_TRUE(EvaluatePose(skeleton, state, pose, ik));
    EXPECT_NEAR(pose.localPoses[1].rotation.Dot(channel.quatKeys[0].value), 1, 1e-5f);
    ik.maxTwistRadians = .2f;
    ASSERT_TRUE(EvaluatePose(skeleton, state, pose, ik));
    EXPECT_NEAR(pose.localPoses[1].rotation.Dot(Quat::FromAxisAngle(Vec3::Up(), .5f)), 1, 1e-5f);
    ik.target = {.7f,1,.3f};
    ASSERT_TRUE(EvaluatePose(skeleton, state, pose, ik));
    EXPECT_LT(Point(pose, 2).DistanceTo(ik.target), 1e-5f);
    ik.maxTwistRadians = -1.f;
    EXPECT_FALSE(EvaluatePose(skeleton, state, pose, ik));
}
