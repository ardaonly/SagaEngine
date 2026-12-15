// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/ServerAuthority/Simulation/PhysicsAuthority.h"
#include "SagaEngine/ServerAuthority/Simulation/PhysicsReplication.h"
#include "SagaEngine/Input/Commands/InputCommand.h"
#include "SagaEngine/ECS/Components/TransformComponent.h"
#if __has_include("SagaEngine/Replication/EcsSnapshotCodec.h")
#include "SagaEngine/Replication/ReplicationManager.h"
#include "SagaEngine/ServerAuthority/Simulation/PhysicsReplicaView.h"
#endif
#include <gtest/gtest.h>
#include <cmath>
#include <limits>

namespace SagaEngine::ServerAuthority::Simulation
{
namespace
{
using namespace Physics;
using Math::Vec3;
using Math::Quat;

class PhysicsCharacter : public testing::Test
{
protected:
    static void SetUpTestSuite() { RegisterPhysicsReplication(); }
    ECS::WorldState world;
    PhysicsAuthority sim{world, {.capacity = 32, .tickRateHz = 64}};
    PhysicsBinding player;

    ECS::EntityHandle Entity(Vec3 p, Quat q = Quat::Identity())
    {
        auto e = world.CreateEntity();
        auto& pose = world.AddComponent<ECS::TransformComponent>(e).transform;
        pose.position = p;
        pose.rotation = q;
        return e;
    }

    PhysicsBinding Box(Vec3 p, Vec3 half, BodyType type = BodyType::Static,
                       Quat q = Quat::Identity(), bool trigger = false, unsigned layer = 1)
    {
        RigidBodyDesc d;
        d.type = type;
        d.shape = CollisionShape::Box(half.x, half.y, half.z);
        d.isTrigger = trigger;
        d.collisionLayer = layer;
        return sim.Attach(Entity(p, q), d).value();
    }

    void Floor() { Box({0, -.5f, 0}, {20, .5f, 20}); }

    void Spawn(Vec3 p = {0, .91f, 0}, CharacterConfig c = {})
    {
        player = sim.AttachCharacter(Entity(p), 1, c).value();
    }

    InputCommand Command(float x = 0, float z = 0, bool jump = false)
    {
        InputCommand cmd;
        cmd.sequence = cmd.clientTick = sim.LastTick() + 1;
        cmd.moveX = x;
        cmd.moveZ = z;
        if (jump) cmd.buttonMask = Input::kButtonJump;
        return cmd;
    }

    void Step()
    {
        EXPECT_EQ(sim.Step(sim.LastTick() + 1, 1. / 64), PhysicsTickResult::Advanced);
    }

    CharacterState Walk(float x = 0, float z = 0, bool jump = false)
    {
        EXPECT_TRUE(sim.QueueMove(1, player, Command(x, z, jump)));
        Step();
        return sim.Character(player).value();
    }
};

TEST_F(PhysicsCharacter, RejectsInvalidSetupAndPreservesOrdinaryBindings)
{
    auto e = Entity({0, 1, 0});
    EXPECT_FALSE(sim.AttachCharacter(e, 0));
    EXPECT_FALSE(sim.AttachCharacter(e, 1, {.radius = -1}));
    EXPECT_FALSE(sim.AttachCharacter(e, 1, {.maxSlopeDegrees = 90}));
    EXPECT_FALSE(sim.AttachCharacter(e, 1, {.jumpSpeed = std::numeric_limits<float>::infinity()}));
    EXPECT_FALSE(sim.AttachCharacter(e, 1, {.skin = .5f}));
    EXPECT_FALSE(sim.AttachCharacter(Entity({}, Quat::FromAxisAngle({1, 0, 0}, .3f)), 1));
    EXPECT_EQ(sim.Queries().BodyCount(), 0u);
    auto plain = sim.Attach(e, {}).value();
    EXPECT_FALSE(sim.Character(plain));
    EXPECT_FALSE(sim.AttachCharacter(e, 1));
    EXPECT_TRUE(sim.Detach(plain));
    auto actor = sim.AttachCharacter(e, 1).value();
    EXPECT_FALSE(sim.SetTarget(actor, {}, Quat::Identity()));
    EXPECT_FALSE(sim.SetShape(actor, CollisionShape::Sphere(1)));
    EXPECT_FALSE(sim.Teleport(actor, {}, Quat::FromAxisAngle({0, 0, 1}, .5f)));
}

TEST_F(PhysicsCharacter, ValidatesOwnerTickSequenceAndReusedEntityBeforeApplyingJump)
{
    Floor();
    Spawn();
    auto cmd = Command(.5f, 0, true);
    EXPECT_FALSE(sim.QueueMove(2, player, cmd));
    EXPECT_FALSE(sim.QueueMove(1, player, Command(1, 1)));
    auto bad = cmd;
    bad.moveY = 1;
    EXPECT_FALSE(sim.QueueMove(1, player, bad));
    bad = cmd;
    ++bad.clientTick;
    EXPECT_FALSE(sim.QueueMove(1, player, bad));
    bad = cmd;
    bad.moveX = std::numeric_limits<float>::quiet_NaN();
    EXPECT_FALSE(sim.QueueMove(1, player, bad));
    ASSERT_TRUE(sim.QueueMove(1, player, cmd));
    EXPECT_FALSE(sim.QueueMove(1, player, cmd));
    const auto old = player;
    ASSERT_TRUE(sim.Detach(old));
    player = sim.AttachCharacter(old.entity, 1).value();
    EXPECT_FALSE(sim.QueueMove(1, old, cmd));
    Step();
    EXPECT_FALSE(sim.Character(player)->jumped);
    EXPECT_FLOAT_EQ(sim.State(player)->position.x, 0);
    const auto jump = Walk(0, 0, true);
    EXPECT_TRUE(jump.jumped);
    EXPECT_FALSE(jump.move.grounded);
    EXPECT_EQ(jump.lastInputSequence, 2u);
    auto replay = Command();
    replay.sequence = 2;
    EXPECT_FALSE(sim.QueueMove(1, player, replay));
}

TEST_F(PhysicsCharacter, FirstTickJumpReleasesGroundAndCannotRepeatInAirOrOnHold)
{
    Floor();
    Spawn();
    ASSERT_TRUE(Walk(0, 0, true).jumped);
    EXPECT_GT(sim.State(player)->position.y, .97f);
    Walk();
    for (int i = 0; i < 85; ++i) EXPECT_FALSE(Walk(0, 0, true).jumped);
    ASSERT_TRUE(sim.Character(player)->move.grounded);
    Walk();
    EXPECT_TRUE(Walk(0, 0, true).jumped);
}

TEST_F(PhysicsCharacter, CeilingCancelsRiseAndActorFallsBackToGround)
{
    Floor();
    Box({0, 2.45f, 0}, {2, .25f, 2});
    Spawn();
    Walk();
    bool ceiling = false;
    for (int i = 0; i < 40; ++i)
    {
        const auto state = Walk(0, 0, i == 0);
        ceiling |= state.move.hitCeiling;
        EXPECT_LE(state.move.position.y, 1.301f);
    }
    EXPECT_TRUE(ceiling);
    EXPECT_TRUE(sim.Character(player)->move.grounded);
}

TEST_F(PhysicsCharacter, SlidesIntoCornerAndPublishesResolvedMotion)
{
    Floor();
    Box({1.5f, 1, 0}, {.25f, 2, 5});
    Box({0, 1, 2.25f}, {5, 2, .25f});
    Spawn();
    ASSERT_TRUE(sim.SetReplicated(player, true));
    for (int i = 0; i < 32; ++i) Walk(.7f, .7f);
    const auto state = sim.Character(player).value();
    EXPECT_TRUE(state.move.hitWall);
    EXPECT_NEAR(state.move.position.x, .84f, .03f);
    EXPECT_NEAR(state.move.position.z, 1.59f, .03f);
    EXPECT_NEAR(sim.ValidatedPosition(player)->x, state.move.position.x, 1e-5f);
    EXPECT_EQ(world.GetComponent<ReplicatedMotion>(player.entity)->linear, state.velocity);
    EXPECT_EQ(world.GetComponent<ECS::TransformComponent>(player.entity)->transform.position, state.move.position);
    EXPECT_EQ(world.GetComponent<ReplicatedBody>(player.entity)->shape.type, ShapeType::Capsule);
    ASSERT_TRUE(sim.Teleport(player, {0, 3, 0}, Quat::Identity()));
    EXPECT_EQ(sim.Character(player)->lastInputSequence, state.lastInputSequence);
    auto fall = Walk();
    EXPECT_LT(fall.velocity.y, 0);
    EXPECT_FALSE(fall.move.grounded);
    EXPECT_EQ(world.GetComponent<ReplicatedMotion>(player.entity)->teleportSerial, 1u);
}

TEST_F(PhysicsCharacter, StepsWithShortStridesAndIgnoresSensorsAndMaskedBodies)
{
    Floor();
    Box({.5f, 1, 0}, {.05f, 1, 1}, BodyType::Static, Quat::Identity(), true);
    Box({.6f, 1, 0}, {.05f, 1, 1}, BodyType::Static, Quat::Identity(), false, 2);
    Box({3, .125f, 0}, {2, .125f, 2});
    Spawn({0, .91f, 0}, {.filter = {1, 1}});
    bool climbed = false;
    for (int i = 0; i < 44; ++i) climbed |= Walk(.5f).move.steppedUp;
    EXPECT_TRUE(climbed);
    EXPECT_NEAR(sim.State(player)->position.y, 1.16f, .02f);
    EXPECT_GT(sim.State(player)->position.x, 1.9f);
    for (int i = 0; i < 44; ++i) Walk(-.5f);
    EXPECT_TRUE(sim.Character(player)->move.grounded);
    EXPECT_NEAR(sim.State(player)->position.y, .91f, .02f);
}

TEST_F(PhysicsCharacter, CannotStepIntoALowCeiling)
{
    Floor();
    Box({3, .15f, 0}, {2, .15f, 2});
    Box({1, 2.05f, 0}, {4, .1f, 2});
    Spawn();
    for (int i = 0; i < 40; ++i) EXPECT_FALSE(Walk(.5f).move.steppedUp);
    EXPECT_LT(sim.State(player)->position.x, 1.f);
    EXPECT_LT(sim.State(player)->position.y, 1.06f);
}

TEST_F(PhysicsCharacter, WalksGentleRampButStopsAtSteepFace)
{
    Floor();
    for (const float angle : {.35f, 1.22f})
    {
        const auto q = Quat::FromAxisAngle({0, 0, 1}, angle);
        const auto ramp = Box(Vec3{1, 0, 0} + q.Rotate({5, -.25f, 0}), {5, .25f, 3}, BodyType::Static, q);
        Spawn();
        for (int i = 0; i < 50; ++i) Walk(.8f);
        const auto p = sim.State(player)->position;
        if (angle < 1)
        {
            EXPECT_GT(p.x, 3);
            EXPECT_GT(p.y, 1.4f);
        }
        else
        {
            EXPECT_LT(p.x, 1.3f);
            EXPECT_LT(p.y, 1.2f);
        }
        ASSERT_TRUE(sim.Detach(player));
        ASSERT_TRUE(sim.Detach(ramp));
    }
}

TEST_F(PhysicsCharacter, RotatingPlatformTransfersPointVelocityOnceOnJump)
{
    const auto lift = Box({0, -.5f, 0}, {3, .5f, 3}, BodyType::Kinematic);
    Spawn({1, .91f, 0});
    ASSERT_TRUE(Walk().move.grounded);
    const auto turn = Quat::FromAxisAngle({0, 1, 0}, .02f);
    ASSERT_TRUE(sim.SetTarget(lift, {.02f, -.5f, 0}, turn));
    const auto jump = Walk(0, 0, true);
    ASSERT_TRUE(jump.jumped);
    const auto travel = Vec3{.02f, 0, 0} + turn.Rotate({1, 0, 0}) - Vec3{1, 0, 0};
    EXPECT_NEAR(jump.move.position.x, 1 + travel.x, .0001f);
    EXPECT_NEAR(jump.move.position.z, travel.z, .0001f);
    EXPECT_NEAR(jump.inheritedVelocity.z, travel.z * 64, .001f);
    for (int i = 2; i <= 8; ++i)
    {
        ASSERT_TRUE(sim.SetTarget(lift, {.02f * i, -.5f, 0}, Quat::Identity()));
        const auto air = Walk();
        EXPECT_NEAR(air.move.position.x, 1 + travel.x * i, .001f);
        EXPECT_NEAR(air.move.position.z, travel.z * i, .001f);
        EXPECT_FALSE(air.move.grounded);
    }
}

TEST_F(PhysicsCharacter, PlatformWarpAndRemovalDoNotLaunchTheRider)
{
    const auto lift = Box({0, -.5f, 0}, {2, .5f, 2}, BodyType::Kinematic);
    Spawn();
    ASSERT_TRUE(Walk().move.grounded);
    ASSERT_TRUE(sim.Teleport(lift, {10, -.5f, 0}, Quat::Identity()));
    auto fall = Walk();
    EXPECT_FALSE(fall.move.grounded);
    EXPECT_FLOAT_EQ(fall.move.position.x, 0);
    EXPECT_EQ(fall.inheritedVelocity, Vec3{});
    ASSERT_TRUE(sim.Teleport(lift, {0, -.5f, 0}, Quat::Identity()));
    ASSERT_TRUE(Walk().move.grounded);
    ASSERT_TRUE(sim.Detach(lift));
    EXPECT_FALSE(Walk(0, 0, true).jumped);
    EXPECT_LT(sim.State(player)->velocity.y, 0);
}
TEST_F(PhysicsCharacter, WalkingOffAnElevatorTransfersVelocityAndLandingClearsIt)
{
    Floor();
    const auto platform = Box({0, 1.5f, 0}, {1, .5f, 2}, BodyType::Kinematic);
    Spawn({0, 2.91f, 0});
    ASSERT_TRUE(Walk().move.grounded);
    CharacterState state;
    for (int i = 1; i <= 32; ++i)
    {
        ASSERT_TRUE(sim.SetTarget(platform, {float(i) / 64, 1.5f + float(i) / 128, 0}, Quat::Identity()));
        state = Walk(1);
        if (!state.move.grounded) break;
    }
    ASSERT_FALSE(state.move.grounded);
    EXPECT_FALSE(state.jumped);
    EXPECT_NEAR(state.inheritedVelocity.x, 1.f, .001f);
    const float departure = state.move.position.x;
    for (int i = 1; i <= 5; ++i)
    {
        state = Walk();
        EXPECT_NEAR(state.move.position.x, departure + float(i) / 64, .001f);
        if (i == 1) EXPECT_GT(state.velocity.y, .3f);
    }
    for (int i = 0; i < 64 && !state.move.grounded; ++i) state = Walk();
    ASSERT_TRUE(state.move.grounded);
    EXPECT_EQ(state.inheritedVelocity, Vec3{});
    EXPECT_NEAR(Walk().move.position.x, state.move.position.x, 1e-5f);
}

#if __has_include("SagaEngine/Replication/EcsSnapshotCodec.h")
TEST_F(PhysicsCharacter, TwoReplicaViewsReceiveSolvedJumpAndTeleportWithoutClientPoses)
{
    Floor();
    Spawn();
    ASSERT_TRUE(sim.SetReplicated(player, true));
    Replication::Interest::InterestManager interest;
    Replication::ReplicationManager manager;
    manager.Initialize(2);
    manager.SetWorldState(&world);
    manager.SetInterestManager(&interest);
    manager.SetReplicationFrequency(64);
    manager.RegisterEcsEntity(player.entity);
    PhysicsReplicaView views[2];
    for (ClientId client : {1u, 2u})
    {
        manager.AddClient(client);
        interest.BindObserver(client, player.entity.id);
        ASSERT_TRUE(manager.BeginEcsReplication(client, player.entity));
    }
    for (int i = 1; i <= 10; ++i)
    {
        if (i == 10) ASSERT_TRUE(sim.Teleport(player, {2, .91f, 0}, Quat::Identity()));
        ASSERT_FALSE(sim.QueueMove(2, player, Command(-1, 0, true)));
        const auto solved = Walk(.4f, 0, i == 2);
        manager.GatherZoneUpdates(1.f / 64, sim.LastTick());
        for (ClientId client : {1u, 2u})
        {
            auto& view = views[client - 1];
            ASSERT_TRUE(manager.SendZoneUpdates(client, [&](const std::uint8_t* data, std::size_t size) {
                return view.Receive({data, size}) == Client::Replication::ApplyOutcome::Ok;
            }));
            const auto id = player.entity.id;
            const auto* pose = view.World().GetComponent<ECS::TransformComponent>(id);
            const auto* motion = view.World().GetComponent<ReplicatedMotion>(id);
            const auto* body = view.World().GetComponent<ReplicatedBody>(id);
            ASSERT_NE(pose, nullptr);
            ASSERT_NE(motion, nullptr);
            ASSERT_NE(body, nullptr);
            EXPECT_EQ(body->shape.type, ShapeType::Capsule);
            EXPECT_EQ(body->generation, player.generation);
            EXPECT_EQ(pose->transform.position, solved.move.position);
            EXPECT_EQ(motion->linear, solved.velocity);
            EXPECT_EQ(motion->teleportSerial, i == 10 ? 1u : 0u);
            if (i == 2) EXPECT_GT(motion->linear.y, 4.f);
            const auto display = view.Sample(id, static_cast<double>(i));
            ASSERT_TRUE(display);
            if (i == 10) EXPECT_EQ(display->transform.position, solved.move.position);
        }
    }
}
#endif
} // namespace
} // namespace SagaEngine::ServerAuthority::Simulation
