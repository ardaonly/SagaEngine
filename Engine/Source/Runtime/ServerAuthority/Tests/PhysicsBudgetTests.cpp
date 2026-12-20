// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/Physics/RigidBodyWorld.h"
#include <gtest/gtest.h>
#include <cmath>
#include <limits>
#include <stdexcept>

#if __has_include("SagaEngine/Replication/EcsSnapshotCodec.h")
#include "SagaEngine/ECS/Components/TransformComponent.h"
#include "SagaEngine/Replication/ReplicationManager.h"
#include "SagaEngine/ServerAuthority/Simulation/PhysicsAuthority.h"
#include "SagaEngine/ServerAuthority/Simulation/PhysicsReplicaView.h"
#endif

namespace SagaEngine::ServerAuthority::Simulation
{
namespace
{
using namespace Physics;

TEST(PhysicsBudget, CollisionIntervalsRespectOuterTickAndActivity)
{
    EXPECT_THROW((RigidBodyWorld{RigidBodyWorldConfig{.collisionSteps = 0}}), std::invalid_argument);
    EXPECT_THROW((RigidBodyWorld{RigidBodyWorldConfig{.collisionSteps = 17}}), std::invalid_argument);
    RigidBodyWorld world({.capacity = 4, .gravity = 0, .tickRateHz = 64, .collisionSteps = 8});
    RigidBodyDesc d;
    d.velocity = {1, 0, 0};
    d.linearDamping = 0;
    const auto moving = world.AddBody(d);
    ASSERT_NE(moving, BodyId::kInvalid);
    EXPECT_EQ(world.ActiveBodyCount(), 1u);
    int callbacks = 0;
    EXPECT_EQ(world.Advance(1. / 64, [&](float) { ++callbacks; }), 1);
    EXPECT_EQ(callbacks, 1);
    EXPECT_NEAR(world.GetBody(moving)->position.x, 1.f / 64, 1e-6f);
    EXPECT_TRUE(world.SleepBody(moving));
    EXPECT_EQ(world.ActiveBodyCount(), 0u);
    EXPECT_TRUE(world.WakeBody(moving));
    EXPECT_EQ(world.ActiveBodyCount(), 1u);
}

TEST(PhysicsBudget, SpinningBarCrossesSensorBetweenEndpointPoses)
{
    // The tip sweeps ~1 radian per tick. Translation-only CCD has no path.
    const auto probe = [](int intervals) {
        RigidBodyWorld world({.capacity = 4, .gravity = 0, .tickRateHz = 64,
                              .collisionSteps = intervals});
        RigidBodyDesc bar;
        bar.shape = CollisionShape::Box(2, .04f, .06f);
        bar.angularVelocity = {0, 0, 64};
        bar.angularDamping = 0;
        bar.continuous = true;
        const auto id = world.AddBody(bar);
        EXPECT_NE(id, BodyId::kInvalid);
        RigidBodyDesc sensor;
        sensor.type = BodyType::Static;
        sensor.shape = CollisionShape::Sphere(.11f);
        sensor.position = {1.5f * std::cos(.5f), 1.5f * std::sin(.5f), 0};
        sensor.isTrigger = true;
        EXPECT_NE(world.AddBody(sensor), BodyId::kInvalid);
        world.Step();
        const auto events = world.GetContactEvents();
        if (events.empty()) return false;
        EXPECT_EQ(events.size(), 1u);
        EXPECT_EQ(events.front().phase, ContactPhase::Enter);
        EXPECT_EQ(events.front().step, 1u);
        EXPECT_TRUE(events.front().IsTrigger());
        world.Step();
        const auto next = world.GetContactEvents();
        EXPECT_EQ(next.size(), 1u);
        if (!next.empty()) EXPECT_EQ(next.front().phase, ContactPhase::Exit);
        return true;
    };
    EXPECT_FALSE(probe(1));
    EXPECT_TRUE(probe(8));
}

#if __has_include("SagaEngine/Replication/EcsSnapshotCodec.h")
TEST(PhysicsBudget, RevalidatesComponentsAndHandlesAfterDenseRemoval)
{
    RegisterPhysicsReplication();
    ECS::WorldState world;
    PhysicsAuthority sim(world, {.capacity = 12, .gravity = 0, .tickRateHz = 64});
    std::vector<PhysicsBinding> bindings;
    for (int i = 0; i < 6; ++i)
    {
        const auto entity = world.CreateEntity();
        world.AddComponent<ECS::TransformComponent>(entity).transform.position.x = 3.f * i;
        bindings.push_back(sim.Attach(entity, {}).value());
        ASSERT_TRUE(sim.SetReplicated(bindings.back(), true));
        ASSERT_TRUE(sim.Sleep(bindings.back()));
    }
    ASSERT_EQ(sim.Step(1, 1. / 64), PhysicsTickResult::Advanced);
    const auto last = bindings.back();
    const auto stable = world.Changes();
    ASSERT_EQ(sim.Step(2, 1. / 64), PhysicsTickResult::Advanced);
    EXPECT_FALSE(world.ChangedSince(last.entity, ECS::TransformComponent::kTypeId, stable));
    EXPECT_FALSE(world.ChangedSince(last.entity, ReplicatedMotion::kTypeId, stable));

    // Compaction can move the last row in each of four independent blocks.
    world.RemoveComponent<PhysicsMotion>(bindings[0].entity);
    world.RemoveComponent<ReplicatedMotion>(bindings[1].entity);
    world.RemoveComponent<ReplicatedBody>(bindings[2].entity);
    ASSERT_TRUE(world.SetParent(bindings[3].entity, last.entity));
    ASSERT_TRUE(world.DestroyEntity(bindings[4].entity));
    const auto replacement = world.CreateEntity();
    ASSERT_EQ(replacement.id, bindings[4].entity.id);
    world.AddComponent<ECS::TransformComponent>(replacement).transform.position.x = 99.f;
    ASSERT_TRUE(sim.Impulse(last, {1, 0, 0}));
    ASSERT_EQ(sim.Step(3, 1. / 64), PhysicsTickResult::Advanced);
    EXPECT_EQ(sim.Queries().BodyCount(), 1u);
    for (std::size_t i = 0; i + 1 < bindings.size(); ++i)
        EXPECT_FALSE(sim.State(bindings[i]));
    EXPECT_EQ(world.GetComponent<ECS::TransformComponent>(replacement)->transform.position.x, 99.f);
    EXPECT_FALSE(world.HasComponent<PhysicsMotion>(replacement));
    const auto current = sim.State(last).value();
    EXPECT_GT(current.position.x, 15.f);
    EXPECT_EQ(world.GetComponent<ECS::TransformComponent>(last.entity)->transform.position, current.position);
    EXPECT_EQ(world.GetComponent<PhysicsMotion>(last.entity)->linear, current.velocity);
    EXPECT_FALSE(world.GetComponent<ReplicatedMotion>(last.entity)->asleep);
    EXPECT_TRUE(world.ChangedSince(last.entity, ReplicatedMotion::kTypeId, stable));
}

TEST(PhysicsBudget, AreaUpdatesFollowParentMotionAndDropStaleGenerations)
{
    RegisterPhysicsReplication();
    ECS::WorldState world;
    Replication::Interest::InterestManager interest;
    Replication::ReplicationManager manager;
    manager.Initialize(1);
    manager.SetWorldState(&world);
    manager.SetInterestManager(&interest);
    const auto root = world.CreateEntity();
    const auto child = world.CreateEntity();
    world.AddComponent<ECS::TransformComponent>(root).transform.position.x = 20;
    world.AddComponent<ECS::TransformComponent>(child).transform.position.x = 2;
    ASSERT_TRUE(world.SetParent(child, root));
    manager.RegisterEcsEntity(root);
    manager.RegisterEcsEntity(child);
    manager.AddClient(1);
    interest.BindObserver(1, root.id);
    ASSERT_TRUE(manager.BeginEcsReplication(1, root));
    Replication::Interest::Vector3 position;
    manager.GatherZoneUpdates(1.f / 64, 1);
    ASSERT_TRUE(interest.GetEntityPosition(child.id, position));
    EXPECT_EQ(position.x, 22.f);

    // Scripts may edit a transform directly, without a new change cursor.
    world.GetComponent<ECS::TransformComponent>(root)->transform.position.x = -8;
    manager.GatherZoneUpdates(1.f / 64, 2);
    ASSERT_TRUE(interest.GetEntityPosition(child.id, position));
    EXPECT_EQ(position.x, -6.f);
    ASSERT_TRUE(world.DestroyEntity(child));
    const auto replacement = world.CreateEntity();
    ASSERT_EQ(replacement.id, child.id);
    world.AddComponent<ECS::TransformComponent>(replacement).transform.position.x = 99;
    manager.GatherZoneUpdates(1.f / 64, 3);
    EXPECT_FALSE(interest.GetEntityPosition(child.id, position));
    manager.RegisterEcsEntity(replacement);
    manager.GatherZoneUpdates(1.f / 64, 4);
    ASSERT_TRUE(interest.GetEntityPosition(replacement.id, position));
    EXPECT_EQ(position.x, 99.f);
    world.RemoveComponent<ECS::TransformComponent>(replacement);
    manager.GatherZoneUpdates(1.f / 64, 5);
    EXPECT_FALSE(interest.GetEntityPosition(replacement.id, position));
}

TEST(PhysicsBudget, RemoteTranslationAccumulatesAgainstLastSuccessfulImage)
{
    RegisterPhysicsReplication();
    ECS::WorldState world;
    PhysicsAuthority sim(world, {.capacity = 8, .gravity = 0, .tickRateHz = 64});
    Replication::Interest::InterestManager interest({.cullRadius = 5, .useSpatialIndex = true});
    Replication::ReplicationManager manager;
    manager.Initialize(2);
    manager.SetWorldState(&world);
    manager.SetInterestManager(&interest);
    const auto observer = world.CreateEntity();
    world.AddComponent<ECS::TransformComponent>(observer).transform.position.x = -3;
    const auto entity = world.CreateEntity();
    world.AddComponent<ECS::TransformComponent>(entity);
    RigidBodyDesc d;
    d.velocity = {1, 0, 0};
    d.linearDamping = 0;
    const auto body = sim.Attach(entity, d).value();
    ASSERT_TRUE(sim.SetReplicated(body, true));
    manager.RegisterEcsEntity(observer);
    manager.RegisterEcsEntity(entity);
    constexpr auto marker = ReplicatedMotion::kTypeId;
    EXPECT_FALSE(manager.SetPositionTolerance(1, marker, .04f, 8));
    for (const auto client : {1u, 2u})
    {
        manager.AddClient(client);
        interest.BindObserver(client, observer.id);
        ASSERT_TRUE(manager.BeginEcsReplication(client, observer));
    }
    EXPECT_FALSE(manager.SetPositionTolerance(1, marker, std::numeric_limits<float>::infinity(), 8));
    EXPECT_FALSE(manager.SetPositionTolerance(1, marker, .04f, 0));
    ASSERT_TRUE(manager.SetPositionTolerance(1, marker, .04f, 8));
    PhysicsReplicaView coarse, exact;
    const auto advance = [&] {
        ASSERT_EQ(sim.Step(sim.LastTick() + 1, 1. / 64), PhysicsTickResult::Advanced);
        manager.GatherZoneUpdates(1.f / 64, sim.LastTick());
    };
    const auto send = [&](unsigned client, PhysicsReplicaView& view) {
        std::vector<std::uint8_t> packet;
        const bool sent = manager.SendZoneUpdates(client, [&](const auto* p, auto n) {
            packet.assign(p, p + n);
            return true;
        });
        if (sent) EXPECT_EQ(view.Receive(packet), Client::Replication::ApplyOutcome::Ok);
        return sent;
    };
    const auto reject = [&] {
        bool attempted = false;
        EXPECT_FALSE(manager.SendZoneUpdates(1, [&](auto, auto) { attempted = true; return false; }));
        EXPECT_TRUE(attempted);
    };
    advance();
    reject(); // A failed first enqueue must leave the full snapshot available.
    ASSERT_TRUE(send(1, coarse));
    ASSERT_TRUE(send(2, exact));
    for (int i = 0; i < 2; ++i)
    {
        advance();
        EXPECT_FALSE(send(1, coarse));
        EXPECT_TRUE(send(2, exact));
    }
    EXPECT_EQ(coarse.LastTick(), 1u);
    advance();
    reject(); // Retry the delta against the last successful baseline.
    ASSERT_TRUE(send(1, coarse));
    ASSERT_EQ(coarse.LastTick(), 4u);
    EXPECT_EQ(coarse.World().GetComponent<ECS::TransformComponent>(entity.id)->transform.position.x,
              4.f / 64);
    ASSERT_TRUE(manager.SetPositionTolerance(1, marker, 1.f, 2));
    advance();
    EXPECT_FALSE(send(1, coarse));
    advance();
    EXPECT_TRUE(send(1, coarse)); // Upper bound on deferral.
    ASSERT_TRUE(sim.Teleport(body, {.1f, 0, 0}, Math::Quat::Identity()));
    advance();
    EXPECT_TRUE(send(1, coarse));
    ASSERT_TRUE(sim.Sleep(body));
    advance();
    EXPECT_TRUE(send(1, coarse));
    ASSERT_TRUE(coarse.World().GetComponent<ReplicatedMotion>(entity.id)->asleep);
    advance();
    EXPECT_FALSE(send(1, coarse));
    ASSERT_TRUE(sim.Impulse(body, {1, 0, 0}));
    advance();
    EXPECT_TRUE(send(1, coarse));
    ASSERT_TRUE(manager.BeginEcsReplication(1, observer));
    advance();
    EXPECT_TRUE(send(1, coarse));
    advance();
    EXPECT_TRUE(send(1, coarse)); // New session defaults to exact deltas.

    // Crossing the interest boundary must retire the replica even with a
    // large tolerance. Re-entry needs the full actor, not an old delta.
    ASSERT_TRUE(manager.SetPositionTolerance(1, marker, 10.f, 64));
    ASSERT_TRUE(sim.Teleport(body, {50, 0, 0}, Math::Quat::Identity()));
    advance();
    ASSERT_TRUE(send(1, coarse));
    EXPECT_FALSE(coarse.World().GetComponent<ReplicatedMotion>(entity.id));
    ASSERT_TRUE(sim.Teleport(body, {0, 0, 0}, Math::Quat::Identity()));
    advance();
    ASSERT_TRUE(send(1, coarse));
    EXPECT_TRUE(coarse.World().GetComponent<ReplicatedMotion>(entity.id));
}
#endif
} // namespace
} // namespace SagaEngine::ServerAuthority::Simulation
