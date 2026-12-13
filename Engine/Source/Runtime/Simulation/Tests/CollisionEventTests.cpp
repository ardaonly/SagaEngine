// SPDX-License-Identifier: MPL-2.0
#include <SagaEngine/Physics/RigidBodyWorld.h>
#include <gtest/gtest.h>

#include <stdexcept>
#include <thread>

namespace SagaEngine::Physics
{
namespace
{
RigidBodyDesc Sensor(float x = 0.f)
{
    RigidBodyDesc d;
    d.type = BodyType::Static;
    d.position.x = x;
    d.isTrigger = true;
    d.userData = 0xfedc1234u;
    return d;
}

RigidBodyDesc Ball(float x = 0.75f)
{
    RigidBodyDesc d;
    d.position.x = x;
    d.linearDamping = d.gravityScale = 0;
    d.userData = 42;
    return d;
}

TEST(CollisionEvents, SensorKeepsVelocityAndReportsGeometryUntilExit)
{
    RigidBodyWorld world;
    const auto gate = world.AddBody(Sensor());
    const auto ball = world.AddBody(Ball());
    ASSERT_TRUE(world.SetLinearVelocity(ball, {6, 0, 0}));
    world.Step();
    ASSERT_EQ(world.GetContactEvents().size(), 1u);
    const auto hit = world.GetContactEvents().front();
    EXPECT_EQ(hit.step, 1u);
    EXPECT_EQ(hit.phase, ContactPhase::Enter);
    EXPECT_EQ(hit.a.id, gate);
    EXPECT_EQ(hit.b.id, ball);
    EXPECT_TRUE(hit.a.isTrigger);
    EXPECT_FALSE(hit.b.isTrigger);
    EXPECT_EQ(hit.a.userData, 0xfedc1234u);
    EXPECT_EQ(hit.b.userData, 42u);
    EXPECT_NEAR(hit.normal.x, 1.f, 0.001f);
    EXPECT_NEAR(hit.depth, 0.25f, 0.001f);
    ASSERT_EQ(hit.pointCount, 1u);
    EXPECT_NEAR(hit.points[0].x, 0.375f, 0.001f);
    EXPECT_FLOAT_EQ(hit.estimatedNormalImpulse, 0.f);
    ASSERT_EQ(world.Advance(4 * RigidBodyWorld::FixedSeconds), 4);
    const auto events = world.GetContactEvents();
    ASSERT_EQ(events.size(), 3u);
    EXPECT_EQ(events[0].phase, ContactPhase::Stay);
    EXPECT_EQ(events[1].phase, ContactPhase::Stay);
    EXPECT_EQ(events[2].phase, ContactPhase::Exit);
    EXPECT_EQ(events[2].step, 4u);
    EXPECT_NEAR(world.GetBody(ball).value().velocity.x, 6.f, 0.001f);
    EXPECT_EQ(world.Advance(0), 0);
    EXPECT_TRUE(world.GetContactEvents().empty());
}

TEST(CollisionEvents, ACompleteSensorCrossingSurvivesOneHostFrame)
{
    RigidBodyWorld world;
    ASSERT_NE(world.AddBody(Sensor()), BodyId::kInvalid);
    auto d = Ball(-1.25f);
    d.velocity.x = 30.f;
    const auto ball = world.AddBody(d);
    ASSERT_EQ(world.Advance(7 * RigidBodyWorld::FixedSeconds), 7);
    const auto events = world.GetContactEvents();
    ASSERT_EQ(events.size(), 5u);
    EXPECT_EQ(events.front().phase, ContactPhase::Enter);
    EXPECT_EQ(events.back().phase, ContactPhase::Exit);
    for (std::size_t i = 0; i < events.size(); ++i)
    {
        EXPECT_EQ(events[i].step, i + 2);
        EXPECT_EQ(events[i].b.id, ball);
        EXPECT_TRUE(events[i].IsTrigger());
        EXPECT_FALSE(events[i].speculative);
        if (i > 0 && i + 1 < events.size()) EXPECT_EQ(events[i].phase, ContactPhase::Stay);
    }
    EXPECT_NEAR(world.GetBody(ball).value().position.x, 2.25f, 0.001f);
}

TEST(CollisionEvents, BothMasksMustMatchAndEditsInvalidateCachedPairs)
{
    RigidBodyWorld world;
    constexpr auto high = 1u << 31;
    auto d = Sensor();
    d.collisionLayer = high | 4u;
    d.collisionMask = 2u;
    const auto gate = world.AddBody(d);
    const auto ball = world.AddBody(Ball());
    world.Step();
    EXPECT_TRUE(world.GetContactEvents().empty());
    ASSERT_TRUE(world.SetCollisionFilter(ball, {2, 1}));
    world.Step();
    EXPECT_TRUE(world.GetContactEvents().empty());
    ASSERT_TRUE(world.SetCollisionFilter(ball, {2, high}));
    world.Step();
    ASSERT_EQ(world.GetContactEvents().size(), 1u);
    EXPECT_EQ(world.GetContactEvents()[0].phase, ContactPhase::Enter);
    EXPECT_EQ(world.GetContactEvents()[0].b.filter.mask, high);
    ASSERT_TRUE(world.SetCollisionFilter(gate, {4, 0}));
    world.Step();
    ASSERT_EQ(world.GetContactEvents().size(), 1u);
    EXPECT_EQ(world.GetContactEvents()[0].phase, ContactPhase::Exit);
    EXPECT_EQ(world.GetContactEvents()[0].a.filter.layer, high | 4u);
    EXPECT_EQ(world.GetBody(gate).value().filter.mask, 0u);
    ASSERT_TRUE(world.SetCollisionFilter(gate, {0, ~0u}));
    ASSERT_TRUE(world.SetCollisionFilter(ball, {}));
    world.Step();
    EXPECT_TRUE(world.GetContactEvents().empty());
}

TEST(CollisionEvents, ChangingTriggerToSolidRestartsPairAndTransfersMomentum)
{
    RigidBodyWorld world;
    const auto ball = world.AddBody(Ball());
    const auto gate = world.AddBody(Sensor());
    world.Step();
    ASSERT_TRUE(world.SetTrigger(gate, false));
    ASSERT_TRUE(world.SetLinearVelocity(ball, {-3, 0, 0}));
    world.Step();
    const auto events = world.GetContactEvents();
    ASSERT_EQ(events.size(), 2u);
    EXPECT_EQ(events[0].phase, ContactPhase::Exit);
    EXPECT_TRUE(events[0].IsTrigger());
    EXPECT_EQ(events[1].phase, ContactPhase::Enter);
    EXPECT_FALSE(events[1].IsTrigger());
    EXPECT_EQ(events[1].a.id, ball);
    EXPECT_NEAR(events[1].normal.x, -1.f, 0.001f);
    EXPECT_GT(events[1].estimatedNormalImpulse, 0.f);
    EXPECT_GT(world.GetBody(ball).value().velocity.x, 0.f);
    EXPECT_FALSE(world.GetBody(gate).value().isTrigger);
}

TEST(CollisionEvents, SleepingIsNotSeparationAndRemovedHandlesKeepTheirTags)
{
    RigidBodyWorld world({.capacity = 2});
    const auto gate = world.AddBody(Sensor());
    const auto ball = world.AddBody(Ball());
    world.Step();
    ASSERT_TRUE(world.SleepBody(ball));
    world.Step();
    ASSERT_EQ(world.GetContactEvents().size(), 1u);
    EXPECT_EQ(world.GetContactEvents()[0].phase, ContactPhase::Stay);
    EXPECT_TRUE(world.GetBody(ball).value().asleep);
    ASSERT_TRUE(world.WakeBody(ball));
    world.Step();
    ASSERT_EQ(world.GetContactEvents().size(), 1u);
    EXPECT_EQ(world.GetContactEvents()[0].phase, ContactPhase::Stay);
    ASSERT_TRUE(world.RemoveBody(gate));
    EXPECT_FALSE(world.SetTrigger(gate, true));
    EXPECT_FALSE(world.SetCollisionFilter(gate, {}));
    const auto replacement = world.AddBody(Sensor());
    world.Step();
    const auto events = world.GetContactEvents();
    ASSERT_EQ(events.size(), 2u);
    EXPECT_EQ(events[0].phase, ContactPhase::Exit);
    EXPECT_EQ(events[0].a.id, gate);
    EXPECT_EQ(events[0].a.userData, 0xfedc1234u);
    EXPECT_EQ(events[1].phase, ContactPhase::Enter);
    EXPECT_EQ(events[1].b.id, replacement);
}

TEST(CollisionEvents, ListenerCanRemoveBodiesAndDetachBetweenFixedTicks)
{
    RigidBodyWorld world({.workers = 2});
    const auto caller = std::this_thread::get_id();
    ASSERT_NE(world.AddBody(Sensor()), BodyId::kInvalid);
    const auto ball = world.AddBody(Ball());
    int calls = 0;
    ASSERT_TRUE(world.SetContactListener([&](const CollisionEvent& event) {
        EXPECT_EQ(std::this_thread::get_id(), caller);
        EXPECT_EQ(event.phase, ContactPhase::Enter);
        EXPECT_THROW(world.Step(), std::logic_error);
        EXPECT_TRUE(world.RemoveBody(ball));
        EXPECT_TRUE(world.SetContactListener({}));
        ++calls;
    }));
    ASSERT_EQ(world.Advance(3 * RigidBodyWorld::FixedSeconds), 3);
    EXPECT_EQ(calls, 1);
    ASSERT_EQ(world.GetContactEvents().size(), 2u);
    EXPECT_EQ(world.GetContactEvents()[1].phase, ContactPhase::Exit);
    EXPECT_EQ(world.GetContactEvents()[1].step, 2u);
}

TEST(CollisionEvents, WorkerResultsAreSortedAndUniquePerTick)
{
    RigidBodyWorld world({.workers = 2});
    constexpr int count = 128;
    for (int i = 0; i < count; ++i)
    {
        ASSERT_NE(world.AddBody(Sensor(4.f * i)), BodyId::kInvalid);
        ASSERT_NE(world.AddBody(Ball(4.f * i + 0.75f)), BodyId::kInvalid);
    }
    world.OptimizeBroadPhase();
    ASSERT_EQ(world.Advance(3 * RigidBodyWorld::FixedSeconds), 3);
    const auto events = world.GetContactEvents();
    ASSERT_EQ(events.size(), 3u * count);
    for (std::size_t i = 0; i < events.size(); ++i)
    {
        EXPECT_EQ(events[i].step, 1 + i / count);
        EXPECT_EQ(events[i].phase, i < count ? ContactPhase::Enter : ContactPhase::Stay);
        if (i % count) EXPECT_LT(events[i - 1].a.id, events[i].a.id);
    }
}

TEST(CollisionEvents, DisablingCollectionPreservesPhysicalFiltering)
{
    RigidBodyWorld world({.collectContactEvents = false});
    EXPECT_FALSE(world.SetContactListener([](const CollisionEvent&) {}));
    auto wall = Sensor();
    wall.isTrigger = false;
    wall.collisionMask = 0;
    const auto gate = world.AddBody(wall);
    const auto ball = world.AddBody(Ball());
    ASSERT_TRUE(world.SetLinearVelocity(ball, {-3, 0, 0}));
    world.Step();
    EXPECT_FLOAT_EQ(world.GetBody(ball).value().velocity.x, -3.f);
    ASSERT_TRUE(world.SetCollisionFilter(gate, {}));
    world.Step();
    EXPECT_GT(world.GetBody(ball).value().velocity.x, 0.f);
    EXPECT_TRUE(world.GetContactEvents().empty());
}

TEST(CollisionEvents, KinematicSensorDetectsStaticAndTeleportEndsContact)
{
    RigidBodyWorld world;
    auto gate = Sensor();
    gate.type = BodyType::Kinematic;
    const auto id = world.AddBody(gate);
    auto wall = Ball();
    wall.type = BodyType::Static;
    ASSERT_NE(world.AddBody(wall), BodyId::kInvalid);
    world.Step();
    ASSERT_EQ(world.GetContactEvents().size(), 1u);
    EXPECT_TRUE(world.GetContactEvents()[0].IsTrigger());
    ASSERT_TRUE(world.SetTransform(id, {4, 0, 0}, Math::Quat::Identity()));
    world.Step();
    ASSERT_EQ(world.GetContactEvents().size(), 1u);
    EXPECT_EQ(world.GetContactEvents()[0].phase, ContactPhase::Exit);
}

TEST(CollisionEvents, NearbySurfacesOnlyReportApproachingImpacts)
{
    RigidBodyWorld world;
    auto wall = Sensor();
    wall.isTrigger = false;
    wall.restitution = 1;
    ASSERT_NE(world.AddBody(wall), BodyId::kInvalid);
    const auto ball = world.AddBody(Ball(1.01f));
    world.Step();
    EXPECT_TRUE(world.GetContactEvents().empty());
    ASSERT_TRUE(world.SetLinearVelocity(ball, {-6, 0, 0}));
    world.Step();
    EXPECT_GT(world.GetBody(ball).value().velocity.x, 0.f);
    ASSERT_EQ(world.GetContactEvents().size(), 1u);
    EXPECT_EQ(world.GetContactEvents().front().phase, ContactPhase::Enter);
    EXPECT_TRUE(world.GetContactEvents().front().speculative);
    EXPECT_FLOAT_EQ(world.GetContactEvents().front().depth, 0.f);
    world.Step();
    ASSERT_EQ(world.GetContactEvents().size(), 1u);
    EXPECT_EQ(world.GetContactEvents().front().phase, ContactPhase::Exit);
}

TEST(CollisionEvents, ContinuousCollisionRespectsMasksAtHighSpeed)
{
    for (bool enabled : {false, true})
    {
        RigidBodyWorld world;
        auto wall = Sensor();
        wall.shape = CollisionShape::Box(0.05f, 2, 2);
        wall.isTrigger = false;
        wall.collisionMask = enabled ? 1u : 0u;
        ASSERT_NE(world.AddBody(wall), BodyId::kInvalid);
        auto d = Ball(-2.f);
        d.continuous = true;
        d.velocity.x = 240.f;
        const auto ball = world.AddBody(d);
        world.Step();
        EXPECT_EQ(world.GetBody(ball).value().position.x < 0.f, enabled);
        EXPECT_EQ(world.GetContactEvents().size(), enabled ? 1u : 0u);
    }
}

TEST(CollisionEvents, RemovingFilterWakesSleepingBallAndEndsPair)
{
    RigidBodyWorld world;
    const auto gate = world.AddBody(Sensor());
    const auto ball = world.AddBody(Ball());
    world.Step();
    ASSERT_TRUE(world.SleepBody(ball));
    ASSERT_TRUE(world.SetCollisionFilter(gate, {1, 0}));
    world.Step();
    EXPECT_FALSE(world.GetBody(ball).value().asleep);
    ASSERT_EQ(world.GetContactEvents().size(), 1u);
    EXPECT_EQ(world.GetContactEvents().front().phase, ContactPhase::Exit);
    world.Step();
    EXPECT_TRUE(world.GetContactEvents().empty());
}
} // namespace
} // namespace SagaEngine::Physics
