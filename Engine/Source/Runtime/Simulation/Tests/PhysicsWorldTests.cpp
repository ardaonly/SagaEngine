// SPDX-License-Identifier: MPL-2.0
/// @file PhysicsWorldTests.cpp
/// @brief Rotating boxes, stacking, friction, sleeping, queries and broadphase scale.

#include "SagaEngine/Physics/PhysicsWorld.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <vector>

namespace
{

using namespace SagaEngine::Physics;
using SagaEngine::Math::Quat;
using SagaEngine::Math::Vec3;

constexpr float kDt = 1.0f / 60.0f;

BodyId AddGround(PhysicsWorld& world, float friction = 0.6f, float halfWidth = 50.0f)
{
    RigidBodyDesc ground;
    ground.type = BodyType::Static;
    ground.shape = CollisionShape::Box(halfWidth, 0.5f, halfWidth);
    ground.position = {0.0f, -0.5f, 0.0f};
    ground.friction = friction;
    return world.AddBody(ground);
}

RigidBodyDesc Crate(const Vec3& position, float half = 0.5f)
{
    RigidBodyDesc desc;
    desc.shape = CollisionShape::Box(half, half, half);
    desc.position = position;
    desc.restitution = 0.0f;
    desc.friction = 0.6f;
    return desc;
}

void StepFor(PhysicsWorld& world, int steps)
{
    for (int i = 0; i < steps; ++i)
        world.Step(kDt);
}

/// How far the body's local up axis leans away from world up, in radians.
float Tilt(const RigidBody& body)
{
    const Vec3 up = body.rotation.Rotate({0.0f, 1.0f, 0.0f});
    return std::acos(std::clamp(up.y, -1.0f, 1.0f));
}

} // namespace

TEST(PhysicsWorldDynamics, CrateComesToRestOnGroundWithoutSinking)
{
    PhysicsWorld world;
    AddGround(world);
    const BodyId crate = world.AddBody(Crate({0.0f, 3.0f, 0.0f}));
    StepFor(world, 240);

    const RigidBody* body = world.GetBody(crate);
    ASSERT_NE(body, nullptr);
    EXPECT_NEAR(body->position.y, 0.5f, 0.03f);
    EXPECT_LT(Tilt(*body), 0.01f);
    EXPECT_LT(body->velocity.Length(), 0.05f);
}

TEST(PhysicsWorldDynamics, TiltedCrateFallsFlatOntoAFace)
{
    PhysicsWorld world;
    AddGround(world);
    RigidBodyDesc desc = Crate({0.0f, 2.0f, 0.0f});
    desc.rotation = Quat::FromAxisAngle({0.0f, 0.0f, 1.0f}, 0.6f);
    const BodyId crate = world.AddBody(desc);
    StepFor(world, 360);

    const RigidBody* body = world.GetBody(crate);
    ASSERT_NE(body, nullptr);
    // It rolled onto a face: some local axis points straight up again.
    float bestUp = 0.0f;
    for (const Vec3 axis : {Vec3{1, 0, 0}, Vec3{0, 1, 0}, Vec3{0, 0, 1}})
        bestUp = std::max(bestUp, std::fabs(body->rotation.Rotate(axis).y));
    EXPECT_GT(bestUp, 0.999f);
    EXPECT_NEAR(body->position.y, 0.5f, 0.03f);
}

TEST(PhysicsWorldDynamics, StackOfFiveCratesStaysStanding)
{
    PhysicsWorld world;
    AddGround(world);
    std::vector<BodyId> crates;
    for (int i = 0; i < 5; ++i)
        crates.push_back(world.AddBody(Crate({0.0f, 0.5f + 1.0f * static_cast<float>(i) + 0.02f * i, 0.0f})));
    StepFor(world, 600);

    for (int i = 0; i < 5; ++i)
    {
        const RigidBody* body = world.GetBody(crates[static_cast<std::size_t>(i)]);
        ASSERT_NE(body, nullptr);
        EXPECT_NEAR(body->position.x, 0.0f, 0.05f) << "crate " << i;
        EXPECT_NEAR(body->position.z, 0.0f, 0.05f) << "crate " << i;
        EXPECT_NEAR(body->position.y, 0.5f + static_cast<float>(i), 0.08f) << "crate " << i;
        EXPECT_LT(Tilt(*body), 0.05f) << "crate " << i;
    }
}

TEST(PhysicsWorldDynamics, FrictionDecidesWhetherACrateSlidesDownASlope)
{
    for (const float friction : {0.05f, 1.0f})
    {
        PhysicsWorld world;
        RigidBodyDesc slope;
        slope.type = BodyType::Static;
        slope.shape = CollisionShape::Box(10.0f, 0.5f, 10.0f);
        slope.rotation = Quat::FromAxisAngle({0.0f, 0.0f, 1.0f}, 0.35f);  // ~20 degrees.
        slope.friction = friction;
        (void)world.AddBody(slope);

        RigidBodyDesc desc = Crate({0.0f, 0.0f, 0.0f});
        desc.friction = friction;
        desc.rotation = slope.rotation;
        desc.position = slope.rotation.Rotate({0.0f, 1.0f, 0.0f});
        const BodyId crate = world.AddBody(desc);
        const Vec3 start = desc.position;
        StepFor(world, 120);

        const float moved = (world.GetBody(crate)->position - start).Length();
        if (friction < 0.1f)
            EXPECT_GT(moved, 1.0f) << "slippery crate should slide";
        else
            EXPECT_LT(moved, 0.05f) << "rough crate should hold";
    }
}

TEST(PhysicsWorldDynamics, OffCentreImpulseSpinsTheBody)
{
    PhysicsWorld world({.gravity = 0.0f});
    const BodyId crate = world.AddBody(Crate({0.0f, 0.0f, 0.0f}));
    world.ApplyImpulseAtPoint(crate, {0.0f, 0.0f, 1.0f}, {0.5f, 0.0f, 0.0f});
    const RigidBody* body = world.GetBody(crate);
    EXPECT_GT(std::fabs(body->angularVelocity.y), 1.0f);
    EXPECT_NEAR(body->velocity.z, 1.0f, 1e-4f);
    StepFor(world, 30);
    EXPECT_GT(Tilt(*body) + std::fabs(body->rotation.y), 0.1f);
}

TEST(PhysicsWorldDynamics, FixedRotationBodyNeverTurns)
{
    PhysicsWorld world({.gravity = 0.0f});
    RigidBodyDesc desc = Crate({0.0f, 0.0f, 0.0f});
    desc.fixedRotation = true;
    const BodyId crate = world.AddBody(desc);
    world.ApplyImpulseAtPoint(crate, {0.0f, 0.0f, 1.0f}, {0.5f, 0.0f, 0.0f});
    world.ApplyTorque(crate, {0.0f, 50.0f, 0.0f});
    StepFor(world, 30);
    const RigidBody* body = world.GetBody(crate);
    EXPECT_FLOAT_EQ(body->rotation.w, 1.0f);
    EXPECT_GT(body->position.z, 0.3f);
}

TEST(PhysicsWorldDynamics, NearlyParallelCapsulesMeetOnlyAtTheirMiddle)
{
    PhysicsWorld world({.gravity = 0.f});
    RigidBodyDesc capsule;
    capsule.shape = CollisionShape::Capsule(0.02f, 10.f);
    capsule.type = BodyType::Static;
    (void)world.AddBody(capsule);
    capsule.type = BodyType::Dynamic;
    capsule.position = {0, 0, 0.03f};
    capsule.rotation = Quat::FromAxisAngle(Vec3::Back(), 0.008f);
    (void)world.AddBody(capsule);
    world.Step(kDt);
    EXPECT_EQ(world.ContactCount(), 1u);
}

TEST(PhysicsWorldDynamics, CapsuleGrazesBoxEdgeBetweenSamples)
{
    // At the closest approach the spine is 0.2 from the edge (2, 0.5, z).
    // Both caps and the projection of the box centre are outside the radius.
    for (const float radius : {0.19f, 0.25f})
    {
        PhysicsWorld world({.gravity = 0.f});
        RigidBodyDesc box;
        box.type = BodyType::Static;
        box.shape = CollisionShape::Box(2.f, 0.5f, 1.f);
        (void)world.AddBody(box);
        RigidBodyDesc capsule;
        capsule.shape = CollisionShape::Capsule(radius, 2.5f);
        capsule.position = {2.12f, 0.66f, 0.f};
        capsule.rotation = Quat::FromToRotation(Vec3::Up(), {-0.8f, 0.6f, 0.f});
        (void)world.AddBody(capsule);
        world.Step(kDt);
        EXPECT_EQ(world.ContactCount(), radius > 0.2f ? 1u : 0u);
    }
}

TEST(PhysicsWorldDynamics, CapsuleRestsOnRotatedCrate)
{
    PhysicsWorld world;
    AddGround(world);
    RigidBodyDesc block = Crate({0.0f, 0.5f, 0.0f});
    block.type = BodyType::Static;
    block.rotation = Quat::FromAxisAngle({0.0f, 1.0f, 0.0f}, 0.7f);
    (void)world.AddBody(block);

    RigidBodyDesc player;
    player.shape = CollisionShape::Capsule(0.3f, 0.5f);
    player.position = {0.0f, 3.0f, 0.0f};
    player.restitution = 0.0f;
    player.fixedRotation = true;
    const BodyId id = world.AddBody(player);
    StepFor(world, 240);
    EXPECT_NEAR(world.GetBody(id)->position.y, 1.0f + 0.8f, 0.04f);
}

TEST(PhysicsWorldSleeping, RestingBodiesSleepAndWakeOnImpulse)
{
    PhysicsWorld world;
    AddGround(world);
    const BodyId a = world.AddBody(Crate({0.0f, 0.5f, 0.0f}));
    const BodyId b = world.AddBody(Crate({0.0f, 1.5f, 0.0f}));
    StepFor(world, 180);
    EXPECT_TRUE(world.GetBody(a)->asleep);
    EXPECT_TRUE(world.GetBody(b)->asleep);
    EXPECT_EQ(world.SleepingBodyCount(), 2u);
    EXPECT_EQ(world.ContactCount(), 0u) << "sleepers cost nothing";

    world.ApplyImpulse(b, {3.0f, 0.0f, 0.0f});
    EXPECT_FALSE(world.GetBody(b)->asleep);
    StepFor(world, 5);
    EXPECT_GT(world.GetBody(b)->position.x, 0.05f);
}

TEST(PhysicsWorldSleeping, RemovingTheSupportWakesTheBodyOnTop)
{
    PhysicsWorld world;
    AddGround(world);
    const BodyId bottom = world.AddBody(Crate({0.0f, 0.5f, 0.0f}));
    const BodyId top = world.AddBody(Crate({0.0f, 1.5f, 0.0f}));
    StepFor(world, 180);
    ASSERT_TRUE(world.GetBody(top)->asleep);

    world.RemoveBody(bottom);
    StepFor(world, 60);
    EXPECT_NEAR(world.GetBody(top)->position.y, 0.5f, 0.05f);
}

TEST(PhysicsWorldSleeping, MovingKinematicBodyWakesSleepers)
{
    PhysicsWorld world;
    AddGround(world);
    const BodyId crate = world.AddBody(Crate({0.0f, 0.5f, 0.0f}));
    StepFor(world, 180);
    ASSERT_TRUE(world.GetBody(crate)->asleep);

    RigidBodyDesc pusher;
    pusher.type = BodyType::Kinematic;
    pusher.shape = CollisionShape::Box(0.5f, 0.5f, 0.5f);
    pusher.position = {-2.0f, 0.5f, 0.0f};
    pusher.velocity = {2.0f, 0.0f, 0.0f};
    (void)world.AddBody(pusher);
    StepFor(world, 90);
    EXPECT_GT(world.GetBody(crate)->position.x, 0.5f);
}

TEST(PhysicsWorldQueries, RaycastHitsRotatedBoxAndCapsule)
{
    PhysicsWorld world({.gravity = 0.0f});
    RigidBodyDesc box;
    box.type = BodyType::Static;
    box.shape = CollisionShape::Box(1.0f, 1.0f, 1.0f);
    box.rotation = Quat::FromAxisAngle({0.0f, 1.0f, 0.0f}, 0.785398f);  // 45°.
    const BodyId boxId = world.AddBody(box);

    const RaycastHit hit = world.Raycast({-5.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, 20.0f);
    EXPECT_EQ(hit.body, boxId);
    EXPECT_NEAR(hit.distance, 5.0f - std::sqrt(2.0f), 1e-4f);  // Corner faces the ray.

    RigidBodyDesc capsule;
    capsule.type = BodyType::Static;
    capsule.shape = CollisionShape::Capsule(0.5f, 1.0f);
    capsule.position = {0.0f, 10.0f, 0.0f};
    const BodyId capsuleId = world.AddBody(capsule);
    const RaycastHit side = world.Raycast({-5.0f, 10.8f, 0.0f}, {1.0f, 0.0f, 0.0f}, 20.0f);
    EXPECT_EQ(side.body, capsuleId);
    EXPECT_NEAR(side.distance, 4.5f, 1e-4f);
    EXPECT_NEAR(side.normal.x, -1.0f, 1e-4f);
    const RaycastHit cap = world.Raycast({0.0f, 20.0f, 0.0f}, {0.0f, -1.0f, 0.0f}, 20.0f);
    EXPECT_EQ(cap.body, capsuleId);
    EXPECT_NEAR(cap.distance, 20.0f - 11.5f, 1e-4f);
    // Old behaviour approximated the capsule by a big sphere; this misses it now.
    EXPECT_FALSE(world.Raycast({-5.0f, 11.3f, 0.6f}, {1.0f, 0.0f, 0.0f}, 20.0f).Hit());
}

TEST(PhysicsWorldQueries, RaycastFilterSkipsLayersTriggersAndSelf)
{
    PhysicsWorld world({.gravity = 0.0f});
    RigidBodyDesc trigger;
    trigger.type = BodyType::Static;
    trigger.isTrigger = true;
    trigger.shape = CollisionShape::Sphere(1.0f);
    trigger.position = {2.0f, 0.0f, 0.0f};
    const BodyId triggerId = world.AddBody(trigger);

    RigidBodyDesc wall;
    wall.type = BodyType::Static;
    wall.shape = CollisionShape::Box(0.5f, 2.0f, 2.0f);
    wall.position = {6.0f, 0.0f, 0.0f};
    wall.collisionLayer = 1u << 3;
    const BodyId wallId = world.AddBody(wall);

    EXPECT_EQ(world.Raycast({}, {1, 0, 0}, 20.0f).body, triggerId);
    QueryFilter noTriggers;
    noTriggers.includeTriggers = false;
    EXPECT_EQ(world.Raycast({}, {1, 0, 0}, 20.0f, noTriggers).body, wallId);
    QueryFilter otherLayers;
    otherLayers.includeTriggers = false;
    otherLayers.mask = ~(1u << 3);
    EXPECT_FALSE(world.Raycast({}, {1, 0, 0}, 20.0f, otherLayers).Hit());
    QueryFilter ignoreTrigger;
    ignoreTrigger.ignoreBody = triggerId;
    EXPECT_EQ(world.Raycast({}, {1, 0, 0}, 20.0f, ignoreTrigger).body, wallId);
}

RigidBodyDesc ThinWall(float x)
{
    auto wall = Crate({x, 0, 0});
    wall.type = BodyType::Static;
    wall.shape = CollisionShape::Box(0.01f, 3, 3);
    return wall;
}

RigidBodyDesc MovingBody(float x, float speed)
{
    auto body = Crate({x, 0, 0});
    body.shape = CollisionShape::Sphere(0.25f);
    body.linearDamping = 0;
    body.velocity = {speed, 0, 0};
    body.continuous = true;
    return body;
}

TEST(PhysicsWorldContinuous, ThinWallStopsEveryPrimitive)
{
    for (const auto shape : {CollisionShape::Sphere(0.25f), CollisionShape::Box(0.25f, 1, 1),
                             CollisionShape::Capsule(0.25f, 0.75f)})
    {
        PhysicsWorld world({.gravity = 0.f});
        auto moving = MovingBody(0, 600);
        moving.shape = shape;
        moving.shape.offset.x = 0.5f;
        const auto id = world.AddBody(moving);
        const auto wall = world.AddBody(ThinWall(4));
        world.Step(kDt);
        EXPECT_FALSE(world.ContinuousStepLimited());
        EXPECT_NEAR(world.GetBody(id)->position.x, 3.24f, 1.e-4f);
        EXPECT_NEAR(world.GetBody(id)->velocity.x, 0, 1.e-4f);
        ASSERT_EQ(world.ContactCount(), 1u);
        const auto& contact = world.GetContacts()[0];
        EXPECT_EQ(contact.bodyB, wall);
        EXPECT_NEAR(contact.point.x, 3.99f, 1.e-4f);
        EXPECT_GT(contact.normal.x, 0.999f);
        EXPECT_NEAR(contact.impulse, 600, 1.e-3f);
    }
}

TEST(PhysicsWorldContinuous, OffByDefaultAndSlotReuseClearsFlag)
{
    PhysicsWorld world({.gravity = 0.f});
    const auto old = world.AddBody(MovingBody(0, 600));
    world.RemoveBody(old);
    auto discrete = Crate({});
    discrete.velocity.x = 600;
    discrete.linearDamping = 0;
    const auto id = world.AddBody(discrete);
    (void)world.AddBody(ThinWall(4));
    world.Step(kDt);
    EXPECT_FALSE(world.GetBody(id)->continuous);
    EXPECT_NEAR(world.GetBody(id)->position.x, 10.f, 1.e-5f);
    EXPECT_EQ(world.ContactCount(), 0u);
}

TEST(PhysicsWorldContinuous, FirstSolidLimitsTriggersAndHonoursBothMasks)
{
    PhysicsWorld world({.gravity = 0.f});
    auto moving = MovingBody(0, 600);
    moving.collisionMask = 1;
    const auto id = world.AddBody(moving);
    auto masked = ThinWall(1);
    masked.collisionLayer = 2;
    (void)world.AddBody(masked);
    masked.collisionLayer = 1;
    masked.collisionMask = 0;
    (void)world.AddBody(masked);
    auto trigger = ThinWall(7);
    trigger.isTrigger = true;
    (void)world.AddBody(trigger);
    (void)world.AddBody(ThinWall(9));
    trigger.position.x = 2;
    const auto sensor = world.AddBody(trigger);
    const auto wall = world.AddBody(ThinWall(4));
    world.Step(kDt);
    ASSERT_EQ(world.ContactCount(), 2u);
    EXPECT_EQ(world.GetContacts()[0].bodyB, sensor);
    EXPECT_EQ(world.GetContacts()[0].impulse, 0);
    EXPECT_EQ(world.GetContacts()[1].bodyB, wall);
    EXPECT_NEAR(world.GetBody(id)->position.x, 3.74f, 1.e-4f);
}

TEST(PhysicsWorldContinuous, TwoMovingBodiesExchangeVelocityAndConsumeRemainingTime)
{
    PhysicsWorld world({.gravity = 0.f});
    auto a = MovingBody(-4, 300), b = MovingBody(4, -300);
    a.restitution = b.restitution = 1;
    b.continuous = false;
    const auto first = world.AddBody(a);
    const auto second = world.AddBody(b);
    world.Step(kDt);
    EXPECT_EQ(world.ContactCount(), 1u);
    EXPECT_NEAR(world.GetBody(first)->position.x, -1.5f, 1.e-4f);
    EXPECT_NEAR(world.GetBody(second)->position.x, 1.5f, 1.e-4f);
    EXPECT_NEAR(world.GetBody(first)->velocity.x, -300, 1.e-4f);
    EXPECT_NEAR(world.GetBody(second)->velocity.x, 300, 1.e-4f);
    EXPECT_FALSE(world.ContinuousStepLimited());
}

TEST(PhysicsWorldContinuous, KinematicTargetCanHitStationaryBody)
{
    PhysicsWorld world({.gravity = 0.f});
    auto wall = ThinWall(4);
    wall.type = BodyType::Kinematic;
    wall.velocity.x = -600;
    const auto platform = world.AddBody(wall);
    const auto id = world.AddBody(MovingBody(0, 0));
    world.Step(kDt);
    EXPECT_NEAR(world.GetBody(platform)->position.x, -6, 1.e-4f);
    EXPECT_NEAR(world.GetBody(id)->position.x, -6.26f, 1.e-4f);
    EXPECT_NEAR(world.GetBody(id)->velocity.x, -600, 1.e-4f);
}

TEST(PhysicsWorldContinuous, SlidingAndSeparatingBodiesRemainFree)
{
    PhysicsWorld world({.gravity = 0.f});
    auto a = MovingBody(0, 600);
    a.velocity.y = 30;
    const auto id = world.AddBody(a);
    (void)world.AddBody(ThinWall(4));
    world.Step(kDt);
    EXPECT_NEAR(world.GetBody(id)->position.y, 0.5f, 1.e-5f);
    world.SetLinearVelocity(id, {-60, 0, 0});
    world.Step(kDt);
    EXPECT_NEAR(world.GetBody(id)->position.x, 2.74f, 1.e-4f);
    EXPECT_FALSE(world.ContinuousStepLimited());
}

TEST(PhysicsWorldContinuous, ObliqueImpactSlidesAlongRotatedWall)
{
    for (int i = 1; i <= 60; ++i)
    {
        SCOPED_TRACE(i);
        PhysicsWorld world({.gravity = 0.f});
        auto wall = ThinWall(0);
        wall.rotation = Quat::FromAxisAngle(Vec3::Back(), float(i) * 0.015f);
        wall.shape = CollisionShape::Box(0.01f, 20, 3);
        const Vec3 normal = wall.rotation.Rotate(Vec3::Right());
        const Vec3 tangent = wall.rotation.Rotate(Vec3::Up());
        auto moving = MovingBody(0, 0);
        moving.position = normal * -4;
        moving.velocity = normal * 600 + tangent * 180;
        const auto id = world.AddBody(moving);
        (void)world.AddBody(wall);
        world.Step(kDt);
        ASSERT_FALSE(world.ContinuousStepLimited());
        EXPECT_NEAR(world.GetBody(id)->position.Dot(normal), -0.26f, 1.e-4f);
        EXPECT_NEAR(world.GetBody(id)->position.Dot(tangent), 3.f, 1.e-4f);
    }
}

TEST(PhysicsWorldContinuous, MultipleBouncesKeepOneSummaryPerPair)
{
    PhysicsWorld world({.gravity = 0.f});
    auto wall = ThinWall(1.26f);
    auto moving = MovingBody(0, 360);
    wall.restitution = moving.restitution = 1;
    (void)world.AddBody(wall);
    wall.position.x *= -1;
    (void)world.AddBody(wall);
    const auto id = world.AddBody(moving);
    world.Step(kDt);
    EXPECT_FALSE(world.ContinuousStepLimited());
    EXPECT_EQ(world.ContactCount(), 2u);
    EXPECT_NEAR(world.GetBody(id)->position.x, 0, 1.e-4f);
    EXPECT_NEAR(world.GetBody(id)->velocity.x, -360, 1.e-4f);
}

TEST(PhysicsWorldContinuous, BounceLimitDoesNotFreezeDistantBodies)
{
    PhysicsWorld world({.gravity = 0.f});
    auto wall = ThinWall(1.26f);
    auto moving = MovingBody(0, 12000);
    wall.restitution = moving.restitution = 1;
    (void)world.AddBody(wall);
    wall.position.x *= -1;
    (void)world.AddBody(wall);
    const auto id = world.AddBody(moving);
    const auto distant = world.AddBody(MovingBody(1000, 60));
    world.Step(kDt);
    EXPECT_TRUE(world.ContinuousStepLimited());
    EXPECT_LE(std::abs(world.GetBody(id)->position.x), 1.001f);
    EXPECT_NEAR(world.GetBody(distant)->position.x, 1001, 0.002f);
    world.SetLinearVelocity(id, {});
    world.Step(kDt);
    EXPECT_FALSE(world.ContinuousStepLimited());
}

TEST(PhysicsWorldQueries, ConvexHullSkipsEmptyCornersAndHonoursFilters)
{
    PhysicsWorld world;
    const Vec3 tetra[] = {{0, 0, 0}, {4, 0, 0}, {0, 4, 0}, {0, 0, 4}};
    const auto inside = world.AddBody(Crate({1, 1, 1}, 0.1f));
    const auto outside = world.AddBody(Crate({3, 3, 3}, 0.1f));
    auto ball = Crate({-0.5f, 1, 1});
    ball.shape = CollisionShape::Sphere(0.5f);
    ball.isTrigger = true;
    const auto touching = world.AddBody(ball);
    auto capsule = Crate({5, 0.5f, 1});
    capsule.shape = CollisionShape::Capsule(0.25f, 0.25f);
    capsule.shape.offset = {-4, 0, 0};
    capsule.collisionLayer = 2;
    const auto offset = world.AddBody(capsule);

    std::vector<BodyId> found{outside};
    EXPECT_EQ(world.OverlapConvex(tetra, found), 3u);
    EXPECT_EQ(found, (std::vector<BodyId>{outside, inside, touching, offset}));
    found.clear();
    QueryFilter filter;
    filter.includeTriggers = false;
    filter.ignoreBody = inside;
    EXPECT_EQ(world.OverlapConvex(tetra, found, filter), 1u);
    EXPECT_EQ(found, (std::vector<BodyId>{offset}));
    filter.mask = 1u;
    EXPECT_EQ(world.OverlapConvex(tetra, found, filter), 0u);
    EXPECT_FALSE(world.OverlapConvex({}, found).has_value());
    EXPECT_EQ(found, (std::vector<BodyId>{offset}));
}

TEST(PhysicsWorldQueries, OverlapSphereFindsTouchingShapes)
{
    PhysicsWorld world({.gravity = 0.0f});
    const BodyId near = world.AddBody(Crate({1.2f, 0.0f, 0.0f}));
    (void)world.AddBody(Crate({4.0f, 0.0f, 0.0f}));
    std::vector<BodyId> found;
    EXPECT_EQ(world.OverlapSphere({0.0f, 0.0f, 0.0f}, 1.0f, found), 1u);
    ASSERT_EQ(found.size(), 1u);
    EXPECT_EQ(found.front(), near);
}

TEST(PhysicsWorldLayers, BodiesOnMaskedOutLayersPassThroughEachOther)
{
    PhysicsWorld world;
    RigidBodyDesc ground;
    ground.type = BodyType::Static;
    ground.shape = CollisionShape::Box(10.0f, 0.5f, 10.0f);
    ground.position = {0.0f, -0.5f, 0.0f};
    ground.collisionLayer = 1u << 1;
    (void)world.AddBody(ground);
    RigidBodyDesc ghost = Crate({0.0f, 1.0f, 0.0f});
    ghost.collisionMask = ~(1u << 1);
    const BodyId id = world.AddBody(ghost);
    StepFor(world, 60);
    EXPECT_LT(world.GetBody(id)->position.y, -1.0f);
}

TEST(PhysicsWorldScale, ThousandsOfBodiesUseSortAndSweep)
{
    PhysicsWorld world;
    AddGround(world);
    // A 40 × 50 field of separate crates resting on the ground.
    for (int x = 0; x < 40; ++x)
        for (int z = 0; z < 50; ++z)
            (void)world.AddBody(Crate({-40.0f + 2.0f * x, 0.5f, -45.0f + 1.8f * z}, 0.4f));
    ASSERT_EQ(world.BodyCount(), 2001u);

    const auto t0 = std::chrono::steady_clock::now();
    StepFor(world, 10);
    const float ms = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - t0).count();

    // Only crate–ground pairs: no crate overlaps another.
    EXPECT_EQ(world.BroadphasePairCount(), 2000u);
    EXPECT_LT(ms / 10.0f, 50.0f) << "a step over 2000 bodies should stay cheap";
}

TEST(PhysicsWorldScale, TumblingPileSettlesWithoutExploding)
{
    PhysicsWorld world;
    // Keep rolling bodies on the test floor for the full 15 seconds.
    (void)AddGround(world, 0.6f, 100.f);
    std::vector<BodyId> bodies;
    // 6 layers of 5 × 5 mixed shapes, each turned a little, dropped onto each other.
    for (int layer = 0; layer < 6; ++layer)
        for (int x = 0; x < 5; ++x)
            for (int z = 0; z < 5; ++z)
            {
                RigidBodyDesc desc = Crate({-2.0f + 1.05f * x + 0.2f * (layer % 2), 1.0f + 1.2f * layer,
                                            -2.0f + 1.05f * z});
                desc.rotation = Quat::FromAxisAngle(Vec3{0.3f, 1.0f, 0.2f}.Normalized(),
                                                    0.37f * static_cast<float>(x * 7 + z * 3 + layer));
                const int kind = (x + z + layer) % 3;
                if (kind == 1)
                    desc.shape = CollisionShape::Sphere(0.45f);
                else if (kind == 2)
                    desc.shape = CollisionShape::Capsule(0.3f, 0.3f);
                bodies.push_back(world.AddBody(desc));
            }
    StepFor(world, 900);

    std::uint32_t resting = 0;
    for (const BodyId id : bodies)
    {
        const RigidBody* body = world.GetBody(id);
        ASSERT_NE(body, nullptr);
        ASSERT_TRUE(std::isfinite(body->position.x) && std::isfinite(body->position.y) &&
                    std::isfinite(body->position.z));
        EXPECT_GT(body->position.y, 0.15f) << "nothing sinks through the ground";
        // Balls and lying capsules are free to roll away; boxes must stay near the pile.
        const bool rolls = body->shape.type != ShapeType::Box;
        if (!rolls)
            EXPECT_LT(body->position.Length(), 12.0f) << "nothing is flung away";
        resting += (rolls || body->asleep || body->velocity.Length() < 0.2f) ? 1u : 0u;
    }
    EXPECT_GT(resting, static_cast<std::uint32_t>(bodies.size() * 9 / 10));
}

TEST(PhysicsWorldTests, TerrainTagWithoutCookedDataIsNotAPrimitive)
{
    PhysicsWorld world;
    RigidBodyDesc desc;
    desc.shape.type = ShapeType::Terrain;
    EXPECT_EQ(world.AddBody(desc),BodyId::kInvalid);
    AddGround(world);
    EXPECT_FALSE(world.ShapeCast(desc.shape,{0,1,0},Quat::Identity(),{0,-2,0}).Hit());
    std::vector<Penetration> overlaps;
    EXPECT_EQ(world.Penetrations(desc.shape,{},Quat::Identity(),overlaps),0u);
}

TEST(PhysicsWorldPlanar, BodiesStayOnTheirDepthAndTurnOnlyAroundZ)
{
    PhysicsWorldConfig config;
    config.planar = true;
    PhysicsWorld world(config);
    AddGround(world);
    // A crate dropped off-centre onto another, pushed into depth and spun
    // about every axis: in 3D it would slide off along Z and tumble.
    (void)world.AddBody(Crate({0.0f, 0.5f, 0.0f}));
    auto falling = Crate({0.4f, 2.0f, 0.25f});
    falling.velocity = {0.0f, 0.0f, 3.0f};
    falling.angularVelocity = {2.0f, 1.0f, 0.5f};
    const auto id = world.AddBody(falling);
    world.ApplyImpulse(id, {0.0f, 0.0f, 2.0f});
    StepFor(world, 240);

    const auto* body = world.GetBody(id);
    ASSERT_NE(body, nullptr);
    EXPECT_NEAR(body->position.z, 0.25f, 1.0e-5f);
    EXPECT_FLOAT_EQ(body->velocity.z, 0.0f);
    EXPECT_FLOAT_EQ(body->rotation.x, 0.0f);
    EXPECT_FLOAT_EQ(body->rotation.y, 0.0f);
    EXPECT_NEAR(body->rotation.z * body->rotation.z + body->rotation.w * body->rotation.w, 1.0f, 1.0e-4f);
    EXPECT_GT(body->position.y, 0.2f); // It landed on something, not through it.
}

TEST(PhysicsWorldPlanar, ThreeDimensionalWorldsKeepEveryAxis)
{
    PhysicsWorld world;
    auto spinning = Crate({0.0f, 5.0f, 0.0f});
    spinning.velocity = {0.0f, 0.0f, 3.0f};
    spinning.angularVelocity = {2.0f, 0.0f, 0.0f};
    spinning.gravityScale = 0.0f;
    const auto id = world.AddBody(spinning);
    StepFor(world, 30);
    const auto* body = world.GetBody(id);
    ASSERT_NE(body, nullptr);
    EXPECT_GT(body->position.z, 1.0f);
    EXPECT_GT(std::abs(body->rotation.x), 0.1f);
}
