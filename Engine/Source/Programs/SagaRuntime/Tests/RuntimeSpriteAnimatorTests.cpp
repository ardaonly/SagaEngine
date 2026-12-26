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
