// SPDX-License-Identifier: MPL-2.0
#include <SagaEngine/Physics/RigidBodyWorld.h>
#include <gtest/gtest.h>
#include <limits>

namespace SagaEngine::Physics
{
namespace
{
RigidBodyDesc Chassis()
{
    RigidBodyDesc d;
    d.shape = CollisionShape::Box(.85f, .25f, 1.8f);
    d.position = {0, 1, 0};
    d.mass = 1200;
    d.restitution = 0;
    return d;
}

RigidBodyDesc Road()
{
    RigidBodyDesc d;
    d.type = BodyType::Static;
    d.position = {0, -.25f, 0};
    d.shape = CollisionShape::Box(80, .25f, 100);
    d.friction = 1;
    return d;
}

TEST(PhysicsVehicle, SuspendsAcceleratesTurnsAndBrakes)
{
    RigidBodyWorld world({.capacity = 8, .tickRateHz = 64});
    ASSERT_NE(world.AddBody(Road()), BodyId::kInvalid);
    const auto car = world.AddBody(Chassis());
    ASSERT_TRUE(world.InstallVehicle(car));
    for (int i = 0; i < 120; ++i) world.Step();
    const auto parked = world.Vehicle(car).value();
    for (const auto& wheel : parked.wheels)
    {
        EXPECT_TRUE(wheel.grounded);
        EXPECT_NEAR(wheel.contactPoint.y, 0, .01f);
        EXPECT_GT(wheel.suspension, .12f);
        EXPECT_LT(wheel.suspension, .42f);
        EXPECT_NEAR(wheel.centre.y, .34f, .03f);
        EXPECT_NEAR(wheel.axle.Length(), 1.f, .001f);
    }
    ASSERT_TRUE(world.Drive(car, {.throttle = .85f}));
    for (int i = 0; i < 128; ++i) world.Step();
    const auto fast = world.GetBody(car).value();
    EXPECT_GT(fast.position.z, 2.f);
    EXPECT_GT(fast.velocity.z, 3.f);
    EXPECT_GT(world.Vehicle(car)->rpm, 0.f);
    ASSERT_TRUE(world.Drive(car, {.throttle = .3f, .steering = .35f}));
    for (int i = 0; i < 48; ++i) world.Step();
    auto turning = world.Vehicle(car).value();
    EXPECT_GT(std::abs(turning.wheels[0].steer), .05f);
    EXPECT_FLOAT_EQ(turning.wheels[2].steer, 0.f);
    EXPECT_GT(std::abs(world.GetBody(car)->position.x), .1f);
    ASSERT_TRUE(world.Drive(car, {.brake = 1}));
    for (int i = 0; i < 192; ++i) world.Step();
    EXPECT_LT(world.GetBody(car)->velocity.Length(), 1.f);
}

TEST(PhysicsVehicle, SuspensionIgnoresSensorsAndBothSidesOfCollisionMask)
{
    RigidBodyWorld world({.capacity = 8});
    auto d = Chassis();
    d.collisionMask = 1;
    auto id = world.AddBody(d);
    ASSERT_TRUE(world.InstallVehicle(id));
    auto surface = Road();
    surface.isTrigger = true;
    ASSERT_NE(world.AddBody(surface), BodyId::kInvalid);
    surface.isTrigger = false;
    surface.collisionLayer = 2;
    ASSERT_NE(world.AddBody(surface), BodyId::kInvalid);
    surface.collisionLayer = 1;
    surface.collisionMask = 4;
    ASSERT_NE(world.AddBody(surface), BodyId::kInvalid);
    for (int i = 0; i < 20; ++i) world.Step();
    const auto car = world.Vehicle(id).value();
    for (const auto& wheel : car.wheels) EXPECT_FALSE(wheel.grounded);
    ASSERT_TRUE(world.SetCollisionFilter(id, {1, 3}));
    world.Step();
    EXPECT_TRUE(world.Vehicle(id)->wheels[0].grounded);
}

TEST(PhysicsVehicle, RejectsBadInputsAndReleasesStepListenerOnRemoval)
{
    RigidBodyWorld world({.capacity = 2});
    EXPECT_FALSE(world.InstallVehicle(world.AddBody(Road())));
    for (int i = 0; i < 24; ++i)
    {
        const auto id = world.AddBody(Chassis());
        EXPECT_FALSE(world.InstallVehicle(id, {.radius = -1}));
        EXPECT_FALSE(world.InstallVehicle(id, {.minTravel = .5f, .maxTravel = .1f}));
        ASSERT_TRUE(world.InstallVehicle(id));
        EXPECT_FALSE(world.InstallVehicle(id));
        EXPECT_FALSE(world.SetTrigger(id, true));
        EXPECT_FALSE(world.SetShape(id, CollisionShape::Sphere(1)));
        EXPECT_FALSE(world.Drive(id, {.brake = -.1f}));
        EXPECT_FALSE(world.Drive(id, {.steering = std::numeric_limits<float>::quiet_NaN()}));
        EXPECT_FALSE(world.Drive(id, {.throttle = 2}));
        world.Step();
        ASSERT_TRUE(world.RemoveBody(id));
        world.Step();
        EXPECT_FALSE(world.Vehicle(id));
        EXPECT_FALSE(world.Drive(id, {}));
    }
}
} // namespace
} // namespace SagaEngine::Physics
