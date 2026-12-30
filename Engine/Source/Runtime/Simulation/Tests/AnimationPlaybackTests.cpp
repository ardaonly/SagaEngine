// SPDX-License-Identifier: MPL-2.0
#include <SagaEngine/Animation/PoseEvaluator.h>
#include <gtest/gtest.h>
#include <limits>

namespace
{
using namespace SagaEngine::Animation;

AnimationChannel TranslationChannel()
{
    AnimationChannel move;
    move.vec3Keys = {{0, {2, 0, 0}}, {1, {4, 0, 0}}};
    return move;
}

TEST(AnimationPlayback, SwitchingIdleWalkRunResetsOnlyOnChange)
{
    const AnimationClip idle{"idle", 2.f, true, {}};
    const AnimationClip walk{"walk", 1.f, true, {}};
    const AnimationClip run{"run", .5f, true, {}};
    AnimationState state;
    state.Tick(1.f);
    EXPECT_FALSE(state.playing);
    ASSERT_TRUE(state.SelectClip(&idle));
    state.Tick(.5f);
    ASSERT_TRUE(state.SelectClip(&walk));
    EXPECT_FLOAT_EQ(state.time, 0.f);
    state.Tick(.25f);
    ASSERT_TRUE(state.SelectClip(&walk));
    state.Tick(.25f);
    EXPECT_FLOAT_EQ(state.time, .5f);
    ASSERT_TRUE(state.SelectClip(&run));
    EXPECT_EQ(state.clip, &run);
    EXPECT_FLOAT_EQ(state.time, 0.f);
    state.Tick(.625f);
    EXPECT_FLOAT_EQ(state.time, .125f);
    ASSERT_TRUE(state.SelectClip(&idle));
    EXPECT_EQ(state.clip, &idle);
    EXPECT_FLOAT_EQ(state.time, 0.f);
}

TEST(AnimationPlayback, CharactersSharingAClipCanPauseAndAdvanceIndependently)
{
    const AnimationClip walk{"walk", 1.f, true, {}};
    AnimationState first, second;
    ASSERT_TRUE(first.SelectClip(&walk));
    ASSERT_TRUE(second.SelectClip(&walk));
    first.speed = 2.f;
    first.Tick(.25f);
    first.playing = false;
    ASSERT_TRUE(first.SelectClip(&walk));
    first.Tick(.25f);
    second.Tick(.25f);
    EXPECT_FLOAT_EQ(first.time, .5f);
    EXPECT_FLOAT_EQ(second.time, .25f);
    first.playing = true;
    first.Tick(.25f);
    EXPECT_FLOAT_EQ(first.time, 0.f);
    first.Stop();
    EXPECT_FALSE(first.playing);
    EXPECT_FLOAT_EQ(first.speed, 1.f);
    EXPECT_EQ(second.clip, &walk);
}

TEST(AnimationPlayback, LoopsAtTheBoundaryAndKeepsTheRemainderAcrossSeveralCycles)
{
    const AnimationClip walk{"walk", 2.f, true, {}};
    AnimationState state{&walk, 0.f, 2.f, true};
    state.Tick(1.f);
    EXPECT_FLOAT_EQ(state.time, 0.f);
    state.Tick(3.25f);
    EXPECT_FLOAT_EQ(state.time, .5f);
    EXPECT_TRUE(state.playing);
}

TEST(AnimationPlayback, ReverseLoopStaysBelowTheExcludedEndpoint)
{
    const AnimationClip walk{"walk", 1.f, true, {}};
    AnimationState state{&walk, 0.f, -1.f, true};
    state.Tick(.25f);
    EXPECT_FLOAT_EQ(state.time, .75f);
    state.Tick(.75f);
    EXPECT_FLOAT_EQ(state.time, 0.f);
    state.Tick(1e-8f);
    EXPECT_LT(state.time, walk.duration);
    EXPECT_GT(state.time, .99f);
}

TEST(AnimationPlayback, OneShotHoldsItsLastPoseUntilRestartedInEitherDirection)
{
    const AnimationClip clip{"step", 1.f, false, {TranslationChannel()}};
    Skeleton skeleton;
    skeleton.joints.resize(1);
    PoseBuffer pose;
    AnimationState state;
    ASSERT_TRUE(state.SelectClip(&clip));
    state.Tick(2.f);
    EXPECT_FALSE(state.playing);
    ASSERT_TRUE(state.SelectClip(&clip));
    EXPECT_FALSE(state.playing);
    EXPECT_FLOAT_EQ(state.time, 1.f);
    EvaluatePose(skeleton, state, pose);
    EXPECT_FLOAT_EQ(pose.localPoses[0].position.x, 4.f);
    ASSERT_TRUE(state.SelectClip(&clip, true));
    EXPECT_TRUE(state.playing);
    EXPECT_FLOAT_EQ(state.time, 0.f);

    state.speed = -2.f;
    ASSERT_TRUE(state.SelectClip(&clip, true));
    EXPECT_FLOAT_EQ(state.time, 1.f);
    state.Tick(.5f);
    EXPECT_FLOAT_EQ(state.time, 0.f);
    EXPECT_FALSE(state.playing);
    EvaluatePose(skeleton, state, pose);
    EXPECT_FLOAT_EQ(pose.localPoses[0].position.x, 2.f);
}

TEST(AnimationPlayback, MissingOrInvalidClipKeepsCurrentPlayback)
{
    const AnimationClip walk{"walk", 1.f, true, {}};
    AnimationState state{&walk, .25f, 2.f, true};
    EXPECT_FALSE(state.SelectClip(nullptr));
    constexpr float inf = std::numeric_limits<float>::infinity();
    constexpr float nan = std::numeric_limits<float>::quiet_NaN();
    for (float duration : {-1.f, inf, nan})
    {
        const AnimationClip bad{"bad", duration, true, {}};
        EXPECT_FALSE(state.SelectClip(&bad));
    }
    EXPECT_EQ(state.clip, &walk);
    EXPECT_TRUE(state.playing);
    state.Tick(.25f);
    EXPECT_FLOAT_EQ(state.time, .75f);
}

TEST(AnimationPlayback, BadFrameOrSpeedDoesNotCorruptTheClock)
{
    const AnimationClip run{"run", 1.f, true, {}};
    AnimationState state{&run, .25f, 1.f, true};
    constexpr float inf = std::numeric_limits<float>::infinity();
    constexpr float nan = std::numeric_limits<float>::quiet_NaN();
    for (float dt : {0.f, -1.5f, inf, nan})
    {
        state.Tick(dt);
        EXPECT_FLOAT_EQ(state.time, .25f);
    }
    for (float speed : {0.f, inf, nan, std::numeric_limits<float>::max()})
    {
        state.speed = speed;
        state.Tick(2.f);
        EXPECT_FLOAT_EQ(state.time, .25f);
    }
    state.speed = 1.f;
    state.Tick(.25f);
    EXPECT_FLOAT_EQ(state.time, .5f);
}

TEST(AnimationPlayback, EvaluatesTheSelectedClipAndClearsUnkeyedChannelsOnSwitch)
{
    Skeleton skeleton;
    skeleton.joints.resize(1);
    skeleton.joints[0].restPosition = {1, 0, 0};
    const AnimationClip walk{"walk", 1.f, true, {TranslationChannel()}};
    AnimationChannel scale;
    scale.target = ChannelTarget::Scale;
    scale.vec3Keys = {{0, {2, 2, 2}}};
    const AnimationClip idle{"idle", 0.f, true, {scale}};
    AnimationState state;
    PoseBuffer pose;
    ASSERT_TRUE(state.SelectClip(&walk));
    state.Tick(1.5f);
    EvaluatePose(skeleton, state, pose);
    ASSERT_EQ(pose.JointCount(), 1);
    EXPECT_FLOAT_EQ(pose.skinMatrices[0].TransformPoint({}).x, 3.f);

    ASSERT_TRUE(state.SelectClip(&idle));
    state.Tick(1.f);
    EXPECT_FALSE(state.playing);
    EXPECT_FLOAT_EQ(state.time, 0.f);
    EvaluatePose(skeleton, state, pose);
    EXPECT_FLOAT_EQ(pose.localPoses[0].position.x, 1.f);
    EXPECT_FLOAT_EQ(pose.localPoses[0].scale.x, 2.f);

    state.Stop();
    EXPECT_EQ(state.clip, nullptr);
    EvaluatePose(skeleton, state, pose);
    EXPECT_FLOAT_EQ(pose.localPoses[0].scale.x, 1.f);
}

TEST(AnimationPlayback, NonFiniteSampleTimeFallsBackToRestPose)
{
    Skeleton skeleton;
    skeleton.joints.resize(1);
    const AnimationClip walk{"walk", 1.f, true, {TranslationChannel()}};
    AnimationState state{&walk, std::numeric_limits<float>::quiet_NaN()};
    PoseBuffer pose;
    EvaluatePose(skeleton, state, pose);
    EXPECT_EQ(pose.localPoses[0].position, skeleton.joints[0].restPosition);
}
} // namespace
