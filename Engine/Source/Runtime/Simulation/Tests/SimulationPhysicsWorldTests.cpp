// SPDX-License-Identifier: MPL-2.0
/// @file SimulationPhysicsWorldTests.cpp
/// @brief Simulation tests for the physics world's contacts and queries.

#include "SagaEngine/ECS/ComponentRegistry.h"
#include "SagaEngine/Physics/PhysicsWorld.h"
#include "SagaEngine/Simulation/WorldState.h"
#include "SagaEngine/Simulation/SimulationTick.h"
#include "SagaEngine/Simulation/Deterministic.h"
#include "SagaEngine/Simulation/Authority.h"
#include "SagaEngine/Simulation/WorldPartitionSystem.h"

#include <gtest/gtest.h>
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <limits>
#include <span>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

TEST(PhysicsWorldContacts, SphereSeparatesFromStaticShapeInEitherBodyOrder)
{
    using namespace SagaEngine::Physics;
    for (const auto shape : {CollisionShape::Box(1.0f, 1.0f, 1.0f),
                             CollisionShape::Capsule(1.0f, 1.0f)})
    {
        for (const float x : {0.8f, 1.3f})
        {
            for (const bool sphereFirst : {false, true})
            {
                PhysicsWorld world({.gravity = 0.0f});
                RigidBodyDesc obstacle;
                obstacle.type = BodyType::Static;
                obstacle.shape = shape;
                RigidBodyDesc sphere;
                sphere.shape = CollisionShape::Sphere(0.5f);
                sphere.position.x = x;

                if (!sphereFirst) (void)world.AddBody(obstacle);
                const auto id = world.AddBody(sphere);
                if (sphereFirst) (void)world.AddBody(obstacle);

                world.Step(1.0f / 60.0f);
                ASSERT_EQ(world.GetContacts().size(), 1u);
                EXPECT_FLOAT_EQ(world.GetContacts().front().normal.x, sphereFirst ? -1.0f : 1.0f);
                ASSERT_NE(world.GetBody(id), nullptr);
                EXPECT_GT(world.GetBody(id)->position.x, x);
            }
        }
    }
}

TEST(PhysicsWorldContacts, CapsuleLandsOnBoxAndTriggersDoNotPush)
{
    using namespace SagaEngine::Physics;
    for (const bool trigger : {false, true})
    {
        for (const bool floorFirst : {false, true})
        {
            PhysicsWorld world;
            RigidBodyDesc floor;
            floor.type = BodyType::Static;
            floor.shape = CollisionShape::Box(3.0f, 0.5f, 3.0f);
            floor.isTrigger = trigger;
            RigidBodyDesc player;
            player.shape = CollisionShape::Capsule(0.4f, 0.6f);
            player.position.y = 2.5f;
            player.restitution = 0.0f;
            if (floorFirst) (void)world.AddBody(floor);
            const auto id = world.AddBody(player);
            if (!floorFirst) (void)world.AddBody(floor);
            bool touched = false;
            for (int tick = 0; tick < 120; ++tick)
            {
                world.Step(1.0f / 60.0f);
                touched |= world.ContactCount() != 0;
            }
            EXPECT_TRUE(touched);
            if (trigger)
                EXPECT_LT(world.GetBody(id)->position.y, -1.0f);
            else
                EXPECT_NEAR(world.GetBody(id)->position.y, 1.5f, 0.03f);
        }
    }
}

TEST(PhysicsWorldContacts, CapsuleEndsAndSidesUseSegmentDistance)
{
    using namespace SagaEngine::Physics;
    for (const auto obstacle : {CollisionShape::Capsule(0.5f, 1.0f),
                                CollisionShape::Box(0.5f, 1.5f, 0.5f)})
    {
        PhysicsWorld world({.gravity = 0.0f});
        RigidBodyDesc first;
        first.type = BodyType::Static;
        first.shape = obstacle;
        (void)world.AddBody(first);
        RigidBodyDesc second;
        second.shape = CollisionShape::Capsule(0.5f, 1.0f);
        second.isTrigger = true;
        const auto id = world.AddBody(second);
        auto* body = world.GetBody(id);
        body->position = {0.8f, 0.0f, 0.0f};
        world.Step(0.01f);
        ASSERT_EQ(world.ContactCount(), 1u);
        EXPECT_FLOAT_EQ(world.GetContacts().front().normal.x, 1.0f);
        EXPECT_NEAR(world.GetContacts().front().depth, 0.2f, 1e-5f);
        body->position = {0.0f, 2.8f, 0.0f};
        world.Step(0.01f);
        ASSERT_EQ(world.ContactCount(), 1u);
        EXPECT_FLOAT_EQ(world.GetContacts().front().normal.y, 1.0f);
        EXPECT_NEAR(world.GetContacts().front().depth, 0.2f, 1e-5f);
        body->position = {0.99f, 2.99f, 0.0f};
        world.Step(0.01f);
        EXPECT_EQ(world.ContactCount(), 0u);
    }
}

TEST(PhysicsWorldContacts, ReusedSlotsRejectStaleHandlesAndPreservePairOrder)
{
    using namespace SagaEngine::Physics;
    PhysicsWorld world({.gravity = 0.0f});
    RigidBodyDesc desc;
    desc.isTrigger = true;
    const auto removed = world.AddBody(desc);
    const auto second = world.AddBody(desc);
    const auto third = world.AddBody(desc);
    // Remove in ascending order to exercise deterministic reuse of multiple slots.
    world.RemoveBody(removed);
    world.RemoveBody(third);
    const auto first = world.AddBody(desc);
    const auto last = world.AddBody(desc);
    world.RemoveBody(removed);
    EXPECT_EQ(world.GetBody(removed), nullptr);
    EXPECT_EQ(world.BodyCount(), 3u);
    world.Step(0.01f);
    const auto& contacts = world.GetContacts();
    ASSERT_EQ(contacts.size(), 3u);
    EXPECT_EQ(contacts[0].bodyA, first);
    EXPECT_EQ(contacts[0].bodyB, second);
    EXPECT_EQ(contacts[1].bodyA, first);
    EXPECT_EQ(contacts[1].bodyB, last);
    EXPECT_EQ(contacts[2].bodyA, second);
    EXPECT_EQ(contacts[2].bodyB, last);
}

TEST(PhysicsWorldQueries, BoxUsesEntryAndSphereUsesForwardBoundary)
{
    using namespace SagaEngine::Physics;
    PhysicsWorld world;
    RigidBodyDesc box;
    box.type = BodyType::Static;
    box.shape = CollisionShape::Box(1,1,1);
    const auto boxId = world.AddBody(box);
    const auto fromOutside = world.Raycast({-3,1,0}, {2,0,0}, 10);
    EXPECT_EQ(fromOutside.body, boxId);
    EXPECT_EQ(fromOutside.distance, 2);
    EXPECT_EQ(fromOutside.normal, SagaEngine::Math::Vec3::Left());
    EXPECT_EQ(world.Raycast({}, {1,0,0}, 10).distance, 0);
    EXPECT_EQ(world.Raycast({-3,2,0}, {1,0,0}, 10).body, BodyId::kInvalid);
    RigidBodyDesc sphere;
    sphere.type = BodyType::Static;
    sphere.position = {10,0,0};
    sphere.shape = CollisionShape::Sphere(2);
    const auto sphereId = world.AddBody(sphere);
    const auto fromCentre = world.Raycast(sphere.position, {0,1,0}, 10);
    EXPECT_EQ(fromCentre.body, sphereId);
    EXPECT_EQ(fromCentre.distance, 2);
}

TEST(PhysicsWorldQueries, RejectsInvalidDirectionsAndNormalizesLargeRays)
{
    using namespace SagaEngine::Physics;
    PhysicsWorld world;
    RigidBodyDesc sphere;
    sphere.type = BodyType::Static;
    sphere.shape = CollisionShape::Sphere(2);
    const auto id = world.AddBody(sphere);
    for (const float x : {0.f, 1e-9f, std::numeric_limits<float>::infinity(),
                          std::numeric_limits<float>::quiet_NaN()})
        EXPECT_FALSE(world.Raycast({}, {x, 0, 0}, 10).Hit());
    EXPECT_FALSE(world.Raycast({std::numeric_limits<float>::infinity(), 0, 0}, {1, 0, 0}).Hit());
    const auto hit = world.Raycast({-5, 0, 0}, {1e30f, 0, 0}, 10);
    EXPECT_EQ(hit.body, id);
    EXPECT_FLOAT_EQ(hit.distance, 3.f);
}

TEST(PhysicsWorldContacts, FrictionReducesTangentialSpeed)
{
    using namespace SagaEngine::Physics;
    PhysicsWorld world({.gravity = 0.f});
    RigidBodyDesc floor;
    floor.type = BodyType::Static;
    floor.shape = CollisionShape::Box(5, 0.5f, 5);
    floor.friction = 0.5f;
    (void)world.AddBody(floor);
    RigidBodyDesc ball;
    ball.shape = CollisionShape::Sphere(0.5f);
    ball.position.y = 0.99f;
    ball.velocity = {3, -2, 4};
    ball.linearDamping = ball.restitution = 0.f;
    ball.friction = 0.5f;
    const auto id = world.AddBody(ball);
    world.Step(1.f / 60.f);
    ASSERT_NE(world.GetBody(id), nullptr);
    const auto v = world.GetBody(id)->velocity;
    // Normal impulse cancels 2 m/s and friction removes 1 m/s along (3, 0, 4).
    EXPECT_NEAR(v.x, 2.4f, 1e-5f);
    EXPECT_NEAR(v.y, 0.f, 1e-5f);
    EXPECT_NEAR(v.z, 3.2f, 1e-5f);
}

TEST(PhysicsWorldQueries, CapsuleDoesNotBlockRaysBesideTheBody)
{
    using namespace SagaEngine::Physics;
    PhysicsWorld world;
    RigidBodyDesc body;
    body.type = BodyType::Static;
    body.shape = CollisionShape::Capsule(0.4f, 0.6f);
    (void)world.AddBody(body);
    const SagaEngine::Math::Vec3 origin{0.8f, 0, 3}, direction{0, 0, -1};
    EXPECT_FALSE(world.Raycast(origin, direction).Hit());

    body.position = {0.8f, 0, -2};
    body.shape = CollisionShape::Sphere(0.5f);
    const auto behind = world.AddBody(body);
    const auto hit = world.Raycast(origin, direction);
    EXPECT_EQ(hit.body, behind);
    EXPECT_FLOAT_EQ(hit.distance, 4.5f);
}

TEST(PhysicsWorldQueries, CapsuleSideUsesOffsetAndWorldDistance)
{
    using namespace SagaEngine::Physics;
    using SagaEngine::Math::Vec3;
    PhysicsWorld world;
    RigidBodyDesc body;
    body.type = BodyType::Static;
    body.position = {3, -1, 4};
    body.shape = CollisionShape::Capsule(0.5f, 1);
    body.shape.offset = {-1, 2, -1};
    const auto id = world.AddBody(body);
    const Vec3 origin{2, 1.75f, 6}, direction{0, 0, -7};
    EXPECT_FALSE(world.Raycast(origin, direction, 2.49f).Hit());
    EXPECT_FALSE(world.Raycast(origin, direction, 2.5f).Hit());
    const auto side = world.Raycast(origin, direction, 3);
    ASSERT_EQ(side.body, id);
    EXPECT_FLOAT_EQ(side.distance, 2.5f);
    EXPECT_EQ(side.point, Vec3(2, 1.75f, 3.5f));
    EXPECT_EQ(side.normal, Vec3::Back());
    const auto inside = world.Raycast({2, 1, 3}, Vec3::Right());
    ASSERT_EQ(inside.body, id);
    EXPECT_FLOAT_EQ(inside.distance, 0.5f);
    EXPECT_EQ(inside.normal, Vec3::Right());
}

TEST(PhysicsWorldQueries, CapsuleCapHasOutwardNormal)
{
    using namespace SagaEngine::Physics;
    using SagaEngine::Math::Vec3;
    PhysicsWorld world;
    RigidBodyDesc body;
    body.type = BodyType::Static;
    body.shape = CollisionShape::Capsule(0.5f, 1);
    const auto id = world.AddBody(body);
    const auto hit = world.Raycast({0.3f, 3, 0}, Vec3::Down());
    ASSERT_EQ(hit.body, id);
    EXPECT_NEAR(hit.distance, 1.6f, 1e-6f);
    EXPECT_LT(hit.normal.DistanceTo({0.6f, 0.8f, 0}), 1e-6f);
}

TEST(PhysicsWorldQueries, DistantSphereRejectsNearMisses)
{
    using namespace SagaEngine::Physics;
    PhysicsWorld world;
    RigidBodyDesc body;
    body.type = BodyType::Static;
    body.shape = CollisionShape::Sphere(1);
    (void)world.AddBody(body);
    EXPECT_FALSE(world.Raycast({1.1f, 0, 10000}, {0, 0, -1}, 20000).Hit());
}
