// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/ServerAuthority/Simulation/PhysicsAuthority.h"
#include "SagaEngine/ECS/Components/TransformComponent.h"
#include "SagaEngine/ECS/StandardComponents.h"
#include "SagaEngine/Simulation/SimulationTick.h"
#include <gtest/gtest.h>

#include <limits>
#include <stdexcept>

namespace SagaEngine::ServerAuthority::Simulation
{
namespace
{
using namespace SagaEngine::Physics;
using SagaEngine::Simulation::SimulationTick;
constexpr double dt = 1.0 / 64.0;

InputCommand Move(std::uint64_t tick, float x = 1)
{
    InputCommand cmd;
    cmd.sequence = cmd.clientTick = tick;
    cmd.moveX = x;
    return cmd;
}

TEST(PhysicsClock, HostTimeDrivesFreeMotionPlatformsAndAccumulation)
{
    EXPECT_THROW((RigidBodyWorld({.tickRateHz = 0})), std::invalid_argument);
    for (unsigned rate : {60u, 64u})
    {
        RigidBodyWorld world({.gravity = 0, .tickRateHz = rate});
        RigidBodyDesc ball;
        ball.linearDamping = 0;
        ball.velocity.x = 1;
        const auto id = world.AddBody(ball);
        RigidBodyDesc lift;
        lift.position.y = 3;
        lift.type = BodyType::Kinematic;
        const auto platform = world.AddBody(lift);
        ASSERT_DOUBLE_EQ(world.StepSeconds(), 1. / rate);
        ASSERT_TRUE(world.SetKinematicTarget(platform, {0, 4, 0}, Math::Quat::Identity()));
        EXPECT_NEAR(world.GetBody(platform)->velocity.y, float(rate), 0.001f);
        for (unsigned i = 0; i < 10 * rate; ++i)
            ASSERT_EQ(world.Advance(1. / rate), 1);
        EXPECT_NEAR(world.GetBody(id)->position.x, 10.f, 0.001f);
        EXPECT_NEAR(world.GetBody(platform)->position.y, 4.f, 0.001f);
        EXPECT_EQ(world.Advance(1.0), 15);
    }
}

TEST(PhysicsClock, SpeculativeContactUsesTheWorldStep)
{
    for (unsigned rate : {60u, 64u})
    {
        RigidBodyWorld world({.gravity = 0, .tickRateHz = rate});
        RigidBodyDesc d;
        d.type = BodyType::Static;
        ASSERT_NE(world.AddBody(d), BodyId::kInvalid);
        d.type = BodyType::Dynamic;
        d.position.x = 1.016f;
        d.linearDamping = 0;
        d.velocity.x = -1;
        ASSERT_NE(world.AddBody(d), BodyId::kInvalid);
        world.Step();
        EXPECT_EQ(world.GetContactEvents().size(), rate == 60 ? 1u : 0u);
    }
}

class AuthorityTest : public testing::Test
{
protected:
    static void SetUpTestSuite()
    {
        ECS::EnsureStandardComponentsRegistered();
        auto& registry = ECS::ComponentRegistry::Instance();
        if (!registry.IsRegistered<PhysicsMotion>())
            registry.Register<PhysicsMotion>(4101, "PhysicsMotion");
    }
    ECS::WorldState world;
    PhysicsAuthority sim{world, {.gravity = 0, .tickRateHz = 64}};

    ECS::EntityHandle Make(float x)
    {
        const auto e = world.CreateEntity();
        world.AddComponent<ECS::TransformComponent>(e).transform.position.x = x;
        return e;
    }
};

TEST_F(AuthorityTest, RejectsForeignDuplicateAndWrongTickWithoutSpendingInput)
{
    const auto actor = sim.Attach(Make(0), {}, 1).value();
    const auto other = sim.Attach(Make(4), {}, 2).value();
    EXPECT_FALSE(sim.QueueMove(2, actor, Move(1)));
    EXPECT_FALSE(sim.QueueMove(1, other, Move(1)));
    EXPECT_FALSE(sim.QueueMove(1, actor, Move(1, 2)));
    EXPECT_FALSE(sim.QueueMove(1, actor, Move(2)));
    EXPECT_TRUE(sim.QueueMove(1, actor, Move(1)));
    EXPECT_FALSE(sim.QueueMove(1, actor, Move(1)));
    auto extra = Move(1);
    extra.sequence = 2;
    EXPECT_FALSE(sim.QueueMove(1, actor, extra));
    EXPECT_EQ(sim.Step(2, dt), PhysicsTickResult::Gap);
    EXPECT_EQ(sim.Step(1, 1. / 60), PhysicsTickResult::WrongDelta);
    EXPECT_EQ(sim.Step(1, std::numeric_limits<double>::quiet_NaN()), PhysicsTickResult::WrongDelta);
    EXPECT_EQ(sim.Step(1, dt), PhysicsTickResult::Advanced);
    EXPECT_EQ(sim.Step(1, dt), PhysicsTickResult::Duplicate);
    EXPECT_NEAR(sim.State(actor)->position.x, 6.f / 64, 0.0001f);
    EXPECT_FLOAT_EQ(sim.State(other)->position.x, 4.f);
    EXPECT_TRUE(sim.QueueMove(1, actor, Move(2)));
    EXPECT_EQ(sim.Step(2, dt), PhysicsTickResult::Advanced);
    EXPECT_NEAR(sim.State(actor)->position.x, 12.f / 64, 0.0001f);
}

TEST_F(AuthorityTest, CollisionWinsOverRequestedMovementAndUpdatesEcs)
{
    const auto actor = sim.Attach(Make(0), {}, 1).value();
    RigidBodyDesc wall;
    wall.type = BodyType::Static;
    wall.shape = CollisionShape::Box(0.25f, 2, 2);
    ASSERT_TRUE(sim.Attach(Make(2), wall));
    for (unsigned i = 1; i <= 64; ++i)
    {
        ASSERT_TRUE(sim.QueueMove(1, actor, Move(i)));
        ASSERT_EQ(sim.Step(i, dt), PhysicsTickResult::Advanced);
        const auto p = sim.State(actor)->position;
        EXPECT_FLOAT_EQ(world.GetComponent<ECS::TransformComponent>(actor.entity)->transform.position.x, p.x);
        EXPECT_FLOAT_EQ(sim.ValidatedPosition(actor)->x, p.x);
        EXPECT_FLOAT_EQ(world.GetComponent<PhysicsMotion>(actor.entity)->linear.x, sim.State(actor)->velocity.x);
    }
    EXPECT_GT(sim.State(actor)->position.x, 1.f);
    EXPECT_LT(sim.State(actor)->position.x, 1.4f);
}

TEST_F(AuthorityTest, ExpiredEntityAndQueuedInputCannotReachReplacement)
{
    RigidBodyDesc sensor;
    sensor.type = BodyType::Static;
    sensor.isTrigger = true;
    ASSERT_TRUE(sim.Attach(Make(0), sensor));
    const auto old = sim.Attach(Make(.75f), {}, 1).value();
    ASSERT_EQ(sim.Step(1, dt), PhysicsTickResult::Advanced);
    ASSERT_EQ(sim.Contacts().size(), 1u);
    ASSERT_TRUE(sim.QueueMove(1, old, Move(2)));
    ASSERT_TRUE(world.DestroyEntity(old.entity));
    const auto next = Make(.75f);
    ASSERT_EQ(next.id, old.entity.id);
    EXPECT_FALSE(sim.State(old));
    ASSERT_EQ(sim.Step(2, dt), PhysicsTickResult::Advanced);
    ASSERT_EQ(sim.Contacts().size(), 1u);
    EXPECT_EQ(sim.Contacts()[0].b, old);
    EXPECT_EQ(sim.Contacts()[0].contact.phase, ContactPhase::Exit);
    const auto live = sim.Attach(next, {}, 1).value();
    EXPECT_FALSE(sim.QueueMove(1, old, Move(3)));
    EXPECT_FALSE(sim.Detach(old));
    ASSERT_EQ(sim.Step(3, dt), PhysicsTickResult::Advanced);
    EXPECT_FLOAT_EQ(sim.State(live)->position.x, .75f);
    EXPECT_TRUE(sim.Detach(live));
    const auto rebound = sim.Attach(next, {}, 1).value();
    EXPECT_NE(rebound, live);
    EXPECT_FALSE(sim.Impulse(live, {2, 0, 0}));
}

TEST_F(AuthorityTest, QueriesResolveOnlyLiveBindings)
{
    const auto actor = sim.Attach(Make(0), {}, 1).value();
    const auto prop = sim.Attach(Make(3), {}).value();
    const QueryFilter filter{.ignoreBody = sim.QueryId(actor).value()};
    const auto hit = sim.Queries().Raycast({}, {1, 0, 0}, 8, filter);
    ASSERT_EQ(sim.ResolveHit(hit.body), prop);
    ASSERT_TRUE(sim.Detach(prop));
    const auto replacement = sim.Attach(prop.entity, {}).value();
    EXPECT_FALSE(sim.ResolveHit(hit.body));
    EXPECT_FALSE(sim.QueryId(prop));
    const auto next = sim.Queries().Raycast({}, {1, 0, 0}, 8, filter);
    EXPECT_EQ(sim.ResolveHit(next.body), replacement);
    ASSERT_TRUE(world.DestroyEntity(replacement.entity));
    EXPECT_FALSE(sim.ResolveHit(next.body));
    EXPECT_FALSE(sim.QueryId(replacement));
}

TEST_F(AuthorityTest, HostTicksDriveContactsEvenAfterLateStart)
{
    PhysicsAuthority late(world, {.gravity = 0, .tickRateHz = 64}, 8000);
    RigidBodyDesc sensor;
    sensor.type = BodyType::Static;
    sensor.isTrigger = true;
    ASSERT_TRUE(late.Attach(Make(0), sensor));
    const auto prop = late.Attach(Make(.75f), {}).value();
    EXPECT_FALSE(late.QueueMove(1, prop, Move(8001)));
    EXPECT_TRUE(late.Impulse(prop, {1, 0, 0}));
    ASSERT_EQ(late.Step(8001, dt), PhysicsTickResult::Advanced);
    ASSERT_EQ(late.Contacts().size(), 1u);
    EXPECT_EQ(late.Contacts()[0].contact.step, 8001u);
    EXPECT_EQ(late.Step(8001, dt), PhysicsTickResult::Duplicate);
    EXPECT_EQ(late.LastTick(), 8001u);
}

TEST_F(AuthorityTest, RenderCadenceDoesNotDriveAuthority)
{
    for (unsigned fps : {30u, 60u, 144u})
    {
        SimulationTick clock(64);
        PhysicsAuthority local(world, {.gravity = 0, .tickRateHz = clock.TickRate()});
        RigidBodyDesc freeBody;
        freeBody.linearDamping = 0;
        const auto actor = local.Attach(Make(0), freeBody, 1).value();
        for (unsigned frame = 0; frame < fps * 2 + 1 && local.LastTick() < 128; ++frame)
        {
            const auto count = clock.Advance(1. / fps);
            for (auto i = count; i > 0 && local.LastTick() < 128; --i)
            {
                const auto tick = clock.CurrentTick() - i + 1;
                ASSERT_TRUE(local.QueueMove(1, actor, Move(tick)));
                ASSERT_EQ(local.Step(tick, clock.FixedDelta()), PhysicsTickResult::Advanced);
            }
        }
        EXPECT_EQ(local.LastTick(), 128u);
        EXPECT_NEAR(local.State(actor)->position.x, 12.f, 0.001f);
    }
}
} // namespace
} // namespace SagaEngine::ServerAuthority::Simulation
