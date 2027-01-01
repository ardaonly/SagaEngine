// SPDX-License-Identifier: MPL-2.0

#include "RuntimeCameraRig.h"

#include <gtest/gtest.h>

#include <cmath>
#include <limits>

using namespace SagaRuntimeApp;

namespace
{
using Op = RuntimeCameraRig::Operation;
using Setting = SagaEngine::Scripting::ScriptCameraSetting;
using Vec3 = RuntimeCameraRig::Vec3;

constexpr RuntimeCameraRig::Entity kHero{1};
constexpr RuntimeCameraRig::Entity kBoss{2};

/// A hero, a boss and a wall, without a world.
struct Stage
{
    RuntimeCameraRig rig;
    RuntimeCameraRig::Pose camera{{0.0f, 5.0f, 10.0f}, {}};
    std::optional<Vec3> hero = Vec3{};
    std::optional<Vec3> boss = Vec3{20.0f, 0.0f, 0.0f};
    float wall = std::numeric_limits<float>::infinity(); ///< Along z.
    std::uint32_t layers = 0;
    bool flat = false;

    bool Ask(Op op, RuntimeCameraRig::Entity entity = {}, float a = 0, float b = 0, float c = 0)
    { return rig.Command(op, entity, {a, b, c, 0.0f}, answer); }
    bool Set(Setting setting, float a, float b = 0) { return Ask(Op::Set, {}, static_cast<float>(setting), a, b); }

    void Run(const double seconds, const double frame = 1.0 / 60.0)
    {
        for (double left = seconds; left > 1e-9; left -= frame) Step(std::min(left, frame));
    }
    void Step(const double seconds)
    {
        rig.Advance(camera, flat, seconds,
            [this](const auto entity) { return entity.value == kHero.value ? hero : boss; },
            [this](const Vec3& from, const Vec3& way, const float length, auto, const std::uint32_t mask)
                -> std::optional<float>
            {
                layers = mask;
                if (way.z <= 0.0f) return std::nullopt;
                const float hit = (wall - from.z) / way.z;
                return hit < length ? std::optional(hit) : std::nullopt;
            });
        if (rig.Placed()) camera = *rig.Placed();
    }
    std::array<float, 4> answer{};
};

[[nodiscard]] float Apart(const Vec3& a, const Vec3& b)
{ return std::sqrt((a - b).x * (a - b).x + (a - b).y * (a - b).y + (a - b).z * (a - b).z); }
} // namespace

TEST(RuntimeCameraRigTests, NothingChangesUntilAScriptAsks)
{
    Stage stage;
    stage.Step(0.1);
    EXPECT_FALSE(stage.rig.InUse());
    EXPECT_FALSE(stage.rig.Placed());
    EXPECT_FALSE(stage.Ask(Op::Follow));
    EXPECT_FALSE(stage.rig.InUse());
    // Asking where it looks tells the way the scene turned it, and moves nothing.
    stage.camera.rotation = RuntimeCameraRig::Quat::FromAxisAngle({0, 1, 0}, 1.0f);
    EXPECT_TRUE(stage.Ask(Op::Read));
    stage.Step(0.1);
    EXPECT_TRUE(stage.Ask(Op::Read));
    EXPECT_NEAR(stage.answer[0], 57.29578f, 1e-3f);
    EXPECT_FALSE(stage.rig.Placed());
}

TEST(RuntimeCameraRigTests, FollowKeepsTheScenesAngleAndDistanceAndEases)
{
    Stage stage;
    ASSERT_TRUE(stage.Ask(Op::Follow, kHero));
    stage.Step(1.0 / 60.0);
    EXPECT_NEAR(Apart(stage.camera.position, {0, 5, 10}), 0.0f, 1e-4f);
    stage.hero = Vec3{4, 0, 0};
    stage.Step(1.0 / 60.0);
    EXPECT_GT(stage.camera.position.x, 0.0f);
    EXPECT_LT(stage.camera.position.x, 4.0f);
    // Asking again in every frame does not start over.
    ASSERT_TRUE(stage.Ask(Op::Follow, kHero));
    stage.Run(2.0);
    EXPECT_NEAR(Apart(stage.camera.position, {4, 5, 10}), 0.0f, 1e-2f);
}

TEST(RuntimeCameraRigTests, EasingGoesTheSameWayAtAnyFrameRate)
{
    Stage slow, fast;
    for (auto* stage : {&slow, &fast})
    {
        ASSERT_TRUE(stage->Ask(Op::Follow, kHero));
        stage->Step(0.0);
        stage->hero = Vec3{4, 0, 0};
    }
    slow.Run(0.1, 1.0 / 30.0);
    fast.Run(0.1, 1.0 / 240.0);
    EXPECT_NEAR(slow.camera.position.x, fast.camera.position.x, 1e-3f);
}

TEST(RuntimeCameraRigTests, ARespawnIsACutAndASmallStepInTheDeadZoneIsNothing)
{
    Stage stage;
    ASSERT_TRUE(stage.Set(Setting::DeadZone, 2.0f));
    ASSERT_TRUE(stage.Ask(Op::Follow, kHero));
    stage.Step(0.0);
    stage.hero = Vec3{1.5f, 0, 0};
    stage.Run(1.0);
    EXPECT_NEAR(stage.camera.position.x, 0.0f, 1e-4f);
    EXPECT_FALSE(stage.rig.CurrentView().cut);
    stage.hero = Vec3{100, 0, 0};
    stage.Step(1.0 / 60.0);
    EXPECT_TRUE(stage.rig.CurrentView().cut);
    EXPECT_NEAR(stage.camera.position.x, 100.0f, 1e-3f);
    stage.Step(1.0 / 60.0);
    EXPECT_FALSE(stage.rig.CurrentView().cut);
}

TEST(RuntimeCameraRigTests, WhatItFollowedGoesAndTheCameraWaits)
{
    Stage stage;
    ASSERT_TRUE(stage.Ask(Op::Follow, kHero));
    stage.Run(0.1);
    stage.hero.reset();
    stage.Run(0.5);
    EXPECT_FALSE(stage.rig.Placed());
    EXPECT_NEAR(Apart(stage.rig.CurrentView().pose.position, {0, 5, 10}), 0.0f, 1e-3f);
}

TEST(RuntimeCameraRigTests, ThirdPersonStandsBehindTurnsAndKeepsItsTiltInLimits)
{
    Stage stage;
    ASSERT_TRUE(stage.Ask(Op::ThirdPerson, kHero, 5, 2, 0));
    ASSERT_TRUE(stage.Ask(Op::Turn, {}, 0, 15));
    EXPECT_NEAR(stage.answer[1], 0.0f, 1e-4f);
    stage.Step(0.0);
    // Yaw 0 looks along -Z, so behind is +Z.
    EXPECT_NEAR(Apart(stage.camera.position, {0, 2, 5}), 0.0f, 1e-3f);
    // A quarter turn to the left looks along -X.
    ASSERT_TRUE(stage.Ask(Op::Turn, {}, 90, 0));
    stage.Step(0.0);
    EXPECT_NEAR(Apart(stage.camera.position, {5, 2, 0}), 0.0f, 1e-3f);
    ASSERT_TRUE(stage.Ask(Op::Turn, {}, 0, 500));
    EXPECT_FLOAT_EQ(stage.answer[1], 80.0f);
    EXPECT_FALSE(stage.Set(Setting::PitchLimits, 10, -10));
    ASSERT_TRUE(stage.Set(Setting::PitchLimits, -30, 30));
    EXPECT_FLOAT_EQ(stage.answer[1], 30.0f);
}

TEST(RuntimeCameraRigTests, AWallBringsTheThirdPersonCameraInAtOnceAndItLeavesGently)
{
    Stage stage;
    ASSERT_TRUE(stage.Set(Setting::Smoothing, 0));
    ASSERT_TRUE(stage.Ask(Op::ThirdPerson, kHero, 5, 2, 0));
    ASSERT_TRUE(stage.Ask(Op::Turn, {}, 0, 15));
    stage.Step(0.0);
    stage.wall = 2.0f;
    stage.Step(1.0 / 60.0);
    EXPECT_LT(stage.camera.position.z, 2.0f);
    EXPECT_GT(stage.camera.position.z, 1.5f);
    stage.wall = std::numeric_limits<float>::infinity();
    stage.Step(1.0 / 60.0);
    EXPECT_LT(stage.camera.position.z, 2.5f);
    stage.Run(3.0);
    EXPECT_NEAR(stage.camera.position.z, 5.0f, 1e-2f);

    // Layers arrive whole, and collision can be off.
    ASSERT_TRUE(stage.Set(Setting::CollisionLayers, 5, 32768));
    stage.Step(0.0);
    EXPECT_EQ(stage.layers, 0x80000005u);
    stage.wall = 2.0f;
    ASSERT_TRUE(stage.Set(Setting::Collision, 0));
    stage.Run(1.0);
    EXPECT_NEAR(stage.camera.position.z, 5.0f, 1e-2f);
}

TEST(RuntimeCameraRigTests, FirstPersonSitsAtTheEyes)
{
    Stage stage;
    ASSERT_TRUE(stage.Ask(Op::FirstPerson, kHero, 0, 1.6f, 90));
    EXPECT_FLOAT_EQ(stage.answer[0], 90.0f);
    EXPECT_FLOAT_EQ(stage.answer[2], 3.0f);
    stage.Step(0.0);
    EXPECT_NEAR(Apart(stage.camera.position, {0, 1.6f, 0}), 0.0f, 1e-4f);
    EXPECT_NEAR(Apart(stage.camera.rotation.Rotate({0, 0, -1}), {-1, 0, 0}), 0.0f, 1e-4f);
}

TEST(RuntimeCameraRigTests, ZoomEasesAndEndsExactly)
{
    Stage stage;
    EXPECT_FALSE(stage.Ask(Op::Zoom, {}, 0, 1));
    ASSERT_TRUE(stage.Ask(Op::Zoom, {}, 2, 0.5f));
    stage.Run(0.25);
    EXPECT_NEAR(stage.rig.CurrentView().zoom, 1.5f, 0.05f);
    // The same zoom asked again goes on instead of starting over.
    ASSERT_TRUE(stage.Ask(Op::Zoom, {}, 2, 0.5f));
    stage.Run(0.3);
    EXPECT_FLOAT_EQ(stage.rig.CurrentView().zoom, 2.0f);
    ASSERT_TRUE(stage.Ask(Op::Zoom, {}, 1, 0));
    stage.Step(0.0);
    EXPECT_FLOAT_EQ(stage.rig.CurrentView().zoom, 1.0f);
}

TEST(RuntimeCameraRigTests, AShakeFadesNeverMovesTheCameraAndCanBeTurnedOff)
{
    Stage stage;
    ASSERT_TRUE(stage.Ask(Op::Shake, {}, 1, 0.5f));
    float most = 0;
    for (int frame = 0; frame < 20; ++frame)
    {
        stage.Step(1.0 / 60.0);
        most = std::max(most, Apart(stage.rig.CurrentView().shakeMove, {}));
    }
    EXPECT_GT(most, 0.01f);
    EXPECT_FALSE(stage.rig.Placed());
    EXPECT_NEAR(Apart(stage.rig.CurrentView().pose.position, {0, 5, 10}), 0.0f, 1e-5f);
    stage.Run(0.5);
    EXPECT_EQ(stage.rig.CurrentView().shakeMove, Vec3{});
    EXPECT_EQ(stage.rig.CurrentView().shakeTurn, RuntimeCameraRig::Quat::Identity());

    stage.rig.SetReducedMotion(true);
    ASSERT_TRUE(stage.Ask(Op::Shake, {}, 1, 0.5f));
    stage.Step(1.0 / 60.0);
    EXPECT_EQ(stage.rig.CurrentView().shakeMove, Vec3{});
}

TEST(RuntimeCameraRigTests, ALookTurnsThereAndBackWithoutMovingTheCameraObject)
{
    Stage stage;
    ASSERT_TRUE(stage.Ask(Op::LookAt, kBoss, 1));
    stage.Run(0.8);
    const auto way = stage.rig.CurrentView().pose.rotation.Rotate({0, 0, -1});
    const Vec3 to = *stage.boss - stage.camera.position;
    EXPECT_NEAR(Apart(way, to * (1.0f / Apart(to, {}))), 0.0f, 1e-3f);
    EXPECT_FALSE(stage.rig.Placed());
    stage.Run(1.0);
    EXPECT_NEAR(Apart(stage.rig.CurrentView().pose.rotation.Rotate({0, 0, -1}), {0, 0, -1}), 0.0f, 1e-4f);
}

TEST(RuntimeCameraRigTests, AFlatSceneFollowsOnItsPlaneAndSlidesToALook)
{
    Stage stage;
    stage.flat = true;
    stage.camera.position = {0, 0, 10};
    // A 2D camera never turns, whichever way it was asked to follow.
    ASSERT_TRUE(stage.Ask(Op::ThirdPerson, kHero, 5, 2, 90));
    stage.Step(0.0);
    EXPECT_NEAR(Apart(stage.camera.position, {0, 0, 10}), 0.0f, 1e-4f);
    EXPECT_EQ(stage.camera.rotation, RuntimeCameraRig::Quat::Identity());
    ASSERT_TRUE(stage.Ask(Op::LookAt, kBoss, 1));
    stage.Run(0.8);
    EXPECT_NEAR(Apart(stage.rig.CurrentView().pose.position, {20, 0, 10}), 0.0f, 1e-2f);
    EXPECT_NEAR(stage.camera.position.x, 0.0f, 1e-3f);
}

TEST(RuntimeCameraRigTests, ANewSceneStartsFromItsOwnCamera)
{
    Stage stage;
    ASSERT_TRUE(stage.Ask(Op::Follow, kHero));
    ASSERT_TRUE(stage.Ask(Op::Zoom, {}, 3, 0));
    stage.Run(0.1);
    stage.rig.Reset();
    EXPECT_FALSE(stage.rig.InUse());
    EXPECT_FLOAT_EQ(stage.rig.CurrentView().zoom, 1.0f);
}
