// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/ServerAuthority/Simulation/PhysicsFireControl.h"
#include "SagaEngine/ECS/Components/TransformComponent.h"
#include "SagaEngine/Input/Commands/InputCommandSerializer.h"

#include <gtest/gtest.h>
#include <limits>
#include <stdexcept>

namespace SagaEngine::ServerAuthority::Simulation
{
namespace
{
using namespace Physics;
using Math::Vec3;
using Decision = FireDecision;
using Status = HistoricalRayStatus;
constexpr Vec3 Right{1, 0, 0};

struct FireTest : testing::Test
{
    static void SetUpTestSuite() { RegisterPhysicsReplication(); }
    ECS::WorldState world;
    PhysicsAuthority sim{world, {.capacity = 8, .gravity = 0, .tickRateHz = 64}};
    PhysicsBinding Spawn(float x, ClientId owner = 0)
    {
        const auto entity = world.CreateEntity();
        world.AddComponent<ECS::TransformComponent>(entity).transform.position.x = x;
        RigidBodyDesc d;
        d.type = owner ? BodyType::Dynamic : BodyType::Kinematic;
        d.shape = CollisionShape::Box(.5f, .5f, .5f);
        return sim.Attach(entity, d, owner).value();
    }
    PhysicsBinding shooter = Spawn(0, 7);
    PhysicsBinding target = Spawn(5);
    PhysicsFireControl control{sim, 7, shooter, {.range = 10, .intervalTicks = 2,
                                                .maxRewindTicks = 4, .maxInputAgeTicks = 4}};
    void SetUp() override { ASSERT_TRUE(sim.ConfigureRayHistory(5, 8)); }

    void Step(Vec3 aim = Right)
    {
        ASSERT_EQ(sim.Step(sim.LastTick() + 1, 1. / 64), PhysicsTickResult::Advanced);
        ASSERT_TRUE(control.RecordAim(aim));
    }

    Input::InputCommand Press(std::uint32_t sequence)
    {
        auto cmd = Input::MakeInputCommand(sequence, static_cast<std::uint32_t>(sim.LastTick()), 0);
        Input::SetButton(cmd, Input::kButtonFire, true);
        return cmd;
    }
};

TEST_F(FireTest, WireCommandCannotChooseHistoryOriginAimOrRange)
{
    using Codec = Input::InputCommandSerializer;
    Step();
    ASSERT_TRUE(sim.SetTarget(target, {5, 3, 0}, Math::Quat::Identity()));
    Step({0, 1, 0});
    auto input = Press(1);
    input.clientTimeUs = ~std::uint64_t{};
    input.lookX = Input::FixedFromFloat(-1);
    const auto bytes = Codec::Serialize(input);
    Input::InputCommand decoded{};
    ASSERT_EQ(Codec::Deserialize(bytes, decoded), Codec::DeserializeResult::Ok);
    const auto result = control.Submit(7, decoded, 1);
    ASSERT_TRUE(result.Fired());
    EXPECT_EQ(result.viewTick, 1u);
    EXPECT_EQ(result.ray.target, target);
    EXPECT_NEAR(result.ray.distance, 4.5f, .0001f);
    EXPECT_EQ(control.Submit(7, decoded, 1).decision, Decision::StaleSequence);
    Step();
    Step();
    auto old = Press(2);
    old.simulationTick = 3;
    const auto miss = control.Submit(7, old, 0);
    ASSERT_TRUE(miss.Fired());
    EXPECT_EQ(miss.viewTick, 4u);
    EXPECT_EQ(miss.ray.status, Status::Miss);
}

TEST_F(FireTest, InvalidAndForeignInputCannotAdvanceTheOwnerSequence)
{
    Step();
    auto cmd = Press(8);
    EXPECT_EQ(control.Submit(9, cmd, 0).decision, Decision::WrongSender);
    Input::SetButton(cmd, Input::kButtonFire, false);
    EXPECT_EQ(control.Submit(7, cmd, 0).decision, Decision::NoAction);
    cmd = Press(8);
    ++cmd.version;
    EXPECT_EQ(control.Submit(7, cmd, 0).decision, Decision::InvalidInput);
    cmd = Press(8);
    ++cmd.simulationTick;
    EXPECT_EQ(control.Submit(7, cmd, 0).decision, Decision::InvalidTick);
    EXPECT_EQ(control.Submit(7, Press(0), 0).decision, Decision::InvalidInput);
    EXPECT_TRUE(control.Submit(7, Press(1), 0).Fired());
}

TEST_F(FireTest, MissAndBlockedPressCannotBeReplayedAfterCooldown)
{
    Step({0, 1, 0});
    const auto miss = control.Submit(7, Press(1), 0);
    ASSERT_TRUE(miss.Fired());
    EXPECT_EQ(miss.ray.status, Status::Miss);
    Step();
    const auto early = Press(2);
    EXPECT_EQ(control.Submit(7, early, 0).decision, Decision::Cooldown);
    Step();
    EXPECT_EQ(control.Submit(7, early, 0).decision, Decision::StaleSequence);
    EXPECT_EQ(control.Submit(7, Press(3), 2).decision, Decision::OldView);
    auto copy = Press(4);
    copy.simulationTick = 1;
    EXPECT_EQ(control.Submit(7, copy, 0).decision, Decision::InvalidTick);
    EXPECT_EQ(control.Submit(7, Press(5), 0).ray.target, target);
}

TEST_F(FireTest, NoLiveFallbackForMissingSamplesOrLostHistory)
{
    ASSERT_EQ(sim.Step(1, 1. / 64), PhysicsTickResult::Advanced);
    EXPECT_FALSE(control.RecordAim({}));
    EXPECT_EQ(control.Submit(7, Press(1), 0).decision, Decision::MissingAim);
    EXPECT_TRUE(control.RecordAim(Right));
    EXPECT_FALSE(control.RecordAim({0, 1, 0}));
    EXPECT_EQ(control.Submit(7, Press(2), 1).decision, Decision::TooMuchDelay);
    ASSERT_TRUE(sim.ConfigureRayHistory(0, 0));
    const auto unavailable = control.Submit(7, Press(3), 0);
    EXPECT_EQ(unavailable.decision, Decision::QueryRejected);
    EXPECT_EQ(unavailable.ray.status, Status::Disabled);
    ASSERT_TRUE(sim.ConfigureRayHistory(5, 8));
    for (int i = 0; i < 5; ++i) Step();
    EXPECT_EQ(control.Submit(7, Press(4), 5).decision, Decision::TooMuchDelay);
    auto old = Press(5);
    old.simulationTick = 1;
    EXPECT_EQ(control.Submit(7, old, 0).decision, Decision::InvalidTick);
    EXPECT_TRUE(control.Submit(7, Press(6), 4).Fired());
}

TEST_F(FireTest, DetachedBindingAndWarpInvalidateOldShots)
{
    Step();
    ASSERT_TRUE(sim.Teleport(shooter, {-1, 0, 0}, Math::Quat::Identity()));
    EXPECT_EQ(control.Submit(7, Press(1), 0).ray.status, Status::MissingSource);
    Step();
    ASSERT_TRUE(sim.Detach(shooter));
    const auto replacement = sim.Attach(shooter.entity, RigidBodyDesc{}, 7).value();
    EXPECT_NE(replacement.generation, shooter.generation);
    EXPECT_FALSE(control.RecordAim(Right));
    EXPECT_EQ(control.Submit(7, Press(2), 0).ray.status, Status::Unauthorized);
}

TEST_F(FireTest, RetiredCoverConsumesTheShot)
{
    const auto cover = Spawn(2);
    Step();
    ASSERT_TRUE(sim.Detach(cover));
    const auto result = control.Submit(7, Press(1), 0);
    EXPECT_TRUE(result.Fired());
    EXPECT_EQ(result.ray.status, Status::RetiredBlocker);
    EXPECT_EQ(result.ray.target, PhysicsBinding{});
    Step();
    EXPECT_EQ(control.Submit(7, Press(2), 0).decision, Decision::Cooldown);
}

TEST_F(FireTest, PolicyRejectsInvalidLimitsAndBoundsRayLength)
{
    EXPECT_THROW((PhysicsFireControl(sim, 7, shooter, {.range = 0})), std::invalid_argument);
    EXPECT_THROW((PhysicsFireControl(sim, 7, shooter, {.intervalTicks = 0})), std::invalid_argument);
    EXPECT_THROW((PhysicsFireControl(sim, 7, shooter, {.maxRewindTicks = 64})), std::invalid_argument);
    PhysicsFireControl shortRay(sim, 7, shooter, {.range = 3});
    Step();
    ASSERT_TRUE(shortRay.RecordAim(Right));
    EXPECT_EQ(shortRay.Submit(7, Press(1), 0).ray.status, Status::Miss);
}

TEST_F(FireTest, SequenceWrapDoesNotReviveOlderPackets)
{
    Step();
    constexpr auto high = std::numeric_limits<std::uint32_t>::max();
    ASSERT_TRUE(control.Submit(7, Press(high), 0).Fired());
    Step();
    Step();
    EXPECT_TRUE(control.Submit(7, Press(1), 0).Fired());
    EXPECT_EQ(control.Submit(7, Press(high), 0).decision, Decision::StaleSequence);
}
} // namespace
} // namespace SagaEngine::ServerAuthority::Simulation
