// SPDX-License-Identifier: MPL-2.0
#include <SagaEngine/Animation/PoseEvaluator.h>
#include <gtest/gtest.h>

namespace
{
using namespace SagaEngine::Animation;
using SagaEngine::Math::Mat4;
using SagaEngine::Math::Quat;
using SagaEngine::Math::Vec3;

AnimationClip Swing(const char* name, float duration, Quat peak)
{
    AnimationChannel knee;
    knee.jointIndex = 1;
    knee.target = ChannelTarget::Rotation;
    knee.quatKeys = {{0, {}}, {duration / 2, peak}, {duration, {}}};
    return {name, duration, true, {knee}};
}

// The two-joint rig from Tests/Fixtures/Assets/CharacterAnimation, in engine
// joint order. The foot vertex at the model origin has full knee weight.
class CharacterAnimation : public testing::Test
{
protected:
    Skeleton rig;
    PoseBuffer pose;
    AnimationClip idle{"Idle", 2, true, {}};
    AnimationClip walk = Swing("Walk", 1, {0.5f, 0, 0, 0.8660254f});
    AnimationClip run = Swing("Run", 0.5f, {0.7071068f, 0, 0, 0.7071068f});

    void SetUp() override
    {
        rig.joints.resize(2);
        rig.joints[0].restPosition = {0, 2, 0};
        rig.joints[0].inverseBindMatrix = Mat4::FromTranslation({0, -2, 0});
        rig.joints[1].parent = 0;
        rig.joints[1].restPosition = {0, -1, 0};
        rig.joints[1].inverseBindMatrix = Mat4::FromTranslation({0, -1, 0});

        AnimationChannel hips;
        hips.vec3Keys = {{0, {0, 2, 0}}, {1, {0, 2.125f, 0}}, {2, {0, 2, 0}}};
        idle.channels.push_back(hips);
    }

    void ExpectFoot(const AnimationState& state, Vec3 expected)
    {
        SCOPED_TRACE(state.clip ? state.clip->name : "no clip");
        SCOPED_TRACE(state.time);
        EvaluatePose(rig, state, pose);
        ASSERT_EQ(pose.skinMatrices.size(), 2u);
        const auto foot = pose.skinMatrices[1].TransformPoint({});
        EXPECT_NEAR(foot.x, expected.x, 1e-5f);
        EXPECT_NEAR(foot.y, expected.y, 1e-5f);
        EXPECT_NEAR(foot.z, expected.z, 1e-5f);
    }
};

TEST_F(CharacterAnimation, IdleMovesTheChildWithItsParentAndHoldsWhilePaused)
{
    AnimationState state{&idle, 0, 1, true};
    state.Tick(0.5f);
    ExpectFoot(state, {0, 0.0625f, 0});
    state.playing = false;
    state.Tick(0.5f);
    EXPECT_FLOAT_EQ(state.time, 0.5f);
    ExpectFoot(state, {0, 0.0625f, 0});
}

TEST_F(CharacterAnimation, SwitchingClipsClearsUnkeyedTransformsInTheReusedPose)
{
    // The caller explicitly restarts each clip. EvaluatePose has no transition clock.
    AnimationState state{&idle, 0, 1, true};
    state.Tick(1);
    ExpectFoot(state, {0, 0.125f, 0});
    state = {&walk, 0, 1, true};
    state.Tick(0.125f);
    ExpectFoot(state, {0, 0.0340742f, -0.2588190f}); // 15 degrees, off the midpoint
    state.Tick(0.125f);
    ExpectFoot(state, {0, 0.1339746f, -0.5f}); // 30 degrees
    state = {&run, 0, 1, true};
    state.Tick(0.25f);
    ExpectFoot(state, {0, 1, -1}); // 90 degrees at the same elapsed time
    state = {&idle, 0, 1, true};
    ExpectFoot(state, {});
}

TEST_F(CharacterAnimation, RunWrapsAtTheBoundaryAndRetainsOvershootInBothDirections)
{
    AnimationState state{&run, 0, 2, true};
    state.Tick(0.25f);
    EXPECT_FLOAT_EQ(state.time, 0);
    EXPECT_TRUE(state.playing);
    ExpectFoot(state, {});
    state.Tick(0.5625f); // Two full cycles and 0.125 seconds.
    EXPECT_FLOAT_EQ(state.time, 0.125f);
    ExpectFoot(state, {0, 0.2928932f, -0.7071068f});
    state.speed = -1;
    state.Tick(0.25f);
    EXPECT_FLOAT_EQ(state.time, 0.375f);
    ExpectFoot(state, {0, 0.2928932f, -0.7071068f});
}

TEST_F(CharacterAnimation, NonLoopingWalkStopsAndHoldsTheFinalKey)
{
    walk.looping = false;
    walk.channels.front().quatKeys.pop_back();
    walk.duration = 0.5f;
    AnimationState state{&walk, 0, 1, true};
    state.Tick(0.75f);
    EXPECT_FALSE(state.playing);
    EXPECT_FLOAT_EQ(state.time, walk.duration);
    ExpectFoot(state, {0, 0.5f, -0.8660254f});
}

TEST_F(CharacterAnimation, MissingClipAndClipWithoutChannelsRestoreTheBindPose)
{
    AnimationState state{&run, 0.25f, 1, true};
    ExpectFoot(state, {0, 1, -1});
    state.clip = nullptr;
    state.Tick(1);
    EXPECT_FLOAT_EQ(state.time, 0.25f);
    ExpectFoot(state, {});
    idle.channels.clear();
    ExpectFoot({&walk, 0.5f}, {0, 0.5f, -0.8660254f});
    ExpectFoot({&idle, 1}, {});
}

TEST_F(CharacterAnimation, InvalidJointDoesNotDiscardTheFollowingValidChannel)
{
    AnimationChannel invalid;
    invalid.jointIndex = rig.JointCount();
    invalid.vec3Keys = {{0, {100, 100, 100}}};
    walk.channels.insert(walk.channels.begin(), invalid);
    ExpectFoot({&walk, 0.5f}, {0, 0.5f, -0.8660254f});
}

TEST_F(CharacterAnimation, ZeroDurationDoesNotAdvanceOrWrap)
{
    idle.duration = 0;
    idle.channels.front().vec3Keys = {{0, {0, 2.125f, 0}}};
    AnimationState state{&idle, 0, 1, true};
    state.Tick(1);
    EXPECT_FLOAT_EQ(state.time, 0);
    ExpectFoot(state, {0, 0.125f, 0});
}
}
