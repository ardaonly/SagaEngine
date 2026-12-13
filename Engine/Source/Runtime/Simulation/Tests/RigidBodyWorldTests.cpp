// SPDX-License-Identifier: MPL-2.0
#include <SagaEngine/Physics/RigidBodyWorld.h>
#include <gtest/gtest.h>
#include <limits>
#include <stdexcept>

namespace SagaEngine::Physics
{
namespace
{
using Math::Quat;
using Math::Vec3;

RigidBodyDesc FreeBody()
{
    RigidBodyDesc d;
    d.linearDamping = d.angularDamping = 0.f;
    d.gravityScale = 0.f;
    d.mass = 2.f;
    d.userData = 0xcafe1234u;
    return d;
}

TEST(RigidBodyWorld, StaleHandlesStayInvalidAcrossReuseAndWorlds)
{
    RigidBodyWorld a({.capacity = 1}), b({.capacity = 1});
    const auto first = a.AddBody({});
    ASSERT_NE(first, BodyId::kInvalid);
    EXPECT_EQ(a.AddBody({}), BodyId::kInvalid);
    EXPECT_FALSE(b.GetBody(first));
    ASSERT_TRUE(a.RemoveBody(first));
    EXPECT_FALSE(a.RemoveBody(first));
    for (int i = 0; i < 300; ++i)
    {
        const auto next = a.AddBody(FreeBody());
        ASSERT_NE(next, BodyId::kInvalid);
        EXPECT_NE(first, next);
        EXPECT_FALSE(a.ApplyImpulse(first, Vec3::Up()));
        EXPECT_EQ(a.GetBody(next).value().userData, 0xcafe1234u);
        ASSERT_TRUE(a.RemoveBody(next));
    }
    EXPECT_EQ(a.BodyCount(), 0u);
    EXPECT_FALSE(a.GetBody(first));
}

TEST(RigidBodyWorld, ForcesExpireAfterOneStepAndImpulsesAreImmediate)
{
    RigidBodyWorld world;
    const auto id = world.AddBody(FreeBody());
    ASSERT_TRUE(world.ApplyImpulse(id, {4, 0, 0}));
    const auto snapshot = world.GetBody(id).value();
    EXPECT_FLOAT_EQ(snapshot.velocity.x, 2.f);
    ASSERT_TRUE(world.ApplyForce(id, {0, 120, 0}));
    ASSERT_TRUE(world.ApplyTorque(id, {0, 0, 12}));
    world.Step();
    const auto first = world.GetBody(id).value();
    EXPECT_NEAR(first.velocity.y, 1.f, 1.e-5f);
    EXPECT_GT(first.angularVelocity.z, 0.f);
    world.Step();
    EXPECT_NEAR(world.GetBody(id).value().velocity.y, 1.f, 1.e-5f);
    EXPECT_EQ(snapshot.velocity.y, 0.f);
    ASSERT_TRUE(world.ApplyAngularImpulse(id, {0, 0, 1}));
    EXPECT_GT(world.GetBody(id).value().angularVelocity.z, first.angularVelocity.z);
}

TEST(RigidBodyWorld, OffCentreCommandsProduceSpinExceptWhenLocked)
{
    for (bool fixed : {false, true})
    {
        RigidBodyWorld world;
        auto body = FreeBody();
        body.fixedRotation = fixed;
        const auto id = world.AddBody(body);
        ASSERT_TRUE(world.ApplyImpulseAtPoint(id, {0, 2, 0}, {1, 0, 0}));
        ASSERT_TRUE(world.ApplyForceAtPoint(id, {0, 120, 0}, {1, 0, 0}));
        world.Step();
        const auto state = world.GetBody(id).value();
        EXPECT_NEAR(state.velocity.y, 2.f, 1.e-5f);
        EXPECT_EQ(state.angularVelocity.z > 0.f, !fixed);
        EXPECT_EQ(world.SetAngularVelocity(id, Vec3::Up()), !fixed);
        EXPECT_EQ(world.ApplyTorque(id, Vec3::Up()), !fixed);
    }
}

TEST(RigidBodyWorld, ResizingAnOffsetShapePreservesMassAndOrigin)
{
    RigidBodyWorld world;
    const auto id = world.AddBody(FreeBody());
    ASSERT_TRUE(world.SetTransform(id, {1, 2, 3}, {0, 0, 0, 2}));
    auto box = CollisionShape::Box(2, 1, 1);
    box.offset = {0, 1, 0};
    ASSERT_TRUE(world.SetShape(id, box));
    ASSERT_TRUE(world.ApplyImpulseAtPoint(id, {4, 0, 0}, {1, 3, 3}));
    const auto state = world.GetBody(id).value();
    EXPECT_EQ(state.position, Vec3(1, 2, 3));
    EXPECT_NEAR(state.velocity.x, 2.f, 1.e-5f);
    EXPECT_LT(state.angularVelocity.LengthSq(), 1.e-6f);
    EXPECT_NEAR(state.rotation.w, 1.f, 1.e-6f);
}

TEST(RigidBodyWorld, KinematicTargetsStopAndCanBeOverridden)
{
    RigidBodyWorld world;
    RigidBodyDesc platform;
    platform.type = BodyType::Kinematic;
    const auto id = world.AddBody(platform);
    const auto rotation = Quat::FromAxisAngle(Vec3::Up(), 0.3f);
    ASSERT_TRUE(world.SetKinematicTarget(id, {1, 0, 0}, rotation));
    EXPECT_FALSE(world.ApplyForce(id, Vec3::Up()));
    world.Step();
    world.Step();
    const auto pose = world.GetBody(id).value();
    EXPECT_NEAR(pose.position.x, 1.f, 1.e-5f);
    EXPECT_NEAR(pose.rotation.Dot(rotation), 1.f, 1.e-5f);
    EXPECT_EQ(pose.velocity, Vec3{});
    ASSERT_TRUE(world.SetKinematicTarget(id, {2, 0, 0}, {}));
    ASSERT_TRUE(world.SetTransform(id, {3, 0, 0}, {}));
    world.Step();
    EXPECT_NEAR(world.GetBody(id).value().position.x, 3.f, 1.e-5f);
    ASSERT_TRUE(world.SetKinematicTarget(id, {2, 0, 0}, {}));
    ASSERT_TRUE(world.RemoveBody(id));
    world.Step();
    EXPECT_EQ(world.BodyCount(), 0u);
}

TEST(RigidBodyWorld, SleepDiscardsForcesAndImpulseWakesBody)
{
    RigidBodyWorld world;
    const auto id = world.AddBody(FreeBody());
    ASSERT_TRUE(world.ApplyForce(id, {120, 0, 0}));
    ASSERT_TRUE(world.SleepBody(id));
    EXPECT_TRUE(world.GetBody(id).value().asleep);
    ASSERT_TRUE(world.WakeBody(id));
    world.Step();
    EXPECT_EQ(world.GetBody(id).value().velocity, Vec3{});
    ASSERT_TRUE(world.SleepBody(id));
    ASSERT_TRUE(world.ApplyImpulse(id, {2, 0, 0}));
    EXPECT_FALSE(world.GetBody(id).value().asleep);
    EXPECT_NEAR(world.GetBody(id).value().velocity.x, 1.f, 1.e-6f);
}

TEST(RigidBodyWorld, RemovingSupportWakesRestingBody)
{
    RigidBodyWorld world({.workers = 2});
    RigidBodyDesc ground;
    ground.type = BodyType::Static;
    ground.shape = CollisionShape::Box(4, 0.5f, 4);
    ground.position.y = -0.5f;
    const auto floor = world.AddBody(ground);
    EXPECT_FALSE(world.SetLinearVelocity(floor, Vec3::Up()));
    RigidBodyDesc crate;
    crate.shape = CollisionShape::Box(0.5f, 0.5f, 0.5f);
    crate.position.y = 1.f;
    crate.restitution = 0;
    const auto id = world.AddBody(crate);
    for (int i = 0; i < 180; ++i) world.Step();
    ASSERT_TRUE(world.GetBody(id).value().asleep);
    ASSERT_TRUE(world.RemoveBody(floor));
    world.Step();
    EXPECT_LT(world.GetBody(id).value().velocity.y, 0.f);
}

TEST(RigidBodyWorld, MovingPlatformCarriesABoxAndStops)
{
    RigidBodyWorld world;
    RigidBodyDesc platform;
    platform.type = BodyType::Kinematic;
    platform.shape = CollisionShape::Box(2, 0.25f, 2);
    const auto base = world.AddBody(platform);
    RigidBodyDesc body;
    body.restitution = 0;
    body.shape = CollisionShape::Box(0.5f, 0.5f, 0.5f);
    body.position.y = 0.75f;
    const auto crate = world.AddBody(body);
    for (int i = 0; i < 60; ++i)
    {
        ASSERT_TRUE(world.SetKinematicTarget(base, {0, (i + 1) / 60.f, 0}, {}));
        world.Step();
    }
    for (int i = 0; i < 60; ++i) world.Step();
    EXPECT_NEAR(world.GetBody(base).value().position.y, 1.f, 1.e-4f);
    EXPECT_NEAR(world.GetBody(crate).value().position.y, 1.75f, 0.03f);
}

TEST(RigidBodyWorld, RejectsBadInputsWithoutMutatingTheWorld)
{
    const float nan = std::numeric_limits<float>::quiet_NaN();
    EXPECT_THROW((RigidBodyWorld{RigidBodyWorldConfig{.capacity = 0}}), std::invalid_argument);
    RigidBodyWorld world;
    auto d = FreeBody();
    d.mass = nan;
    EXPECT_EQ(world.AddBody(d), BodyId::kInvalid);
    d = FreeBody();
    d.angularDamping = -1.f;
    EXPECT_EQ(world.AddBody(d), BodyId::kInvalid);
    d = FreeBody();
    d.allowSleep = false;
    const auto id = world.AddBody(d);
    EXPECT_FALSE(world.SleepBody(id));
    EXPECT_FALSE(world.SetShape(id, CollisionShape::Sphere(-1)));
    EXPECT_FALSE(world.SetTransform(id, {}, {0, 0, 0, 0}));
    EXPECT_FALSE(world.SetLinearVelocity(id, {0, nan, 0}));
    EXPECT_FALSE(world.ApplyForce(id, {nan, 0, 0}));
    EXPECT_FALSE(world.SetKinematicTarget(id, Vec3::Up(), {}));
    EXPECT_EQ(world.BodyCount(), 1u);
    EXPECT_EQ(world.GetBody(id).value().position, Vec3{});
}

TEST(RigidBodyWorld, FixedStepsAreFrameRateIndependentAndCatchUpIsBounded)
{
    RigidBodyWorld world;
    const auto id = world.AddBody(FreeBody());
    int calls = 0;
    const auto force = [&](float) { ++calls; world.ApplyForce(id, {120, 0, 0}); };
    for (int i = 0; i < 120; ++i) world.Advance(1. / 120., force);
    EXPECT_EQ(calls, 60);
    EXPECT_NEAR(world.GetBody(id).value().velocity.x, 60.f, 1.e-4f);
    EXPECT_EQ(world.Advance(-1), 0);
    EXPECT_EQ(world.Advance(std::numeric_limits<double>::infinity()), 0);
    EXPECT_EQ(world.Advance(1.), 15);
    EXPECT_EQ(world.Advance(1. / 30.), 2);
}
} // namespace
} // namespace SagaEngine::Physics
