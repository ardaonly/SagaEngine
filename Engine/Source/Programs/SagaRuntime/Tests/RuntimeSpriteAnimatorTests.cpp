// SPDX-License-Identifier: MPL-2.0

#include "RuntimeSpriteAnimator.h"

#include <gtest/gtest.h>

#include <string>

namespace
{
using namespace SagaRuntime::Play;

RuntimeSpriteClip Clip(const std::string& name, int frames, double fps = 10.0, bool loop = true)
{
    RuntimeSpriteClip clip;
    clip.name = name;
    clip.framesPerSecond = fps;
    clip.loop = loop;
    for (int index = 0; index < frames; ++index)
        clip.frames.push_back({{name + "-" + std::to_string(index) + ".mesh", "m"},
                               {name + "-" + std::to_string(index) + ".material", "t"}});
    return clip;
}

std::string Shown(const RuntimeSpriteFrame& frame)
{
    return frame.picture ? frame.picture->mesh.logicalId : std::string("none");
}
} // namespace

TEST(RuntimeSpriteAnimatorTests, AClipLoopsAtItsOwnSpeedAndAOneShotStopsOnItsLastFrame)
{
    RuntimeSpriteAnimation animation;
    animation.clips = {Clip("spin", 4, 10.0)};
    animation.playing = "spin";
    RuntimeSpriteAnimatorState state;
    EXPECT_EQ(Shown(AdvanceSpriteAnimation(animation, state, 0, 0, 0.0)), "spin-0.mesh");
    EXPECT_EQ(Shown(AdvanceSpriteAnimation(animation, state, 0, 0, 0.15)), "spin-1.mesh");
    EXPECT_EQ(Shown(AdvanceSpriteAnimation(animation, state, 0, 0, 0.2)), "spin-3.mesh");
    // 0.45 s in: past the fourth frame, so the loop is back at its first.
    EXPECT_EQ(Shown(AdvanceSpriteAnimation(animation, state, 0, 0, 0.1)), "spin-0.mesh");
    EXPECT_EQ(Shown(AdvanceSpriteAnimation(animation, state, 0, 0, 0.1)), "spin-1.mesh");

    animation.clips = {Clip("pop", 3, 10.0, false)};
    animation.playing = "pop";
    RuntimeSpriteAnimatorState once;
    (void)AdvanceSpriteAnimation(animation, once, 0, 0, 0.0);
    EXPECT_EQ(Shown(AdvanceSpriteAnimation(animation, once, 0, 0, 5.0)), "pop-2.mesh");
    EXPECT_EQ(Shown(AdvanceSpriteAnimation(animation, once, 0, 0, 5.0)), "pop-2.mesh");
}

TEST(RuntimeSpriteAnimatorTests, MotionPicksIdleRunJumpAndFallAndTheSpriteFacesItsWay)
{
    RuntimeSpriteAnimation animation;
    animation.clips = {Clip("idle", 2), Clip("run", 6), Clip("jump", 1)};
    animation.playing = "idle";
    animation.followMotion = true;
    animation.faceMovement = true;
    RuntimeSpriteAnimatorState state;
    auto frame = AdvanceSpriteAnimation(animation, state, 0, 0, 0.0);
    EXPECT_EQ(Shown(frame), "idle-0.mesh");
    EXPECT_FALSE(frame.faceLeft);
    // Two meters a second to the left: running, facing left, from the first frame.
    frame = AdvanceSpriteAnimation(animation, state, -0.2, 0, 0.1);
    EXPECT_EQ(Shown(frame), "run-0.mesh");
    EXPECT_TRUE(frame.faceLeft);
    frame = AdvanceSpriteAnimation(animation, state, -0.4, 0, 0.1);
    EXPECT_EQ(Shown(frame), "run-1.mesh");
    // Pausing mid-stride holds the pose and facing instead of switching to idle.
    frame = AdvanceSpriteAnimation(animation, state, -0.4, 0, 0.0);
    EXPECT_EQ(Shown(frame), "run-1.mesh");
    EXPECT_TRUE(frame.faceLeft);
    // Going up, then down with no fall clip: the jump shows for both.
    EXPECT_EQ(Shown(AdvanceSpriteAnimation(animation, state, -0.4, 0.5, 0.1)), "jump-0.mesh");
    EXPECT_EQ(Shown(AdvanceSpriteAnimation(animation, state, -0.4, 0.0, 0.1)), "jump-0.mesh");
    // Standing still keeps the way it last faced.
    frame = AdvanceSpriteAnimation(animation, state, -0.4, 0.0, 0.1);
    EXPECT_EQ(Shown(frame), "idle-0.mesh");
    EXPECT_TRUE(frame.faceLeft);
    frame = AdvanceSpriteAnimation(animation, state, 0.0, 0.0, 0.1);
    EXPECT_FALSE(frame.faceLeft);

    // Without followMotion the chosen clip plays whatever happens.
    animation.followMotion = false;
    animation.playing = "run";
    RuntimeSpriteAnimatorState still;
    EXPECT_EQ(Shown(AdvanceSpriteAnimation(animation, still, 0, 0, 0.0)), "run-0.mesh");
    EXPECT_EQ(Shown(AdvanceSpriteAnimation(animation, still, 0, 3, 0.1)), "run-1.mesh");
    // A clip it does not have falls back to the first.
    animation.playing = "swim";
    RuntimeSpriteAnimatorState missing;
    EXPECT_EQ(Shown(AdvanceSpriteAnimation(animation, missing, 0, 0, 0.0)), "idle-0.mesh");
}

TEST(RuntimeSpriteAnimatorTests, AScriptPlaysAClipOnceThenMotionChoosesAgain)
{
    RuntimeSpriteAnimation animation;
    animation.clips = {Clip("idle", 2), Clip("run", 4), Clip("attack", 3, 10.0, false)};
    animation.playing = "idle";
    animation.followMotion = true;
    RuntimeSpriteAnimatorState state;
    (void)AdvanceSpriteAnimation(animation, state, 0, 0, 0.0);
    EXPECT_FALSE(PlaySpriteClip(animation, state, "dance", 1.0));
    EXPECT_FALSE(PlaySpriteClip(animation, state, "attack", 0.0));
    ASSERT_TRUE(PlaySpriteClip(animation, state, "attack", 1.0));
    EXPECT_TRUE(SpriteClipShowing(animation, state, "attack"));
    // Running doesn't take over while the attack plays.
    EXPECT_EQ(Shown(AdvanceSpriteAnimation(animation, state, 0.2, 0, 0.1)), "attack-0.mesh");
    EXPECT_EQ(SpriteFrameShowing(state), 1);
    // Playing it again every update doesn't start it over.
    EXPECT_TRUE(PlaySpriteClip(animation, state, "attack", 1.0));
    EXPECT_EQ(Shown(AdvanceSpriteAnimation(animation, state, 0.4, 0, 0.1)), "attack-1.mesh");
    EXPECT_EQ(Shown(AdvanceSpriteAnimation(animation, state, 0.6, 0, 0.1)), "attack-2.mesh");
    // Past its last frame the attack is over and the run shows from its start.
    EXPECT_EQ(Shown(AdvanceSpriteAnimation(animation, state, 0.8, 0, 0.1)), "attack-2.mesh");
    EXPECT_EQ(Shown(AdvanceSpriteAnimation(animation, state, 1.0, 0, 0.1)), "run-0.mesh");
    EXPECT_FALSE(SpriteClipShowing(animation, state, "attack"));
    EXPECT_TRUE(SpriteClipShowing(animation, state, "run"));
}

TEST(RuntimeSpriteAnimatorTests, ALoopAScriptPlaysKeepsItsSpeedUntilItStops)
{
    RuntimeSpriteAnimation animation;
    animation.clips = {Clip("idle", 2), Clip("dance", 4, 10.0)};
    animation.playing = "idle";
    animation.followMotion = true;
    RuntimeSpriteAnimatorState state;
    (void)AdvanceSpriteAnimation(animation, state, 0, 0, 0.0);
    ASSERT_TRUE(PlaySpriteClip(animation, state, "dance", 2.0));
    EXPECT_EQ(Shown(AdvanceSpriteAnimation(animation, state, 0, 0, 0.1)), "dance-0.mesh");
    // Twice as fast: a tenth of a second moves two frames on.
    EXPECT_EQ(Shown(AdvanceSpriteAnimation(animation, state, 0, 0, 0.1)), "dance-2.mesh");
    EXPECT_EQ(Shown(AdvanceSpriteAnimation(animation, state, 0, 0, 1.0)), "dance-2.mesh");
    StopSpriteClip(state);
    EXPECT_EQ(Shown(AdvanceSpriteAnimation(animation, state, 0, 0, 0.1)), "idle-0.mesh");
}

TEST(RuntimeSpriteAnimatorTests, FramesWithEventsAreTakenOnceEach)
{
    RuntimeSpriteAnimation animation;
    auto swing = Clip("swing", 4, 10.0);
    swing.events = {{3, "hit"}, {1, "start"}};
    animation.clips = {swing};
    animation.playing = "swing";
    RuntimeSpriteAnimatorState state;
    (void)AdvanceSpriteAnimation(animation, state, 0, 0, 0.0);
    EXPECT_TRUE(TakeSpriteEvent(state, "start"));
    EXPECT_FALSE(TakeSpriteEvent(state, "start"));
    EXPECT_FALSE(TakeSpriteEvent(state, "hit"));
    // A long frame that skips past the third frame still counts it.
    (void)AdvanceSpriteAnimation(animation, state, 0, 0, 0.35);
    EXPECT_EQ(SpriteFrameShowing(state), 4);
    EXPECT_TRUE(TakeSpriteEvent(state, "hit"));
    EXPECT_FALSE(TakeSpriteEvent(state, "hit"));
    // Round the loop again: both happen once more.
    (void)AdvanceSpriteAnimation(animation, state, 0, 0, 0.1);
    EXPECT_TRUE(TakeSpriteEvent(state, "start"));
    (void)AdvanceSpriteAnimation(animation, state, 0, 0, 0.2);
    EXPECT_TRUE(TakeSpriteEvent(state, "hit"));

    // Events nobody takes don't pile up for ever.
    for (int round = 0; round < 100; ++round) (void)AdvanceSpriteAnimation(animation, state, 0, 0, 0.4);
    EXPECT_LE(state.events.size(), kMaximumSpriteEvents);
}

TEST(RuntimeSpriteAnimatorTests, SeenFromAboveItWalksAndStandsFacingItsWay)
{
    RuntimeSpriteAnimation animation;
    animation.clips = {Clip("idle-down", 1), Clip("idle-up", 1), Clip("idle-side", 1),
                       Clip("walk-down", 4), Clip("walk-up", 4), Clip("walk", 4)};
    animation.playing = "idle-down";
    animation.followMotion = true;
    animation.faceMovement = true;
    animation.topDown = true;
    RuntimeSpriteAnimatorState state;
    EXPECT_EQ(Shown(AdvanceSpriteAnimation(animation, state, 0, 0, 0.0)), "idle-down-0.mesh");
    EXPECT_EQ(Shown(AdvanceSpriteAnimation(animation, state, 0, 0.2, 0.1)), "walk-up-0.mesh");
    EXPECT_EQ(Shown(AdvanceSpriteAnimation(animation, state, 0, 0.2, 0.1)), "idle-up-0.mesh");
    EXPECT_EQ(Shown(AdvanceSpriteAnimation(animation, state, 0, 0.0, 0.1)), "walk-down-0.mesh");
    // No walk-side clip: walking across shows "walk", mirrored to the left.
    auto frame = AdvanceSpriteAnimation(animation, state, -0.2, 0.05, 0.1);
    EXPECT_EQ(Shown(frame), "walk-0.mesh");
    EXPECT_TRUE(frame.faceLeft);
    frame = AdvanceSpriteAnimation(animation, state, -0.2, 0.05, 0.1);
    EXPECT_EQ(Shown(frame), "idle-side-0.mesh");
    EXPECT_TRUE(frame.faceLeft);
    // Facing up or down is never mirrored.
    frame = AdvanceSpriteAnimation(animation, state, -0.2, -0.15, 0.1);
    EXPECT_EQ(Shown(frame), "walk-down-0.mesh");
    EXPECT_FALSE(frame.faceLeft);
}
