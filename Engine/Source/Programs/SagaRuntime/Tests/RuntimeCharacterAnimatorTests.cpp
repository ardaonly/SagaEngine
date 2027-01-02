// SPDX-License-Identifier: MPL-2.0

#include "RuntimeCharacterAnimator.h"
#include "RuntimeScriptSession.h"

#include <gtest/gtest.h>

#include <string>
#include <utility>

namespace
{
using namespace SagaRuntime::Play;
using Operation = SagaEngine::Scripting::ScriptAnimationOperation;

/// One joint that stands at `from` and is at `to` after `seconds`.
SagaEngine::Animation::AnimationClip Slide(const std::string& name, float from, float to, float seconds)
{
    SagaEngine::Animation::AnimationChannel move;
    move.vec3Keys = {{0.0f, {from, 0, 0}}, {seconds, {to, 0, 0}}};
    SagaEngine::Animation::AnimationClip clip;
    clip.name = name;
    clip.duration = seconds;
    clip.channels.push_back(std::move(move));
    return clip;
}

struct Hero
{
    SagaEngine::Resources::CharacterRig rig;
    RuntimeCharacterAnimation animation;
    RuntimeCharacterAnimatorState state;

    Hero()
    {
        rig.skeleton.joints.resize(1);
        rig.clips = {Slide("Idle", 0, 0, 1), Slide("Run", 10, 12, 2), Slide("Attack", 20, 21, 1), Slide("Die", 30, 31, 1)};
        animation.clips = {{"Idle", true}, {"Run", true}, {"Attack", false}, {"Die", false}};
        animation.playing = "Idle";
        animation.transition = 0.0;
    }

    /// Where the joint is after `seconds` more.
    float At(double seconds)
    {
        AdvanceCharacter(animation, rig, state, seconds);
        return state.pose.skinMatrices.at(0).TransformPoint({0, 0, 0}).x;
    }
};
} // namespace

TEST(RuntimeCharacterAnimatorTests, AKeptClipGoesRoundAndAskingForItAgainOnlyChangesItsSpeed)
{
    Hero hero;
    EXPECT_FLOAT_EQ(hero.At(0.1), 0);
    EXPECT_TRUE(CharacterClipShowing(hero.animation, hero.state, "Idle"));
    ASSERT_TRUE(KeepCharacterClip(hero.animation, hero.state, "Run", 1));
    EXPECT_TRUE(CharacterClipShowing(hero.animation, hero.state, "Run")) << "before the next picture too";
    EXPECT_FLOAT_EQ(hero.At(0.1), 10) << "a new clip starts from its beginning";
    EXPECT_FLOAT_EQ(hero.At(1.5), 11.5f);
    EXPECT_DOUBLE_EQ(CharacterClipProgress(hero.state), 0.75);
    ASSERT_TRUE(KeepCharacterClip(hero.animation, hero.state, "Run", 2));
    EXPECT_NEAR(hero.At(0.5), 10.5f, 1e-5f) << "twice as fast, and once round";
    EXPECT_FALSE(KeepCharacterClip(hero.animation, hero.state, "Swim", 1));
    EXPECT_FALSE(KeepCharacterClip(hero.animation, hero.state, "Run", 0));
    EXPECT_FALSE(KeepCharacterClip(hero.animation, hero.state, "Run", 11));
    StopCharacterClip(hero.state);
    EXPECT_FLOAT_EQ(hero.At(0.1), 0);
}

TEST(RuntimeCharacterAnimatorTests, AClipPlayedOnceGoesBackToWhatIsKeptThenAndSaysItEnded)
{
    Hero hero;
    (void)hero.At(0);
    ASSERT_TRUE(PlayCharacterClipOnce(hero.animation, hero.state, "Attack", 1));
    EXPECT_FLOAT_EQ(hero.At(0.1), 20);
    // A script that says what to do every frame does not cut the attack short.
    ASSERT_TRUE(KeepCharacterClip(hero.animation, hero.state, "Run", 1));
    ASSERT_TRUE(PlayCharacterClipOnce(hero.animation, hero.state, "Attack", 1));
    EXPECT_FLOAT_EQ(hero.At(0.5), 20.5f);
    EXPECT_FALSE(CharacterClipShowing(hero.animation, hero.state, "Run"));
    EXPECT_FALSE(TakeEndedCharacterClip(hero.state, "Attack"));
    EXPECT_FLOAT_EQ(hero.At(0.6), 10);
    EXPECT_TRUE(CharacterClipShowing(hero.animation, hero.state, "Run"));
    EXPECT_TRUE(TakeEndedCharacterClip(hero.state, "Attack"));
    EXPECT_FALSE(TakeEndedCharacterClip(hero.state, "Attack")) << "said once";
}

TEST(RuntimeCharacterAnimatorTests, AKeptClipThatDoesNotRepeatRestsOnItsLastPose)
{
    Hero hero;
    (void)hero.At(0);
    ASSERT_TRUE(KeepCharacterClip(hero.animation, hero.state, "Die", 1));
    (void)hero.At(0);
    EXPECT_FLOAT_EQ(hero.At(5), 31);
    ASSERT_TRUE(KeepCharacterClip(hero.animation, hero.state, "Die", 1));
    EXPECT_FLOAT_EQ(hero.At(5), 31);
    EXPECT_FALSE(CharacterClipShowing(hero.animation, hero.state, "Die")) << "it is over";
    EXPECT_DOUBLE_EQ(CharacterClipProgress(hero.state), 1);
    EXPECT_TRUE(TakeEndedCharacterClip(hero.state, "Die"));
    EXPECT_FALSE(TakeEndedCharacterClip(hero.state, "Die"));
}

TEST(RuntimeCharacterAnimatorTests, AChangeMovesSoftlyAndAnInterruptedOneDoesNotJump)
{
    Hero hero;
    hero.animation.transition = 1.0;
    (void)hero.At(0);
    ASSERT_TRUE(KeepCharacterClip(hero.animation, hero.state, "Run", 1));
    EXPECT_FLOAT_EQ(hero.At(0.1), 0) << "it begins where the character was";
    EXPECT_FLOAT_EQ(hero.At(0.5), 5.25f) << "half of Run, which is at 10.5";
    // Turned round in the middle: from here, not from Run or Idle.
    ASSERT_TRUE(KeepCharacterClip(hero.animation, hero.state, "Attack", 1));
    hero.state.nextChange = 0.5;
    EXPECT_FLOAT_EQ(hero.At(0.1), 5.25f);
    EXPECT_FLOAT_EQ(hero.At(0.25), (5.25f + 20.25f) / 2);
    EXPECT_FLOAT_EQ(hero.At(0.25), 20.5f);
    // The chosen time was for that change alone.
    ASSERT_TRUE(KeepCharacterClip(hero.animation, hero.state, "Idle", 1));
    EXPECT_FLOAT_EQ(hero.At(0.1), 20.5f);
    EXPECT_GT(hero.At(0.5), 5);
}

TEST(RuntimeCharacterAnimatorTests, PauseHoldsThePoseAndThePaceIsForEveryClip)
{
    Hero hero;
    hero.animation.speed = 0.5;
    ASSERT_TRUE(KeepCharacterClip(hero.animation, hero.state, "Run", 1));
    (void)hero.At(0);
    EXPECT_FLOAT_EQ(hero.At(1), 10.5f);
    hero.state.paused = true;
    EXPECT_FLOAT_EQ(hero.At(1), 10.5f);
    hero.state.paused = false;
    hero.state.pace = 2;
    EXPECT_FLOAT_EQ(hero.At(0.25), 10.75f);
}

TEST(RuntimeCharacterAnimatorTests, TheScriptOfAPlayerMovesTheCharacterBelowIt)
{
    RuntimeSceneArtifact scene;
    for (const char* id : {"player", "model", "bystander"})
    {
        RuntimeSceneEntity entity;
        entity.entityId = entity.name = id;
        scene.entities.push_back(std::move(entity));
    }
    scene.entities[1].parentEntityId = "player";
    scene.entities[1].characterAnimation = Hero{}.animation;
    SagaRuntimeApp::RuntimeWorld world(scene);
    SagaRuntimeApp::RuntimeAnimationPort port;
    port.SetWorld(&world);
    const auto player = world.Handle("player");

    // The blocks of Game basics work on characters too.
    EXPECT_TRUE(port.Play(player, "Run", 1));
    EXPECT_TRUE(port.IsPlaying(world.Handle("model"), "Run"));
    EXPECT_TRUE(port.Play(player, "Attack", 1));
    EXPECT_EQ(world.CharacterAnimator(1)->once, "Attack");
    EXPECT_EQ(world.CharacterAnimator(1)->held, "Run");
    EXPECT_FALSE(port.Play(world.Handle("bystander"), "Run", 1));
    EXPECT_TRUE(port.Stop(player));

    int result = 0;
    EXPECT_TRUE(port.Character(Operation::Keep, player, "Die", 2, result));
    EXPECT_EQ(result, 1);
    EXPECT_DOUBLE_EQ(world.CharacterAnimator(1)->heldSpeed, 2);
    EXPECT_TRUE(port.Character(Operation::Keep, player, "Swim", 1, result));
    EXPECT_EQ(result, port.kNoSuchClip);
    EXPECT_TRUE(port.Character(Operation::Pause, player, "", 1, result));
    EXPECT_TRUE(world.CharacterAnimator(1)->paused);
    EXPECT_TRUE(port.Character(Operation::Pace, player, "", 0.5, result));
    EXPECT_DOUBLE_EQ(world.CharacterAnimator(1)->pace, 0.5);
    EXPECT_TRUE(port.Character(Operation::Progress, player, "", 1, result));
    EXPECT_EQ(result, 0);
    EXPECT_TRUE(port.Character(Operation::Resume, world.Handle("bystander"), "", 1, result));
    EXPECT_EQ(result, port.kNoSuchClip);
}
