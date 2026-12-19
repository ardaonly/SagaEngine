// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/ServerAuthority/Simulation/PhysicsAuthority.h"
#include "SagaEngine/ECS/Components/TransformComponent.h"

#include <gtest/gtest.h>
#include <limits>

namespace SagaEngine::ServerAuthority::Simulation
{
namespace
{
using namespace Physics;

struct RadialImpulseTest : testing::Test
{
    static void SetUpTestSuite() { RegisterPhysicsReplication(); }

    ECS::WorldState world;
    PhysicsAuthority sim{world, {.capacity = 16, .gravity = 0, .tickRateHz = 64}};

    PhysicsBinding Spawn(Math::Vec3 p, RigidBodyDesc desc = {}, ClientId owner = 0)
    {
        const auto entity = world.CreateEntity();
        world.AddComponent<ECS::TransformComponent>(entity).transform.position = p;
        desc.linearDamping = 0;
        return sim.Attach(entity, desc, owner).value();
    }
};

TEST_F(RadialImpulseTest, SurfaceFalloffRespectsInnerRadiusMassAndSleep)
{
    const auto nearBody = Spawn({1.5f, 0, 0});
    RigidBodyDesc heavy;
    heavy.mass = 2.f;
    const auto farBody = Spawn({-3.5f, 0, 0}, heavy);
    const auto outside = Spawn({0, 6, 0});
    ASSERT_TRUE(sim.Sleep(farBody));
    const auto hits = sim.ApplyRadialImpulse({.radius = 5, .peak = 8, .innerRadius = 1});
    ASSERT_TRUE(hits);
    ASSERT_EQ(hits->size(), 2u);
    EXPECT_NEAR(sim.State(nearBody)->velocity.x, 8.f, .001f);
    EXPECT_NEAR(sim.State(farBody)->velocity.x, -2.f, .001f);
    EXPECT_FALSE(sim.State(farBody)->asleep);
    EXPECT_FLOAT_EQ(sim.State(outside)->velocity.y, 0.f);
}

TEST_F(RadialImpulseTest, CoverHasAnIndependentMaskAndStopsAtTheFirstSurface)
{
    const auto target = Spawn({4, 0, 0});
    RigidBodyDesc wall;
    wall.type = BodyType::Static;
    wall.collisionLayer = 2;
    wall.shape = CollisionShape::Box(.2f, 1, 1);
    Spawn({2, 0, 0}, wall);
    RadialImpulse blast{.radius = 5, .peak = 10, .targetMask = 1, .coverMask = 2};
    const auto blocked = sim.ApplyRadialImpulse(blast);
    ASSERT_TRUE(blocked);
    ASSERT_EQ(blocked->size(), 1u);
    const auto& hit = blocked->front();
    EXPECT_EQ(hit.target, target);
    ASSERT_TRUE(hit.obstruction);
    EXPECT_NEAR(hit.obstruction->x, 1.8f, .001f);
    EXPECT_NEAR(hit.point.x, 3.5f, .001f);
    EXPECT_EQ(hit.impulse, Math::Vec3{});
    EXPECT_FLOAT_EQ(sim.State(target)->velocity.x, 0.f);
    blast.coverMask = 0;
    const auto clear = sim.ApplyRadialImpulse(blast);
    ASSERT_TRUE(clear);
    ASSERT_EQ(clear->size(), 1u);
    EXPECT_FALSE(clear->front().obstruction);
    EXPECT_NEAR(sim.State(target)->velocity.x, 3.f, .001f);
}

TEST_F(RadialImpulseTest, SensorsOwnersAndExcludedLayersDoNotReceiveImpulses)
{
    RigidBodyDesc sensor;
    sensor.isTrigger = true;
    const auto trigger = Spawn({1.5f, 0, 0}, sensor);
    const auto target = Spawn({3, 0, 0});
    const auto actor = Spawn({-2, 0, 0}, {}, 7);
    RigidBodyDesc other;
    other.collisionLayer = 2;
    const auto ignored = Spawn({0, 2, 0}, other);
    const auto hits = sim.ApplyRadialImpulse({.radius = 5, .peak = 4, .targetMask = 1});
    ASSERT_TRUE(hits);
    ASSERT_EQ(hits->size(), 1u);
    EXPECT_EQ(hits->front().target, target);
    EXPECT_GT(sim.State(target)->velocity.x, 0.f);
    for (const auto binding : {trigger, actor, ignored})
        EXPECT_EQ(sim.State(binding)->velocity, Math::Vec3{});
}

TEST_F(RadialImpulseTest, OffCentreImpulsePublishesSpinOnTheNextStep)
{
    RigidBodyDesc box;
    box.shape = CollisionShape::Box(.5f, .5f, .5f);
    const auto target = Spawn({2, .25f, 0}, box);
    ASSERT_TRUE(sim.SetReplicated(target, true));
    const auto hits = sim.ApplyRadialImpulse({.radius = 3, .peak = 4});
    ASSERT_TRUE(hits);
    ASSERT_EQ(hits->size(), 1u);
    EXPECT_NEAR(hits->front().point.x, 1.5f, .002f);
    EXPECT_NEAR(hits->front().point.y, 0.f, .002f);
    EXPECT_GT(sim.State(target)->angularVelocity.z, 0.f);
    EXPECT_FLOAT_EQ(world.GetComponent<ReplicatedMotion>(target.entity)->linear.x, 0.f);
    ASSERT_EQ(sim.Step(1, 1. / 64), PhysicsTickResult::Advanced);
    const auto* published = world.GetComponent<ReplicatedMotion>(target.entity);
    ASSERT_NE(published, nullptr);
    EXPECT_NEAR(published->linear.x, 2.f, .002f);
    EXPECT_GT(published->angular.z, 0.f);
}

TEST_F(RadialImpulseTest, OffsetColliderCanBeInRangeWhileItsRootIsOutside)
{
    RigidBodyDesc prop;
    prop.shape = CollisionShape::Sphere(.5f);
    prop.shape.offset = {-1, 0, 0};
    const auto target = Spawn({4, 0, 0}, prop);
    const auto hits = sim.ApplyRadialImpulse({.radius = 3, .peak = 6});
    ASSERT_TRUE(hits);
    ASSERT_EQ(hits->size(), 1u);
    EXPECT_EQ(hits->front().target, target);
    EXPECT_NEAR(hits->front().point.x, 2.5f, .001f);
    EXPECT_NEAR(sim.State(target)->velocity.x, 1.f, .001f);
}

TEST_F(RadialImpulseTest, EmbeddedSourceAppliesFullStrengthAtTheOrigin)
{
    const auto target = Spawn({.25f, 0, 0});
    const auto hits = sim.ApplyRadialImpulse({.radius = 2, .peak = 4});
    ASSERT_TRUE(hits);
    ASSERT_EQ(hits->size(), 1u);
    EXPECT_EQ(hits->front().point, Math::Vec3{});
    EXPECT_NEAR(sim.State(target)->velocity.x, 4.f, .001f);
}

TEST_F(RadialImpulseTest, InvalidSettingsCannotMutateAndAnEmptyQueryIsValid)
{
    const auto target = Spawn({2, 0, 0});
    constexpr auto nan = std::numeric_limits<float>::quiet_NaN();
    EXPECT_FALSE(sim.ApplyRadialImpulse({.origin = {nan, 0, 0}, .radius = 4, .peak = 3}));
    EXPECT_FALSE(sim.ApplyRadialImpulse({.radius = -1, .peak = 3}));
    EXPECT_FALSE(sim.ApplyRadialImpulse({.radius = 4, .peak = nan}));
    EXPECT_FALSE(sim.ApplyRadialImpulse({.radius = 4, .peak = 3, .innerRadius = 4}));
    EXPECT_FALSE(sim.ApplyRadialImpulse({.radius = 4, .peak = 3, .targetMask = 0}));
    EXPECT_EQ(sim.State(target)->velocity, Math::Vec3{});
    ASSERT_TRUE(sim.Detach(target));
    const auto empty = sim.ApplyRadialImpulse({.radius = 4, .peak = 3});
    ASSERT_TRUE(empty);
    EXPECT_TRUE(empty->empty());
}
} // namespace
} // namespace SagaEngine::ServerAuthority::Simulation
