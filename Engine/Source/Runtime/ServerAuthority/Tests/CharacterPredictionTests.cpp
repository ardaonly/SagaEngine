// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/ServerAuthority/Simulation/CharacterPrediction.h"
#include "SagaEngine/ServerAuthority/Simulation/PhysicsReplication.h"
#include "SagaEngine/ECS/Components/TransformComponent.h"
#include "SagaEngine/Input/Commands/InputCommand.h"

#include <gtest/gtest.h>
#include <limits>

namespace SagaEngine::ServerAuthority::Simulation
{
namespace
{
using namespace Physics;
using Math::Vec3;
constexpr RigidBodyWorldConfig kWorld{.capacity = 32, .tickRateHz = 64};

class PredictionTest : public testing::Test
{
protected:
    static void SetUpTestSuite() { RegisterPhysicsReplication(); }
    ECS::WorldState world;
    PhysicsAuthority sim{world, kWorld};
    CharacterPrediction client{kWorld};
    PhysicsBinding player;

    ECS::EntityHandle Entity(Vec3 position)
    {
        const auto e = world.CreateEntity();
        world.AddComponent<ECS::TransformComponent>(e).transform.position = position;
        return e;
    }

    PhysicsBinding Box(Vec3 position, Vec3 half, BodyType type = BodyType::Static, bool sensor = false)
    {
        RigidBodyDesc body;
        body.position = position;
        body.type = type;
        body.shape = CollisionShape::Box(half.x, half.y, half.z);
        body.isTrigger = sensor;
        EXPECT_EQ(client.AddStatic(body), type == BodyType::Static && !sensor);
        return sim.Attach(Entity(position), body).value();
    }

    void Spawn(BodyType floor = BodyType::Static)
    {
        Box({0, -.5f, 0}, {20, .5f, 20}, floor);
        player = sim.AttachCharacter(Entity({0, .91f, 0}), 1).value();
        ASSERT_TRUE(client.Reset(sim.Checkpoint(player).value()));
    }

    InputCommand Move(float x, bool jump = false)
    {
        InputCommand cmd;
        cmd.clientTick = sim.LastTick() + 1;
        cmd.sequence = 10 + cmd.clientTick * 2;
        cmd.moveX = x;
        if (jump) cmd.buttonMask = Input::kButtonJump;
        return cmd;
    }

    CharacterCheckpoint Step(float x, bool jump = false, bool lost = false)
    {
        auto cmd = Move(x, jump);
        EXPECT_TRUE(client.Predict(cmd));
        if (!lost) EXPECT_TRUE(sim.QueueMove(1, player, cmd));
        EXPECT_EQ(sim.Step(cmd.clientTick, 1. / 64), PhysicsTickResult::Advanced);
        return sim.Checkpoint(player).value();
    }
};

TEST_F(PredictionTest, CookedFloorMatchesAcrossWorldsAndRejectsWrongRevision)
{
    const Vec3 points[]{{-10, 0, -3}, {-10, 0, 3}, {10, 0, 3}, {10, 0, -3}};
    const std::uint32_t faces[]{0, 1, 2, 0, 2, 3};
    const auto serverFloor = ColliderAsset::Mesh(points, faces, 12);
    const auto localFloor = ColliderAsset::Mesh(points, faces, 12);
    const auto version = serverFloor.Version();
    RigidBodyDesc d;
    d.type = BodyType::Static;
    const auto root = Entity({});
    auto wrong = version;
    ++wrong.revision;
    ASSERT_FALSE(sim.AttachAsset(root, d, serverFloor, wrong));
    EXPECT_FALSE(world.HasComponent<PhysicsMotion>(root));
    ASSERT_FALSE(client.AddStatic(d, localFloor, wrong));
    auto floor = sim.AttachAsset(root, d, serverFloor, version).value();
    EXPECT_FALSE(sim.SetReplicated(floor, true));
    ASSERT_TRUE(client.AddStatic(d, localFloor, version));
    player = sim.AttachCharacter(Entity({0, .91f, 0}), 1).value();
    ASSERT_TRUE(client.Reset(sim.Checkpoint(player).value()));
    EXPECT_FALSE(client.AddStatic(d, localFloor, version));
    CharacterCheckpoint lost;
    for (int i = 0; i < 84; ++i)
    {
        const auto server = Step(1, i == 1, i == 8);
        if (i == 8) lost = server;
        if (i == 20) EXPECT_EQ(client.Reconcile(lost).replayed, 12u);
        if (i >= 20) EXPECT_EQ(client.Current(), server);
    }
    EXPECT_TRUE(client.Current().grounded);
}

TEST_F(PredictionTest, StaticWallAndHeldJumpStayInSync)
{
    Box({3, 2, 0}, {.2f, 2, 2});
    Spawn();
    for (int i = 0; i < 96; ++i)
    {
        const auto server = Step(1, true);
        if (i == 0) EXPECT_GT(server.vertical, 0);
        ASSERT_EQ(client.Current(), server) << i;
        ASSERT_EQ(client.Reconcile(server).action, Correction::Confirmed);
    }
    EXPECT_TRUE(client.Current().grounded);
    EXPECT_NEAR(client.Current().position.x, 2.39f, .03f);
    EXPECT_EQ(client.Pending(), 0u);
}

TEST_F(PredictionTest, LostJumpExpiresByTickAndOnlyTheSuffixIsReplayed)
{
    Spawn();
    const auto first = Step(1);
    const auto lost = Step(1, true, true);
    EXPECT_EQ(lost.lastInputSequence, first.lastInputSequence);
    for (int i = 0; i < 12; ++i) Step(1);
    const auto present = sim.Checkpoint(player).value();
    ASSERT_GT(client.Current().position.y, present.position.y + .3f);
    EXPECT_EQ(client.Reconcile(first).action, Correction::Confirmed);
    const auto result = client.Reconcile(lost);
    EXPECT_EQ(result.action, Correction::Replayed);
    EXPECT_EQ(result.replayed, 12u);
    EXPECT_EQ(client.Pending(), 12u);
    EXPECT_EQ(client.Current(), present);
    EXPECT_EQ(client.Reconcile(lost).action, Correction::Ignored);
    EXPECT_EQ(client.Reconcile(first).action, Correction::Ignored);
    EXPECT_EQ(client.Reconcile(present).action, Correction::Confirmed);
}

TEST_F(PredictionTest, CorrectionsDoNotResimulateTriggerEventsOrMoveTheServer)
{
    const auto sensor = Box({1.5f, 1, 0}, {.25f, 1, 1}, BodyType::Static, true);
    Spawn();
    EXPECT_FALSE(sim.Checkpoint(sensor));
    unsigned enters = 0;
    CharacterCheckpoint lost;
    for (int i = 1; i <= 36; ++i)
    {
        auto state = Step(1, false, i == 3);
        if (i == 3) lost = state;
        for (const auto& event : sim.Contacts())
            if (event.contact.IsTrigger() && event.contact.phase == ContactPhase::Enter) ++enters;
        if (i == 18)
        {
            const auto count = sim.Contacts().size();
            EXPECT_EQ(client.Reconcile(lost).replayed, 15u);
            EXPECT_EQ(sim.Contacts().size(), count);
            EXPECT_EQ(sim.Checkpoint(player).value(), state);
            EXPECT_EQ(client.Current(), state);
        }
    }
    EXPECT_EQ(enters, 1u);
}

TEST_F(PredictionTest, TeleportAndMissingHistoryDropTheOldTimeline)
{
    Spawn();
    CharacterPrediction small{kWorld, {}, 2};
    ASSERT_TRUE(small.Reset(client.Current()));
    CharacterCheckpoint old;
    for (int i = 0; i < 5; ++i)
    {
        ASSERT_TRUE(small.Predict(Move(1)));
        auto state = Step(1);
        if (!i) old = state;
    }
    EXPECT_EQ(small.Pending(), 2u);
    EXPECT_EQ(small.Reconcile(old).action, Correction::Snapped);
    EXPECT_EQ(small.Pending(), 0u);
    EXPECT_EQ(small.Current(), old);

    ASSERT_TRUE(sim.Teleport(player, {-5, 2, 0}, Math::Quat::Identity()));
    auto warp = Step(0);
    Step(1);
    EXPECT_EQ(client.Reconcile(warp).action, Correction::Snapped);
    EXPECT_EQ(client.Current(), warp);
    EXPECT_EQ(client.Pending(), 0u);
    EXPECT_EQ(client.Reconcile(sim.Checkpoint(player).value()).action, Correction::Snapped);
    const auto next = Step(1);
    EXPECT_EQ(client.Current(), next);
}

TEST_F(PredictionTest, MovingPlatformSuspendsPredictionUntilDetachment)
{
    Spawn(BodyType::Kinematic);
    auto onPlatform = Step(0);
    ASSERT_TRUE(onPlatform.movingSupport);
    EXPECT_EQ(client.Reconcile(onPlatform).action, Correction::Snapped);
    EXPECT_FALSE(client.Predict(Move(1)));
    ASSERT_TRUE(sim.QueueMove(1, player, Move(0, true)));
    ASSERT_EQ(sim.Step(2, 1. / 64), PhysicsTickResult::Advanced);
    auto airborne = sim.Checkpoint(player).value();
    ASSERT_FALSE(airborne.movingSupport);
    EXPECT_EQ(client.Reconcile(airborne).action, Correction::Snapped);
    auto next = Step(1, true);
    EXPECT_EQ(client.Current(), next);
}

TEST_F(PredictionTest, RejectsBadInputStaleAcksAndReusedEntities)
{
    EXPECT_FALSE(client.Predict(Move(1)));
    Spawn();
    auto bad = Move(1);
    bad.moveY = 1;
    EXPECT_FALSE(client.Predict(bad));
    bad = Move(1);
    ++bad.clientTick;
    EXPECT_FALSE(client.Predict(bad));
    EXPECT_FALSE(client.Predict(Move(std::numeric_limits<float>::quiet_NaN())));
    EXPECT_FALSE(client.Predict(Move(2)));
    const auto confirmed = Step(0);
    EXPECT_EQ(client.Reconcile(confirmed).action, Correction::Confirmed);
    const auto pending = Step(1);
    auto wrong = pending;
    wrong.lastInputSequence = 0;
    EXPECT_EQ(client.Reconcile(wrong).action, Correction::Ignored);
    wrong = pending;
    wrong.vertical = std::numeric_limits<float>::infinity();
    EXPECT_EQ(client.Reconcile(wrong).action, Correction::Ignored);
    ASSERT_TRUE(sim.Detach(player));
    const auto replacement = sim.AttachCharacter(player.entity, 1).value();
    ASSERT_FALSE(sim.Checkpoint(player));
    const auto fresh = sim.Checkpoint(replacement).value();
    EXPECT_EQ(client.Reconcile(fresh).action, Correction::Ignored);
    EXPECT_EQ(client.Current(), pending);
    ASSERT_TRUE(client.Reset(fresh));
    EXPECT_EQ(client.Pending(), 0u);
}
} // namespace
} // namespace SagaEngine::ServerAuthority::Simulation
