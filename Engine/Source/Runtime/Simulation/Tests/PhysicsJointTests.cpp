// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/Physics/RigidBodyWorld.h"
#include <gtest/gtest.h>
#include <limits>

namespace SagaEngine::Physics
{
namespace
{
using Math::Vec3;
using Math::Quat;

BodyId Particle(RigidBodyWorld& world, Vec3 p, BodyType type = BodyType::Dynamic, bool sleep = true)
{
    RigidBodyDesc d;
    d.type = type;
    d.position = p;
    d.shape = CollisionShape::Sphere(.15f);
    d.allowSleep = sleep;
    d.restitution = 0;
    return world.AddBody(d);
}

TEST(PhysicsJoints, RejectsInvalidEndpointsRangesAndNonFiniteMotors)
{
    RigidBodyWorld world({.capacity = 6}), other({.capacity = 2});
    auto a = Particle(world, {}, BodyType::Static);
    auto b = Particle(world, {1, 0, 0});
    auto c = Particle(world, {2, 0, 0}, BodyType::Kinematic);
    EXPECT_EQ(world.AddDistanceJoint(a, a, {}), JointId::Invalid);
    EXPECT_EQ(world.AddDistanceJoint(a, c, {}), JointId::Invalid);
    EXPECT_EQ(world.AddDistanceJoint(a, Particle(other, {}), {}), JointId::Invalid);
    EXPECT_EQ(world.AddDistanceJoint(a, b, {.minimum = 2, .maximum = 1}), JointId::Invalid);
    EXPECT_EQ(world.AddDistanceJoint(a, b, {.breakForce = -1}), JointId::Invalid);
    EXPECT_EQ(world.AddHingeJoint(a, b, {.axis = {}}), JointId::Invalid);
    EXPECT_EQ(world.AddHingeJoint(a, b, {.minimum = 1}), JointId::Invalid);
    EXPECT_EQ(world.AddHingeJoint(a, b, {.maximum = 4}), JointId::Invalid);
    EXPECT_EQ(world.AddHingeJoint(a, b, {.motor = {MotorMode::Position, 2, 0}}), JointId::Invalid);
    auto hinge = world.AddHingeJoint(a, b, {.minimum = -.5f, .maximum = .5f});
    ASSERT_NE(hinge, JointId::Invalid);
    EXPECT_FALSE(world.SetHingeMotor(hinge, {MotorMode::Position, 1, 20}));
    EXPECT_FALSE(world.SetHingeMotor(hinge, {MotorMode::Velocity, std::numeric_limits<float>::infinity(), 1}));
    EXPECT_FALSE(other.GetJoint(hinge));
    EXPECT_FALSE(world.SetShape(b, CollisionShape::Sphere(.2f)));
    ASSERT_TRUE(world.RemoveJoint(hinge));
    EXPECT_FALSE(world.RemoveJoint(hinge));
    EXPECT_TRUE(world.SetShape(b, CollisionShape::Sphere(.2f)));
}

TEST(PhysicsJoints, FixedRejectsInvalidLoadsAndHasNoMotor)
{
    RigidBodyWorld world({.capacity = 4});
    const auto post = Particle(world, {}, BodyType::Static);
    const auto panel = Particle(world, {1, 0, 0});
    constexpr float bad = std::numeric_limits<float>::quiet_NaN();
    EXPECT_EQ(world.AddFixedJoint(post, panel, {.pivot = {0, bad, 0}}), JointId::Invalid);
    EXPECT_EQ(world.AddFixedJoint(post, panel, {.breakTorque = -1}), JointId::Invalid);
    EXPECT_EQ(world.AddFixedJoint(post, panel, {.breakForce = bad}), JointId::Invalid);
    EXPECT_EQ(world.AddFixedJoint(panel, panel, {}), JointId::Invalid);
    const auto joint = world.AddFixedJoint(post, panel, {{.5f, 0, 0}});
    ASSERT_NE(joint, JointId::Invalid);
    EXPECT_FALSE(world.SetHingeMotor(joint, {MotorMode::Velocity, 1, 5}));
    EXPECT_TRUE(world.RemoveBody(post));
    EXPECT_FALSE(world.GetJoint(joint));
    EXPECT_TRUE(world.SetShape(panel, CollisionShape::Box(.2f, .2f, .2f)));
}

TEST(PhysicsJoints, FixedPreservesTheInitialPoseUnderLinearAndAngularLoad)
{
    RigidBodyWorld world({.capacity = 4, .tickRateHz = 64});
    const auto post = Particle(world, {}, BodyType::Static);
    RigidBodyDesc d;
    d.position = {1, 0, 0};
    d.rotation = Quat::FromAxisAngle({0, 0, 1}, .65f);
    d.shape = CollisionShape::Box(.3f, .2f, .2f);
    const auto panel = world.AddBody(d);
    const auto joint = world.AddFixedJoint(post, panel, {{.5f, 0, 0}});
    ASSERT_NE(joint, JointId::Invalid);
    ASSERT_TRUE(world.ApplyImpulse(panel, {0, 2, 0}));
    ASSERT_TRUE(world.ApplyAngularImpulse(panel, {0, 0, .2f}));
    for (int i = 0; i < 128; ++i) world.Step();
    const auto body = world.GetBody(panel).value();
    const auto link = world.GetJoint(joint).value();
    EXPECT_EQ(link.kind, JointKind::Fixed);
    EXPECT_LT((link.pointA - link.pointB).Length(), .005f);
    EXPECT_LT((body.position - d.position).Length(), .005f);
    const Vec3 axis{1, 0, 0};
    EXPECT_LT((body.rotation.Rotate(axis) - d.rotation.Rotate(axis)).Length(), .005f);
}

TEST(PhysicsJoints, FixedTorqueFailureReleasesRotationAndFiresOnce)
{
    RigidBodyWorld world({.capacity = 4, .gravity = 0, .tickRateHz = 64});
    const auto post = Particle(world, {}, BodyType::Static);
    const auto panel = Particle(world, {1, 0, 0});
    const auto joint = world.AddFixedJoint(post, panel, {{1, 0, 0}, 0, 2});
    ASSERT_NE(joint, JointId::Invalid);
    ASSERT_TRUE(world.ApplyAngularImpulse(panel, {0, 0, .1f}));
    world.Step();
    ASSERT_EQ(world.JointBreaks().size(), 1u);
    const auto event = world.JointBreaks().front();
    EXPECT_EQ(event.id, joint);
    EXPECT_EQ(event.state.kind, JointKind::Fixed);
    EXPECT_GT(event.torque, 2.f);
    EXPECT_FALSE(world.GetJoint(joint));
    ASSERT_TRUE(world.ApplyAngularImpulse(panel, {0, 0, .1f}));
    world.Step();
    EXPECT_TRUE(world.JointBreaks().empty());
    EXPECT_GT(world.GetBody(panel)->angularVelocity.z, 0.f);
}

TEST(PhysicsJoints, DoorRespectsLimitsAndTracksPositionTarget)
{
    RigidBodyWorld world({.capacity = 4, .gravity = 0, .tickRateHz = 64});
    auto a = Particle(world, {}, BodyType::Static);
    auto b = Particle(world, {1, 0, 0});
    const auto id = world.AddHingeJoint(a, b, {.axis = {0, 4, 0}, .minimum = -.6f,
        .maximum = .8f, .motor = {MotorMode::Velocity, 2, 12}});
    ASSERT_NE(id, JointId::Invalid);
    EXPECT_FALSE(world.SleepBody(b));
    for (int i = 0; i < 80; ++i) world.Step();
    const auto state = world.GetJoint(id).value();
    EXPECT_NEAR(state.value, .8f, .04f);
    EXPECT_LT((state.pointA - state.pointB).Length(), .02f);
    EXPECT_NEAR(world.GetBody(b)->position.Length(), 1.f, .02f);
    ASSERT_TRUE(world.SetHingeMotor(id, {MotorMode::Position, -.4f, 24}));
    for (int i = 0; i < 160; ++i) world.Step();
    EXPECT_NEAR(world.GetJoint(id)->value, -.4f, .025f);
    ASSERT_TRUE(world.SetHingeMotor(id, {}));
    EXPECT_TRUE(world.SleepBody(b));
    ASSERT_TRUE(world.SetHingeMotor(id, {MotorMode::Velocity, 1, 12}));
    EXPECT_FALSE(world.GetBody(b)->asleep);
}

TEST(PhysicsJoints, BreakingDuringAdvanceEmitsOnceWithoutContactCollection)
{
    RigidBodyWorld world({.capacity = 4, .gravity = 0, .collectContactEvents = false, .tickRateHz = 64});
    const auto a = Particle(world, {}, BodyType::Static);
    const auto b = Particle(world, {0, -1, 0});
    auto id = world.AddDistanceJoint(a, b, {{}, {0, -1, 0}, 1, 1, 100});
    ASSERT_NE(id, JointId::Invalid);
    EXPECT_FALSE(world.SetHingeMotor(id, {}));
    int tick = 0;
    ASSERT_EQ(world.Advance(4. / 64, [&](float) {
        if (++tick == 2) EXPECT_TRUE(world.ApplyImpulse(b, {0, -5, 0}));
    }), 4);
    ASSERT_EQ(world.JointBreaks().size(), 1u);
    auto event = world.JointBreaks().front();
    EXPECT_EQ(event.step, 2u);
    EXPECT_EQ(event.id, id);
    EXPECT_EQ(event.state.b, b);
    EXPECT_GT(event.force, 100.f);
    EXPECT_FALSE(world.GetJoint(id));
    world.Step();
    EXPECT_TRUE(world.JointBreaks().empty());
    auto hinge = world.AddHingeJoint(a, b, {.motor = {MotorMode::Velocity, 2, 12}, .breakTorque = .1f});
    ASSERT_NE(hinge, JointId::Invalid);
    world.Step();
    ASSERT_EQ(world.JointBreaks().size(), 1u);
    EXPECT_GT(world.JointBreaks()[0].torque, .1f);
}

TEST(PhysicsJoints, ChainSleepsAsAGroupAndDetachesWithoutCrossingStaticSupport)
{
    RigidBodyWorld world({.capacity = 8});
    const auto a = Particle(world, {}, BodyType::Static);
    const auto b = Particle(world, {0, -1, 0});
    const auto c = Particle(world, {0, -2, 0});
    const auto d = Particle(world, {2, -1, 0});
    const auto ab = world.AddDistanceJoint(a, b, {{}, {0, -1, 0}, 1, 1});
    const auto bc = world.AddDistanceJoint(b, c, {{0, -1, 0}, {0, -2, 0}, 1, 1});
    const auto ad = world.AddDistanceJoint(a, d, {{2, 0, 0}, {2, -1, 0}, 1, 1});
    ASSERT_TRUE(world.SleepBody(c));
    EXPECT_TRUE(world.GetBody(b)->asleep);
    EXPECT_FALSE(world.GetBody(d)->asleep);
    EXPECT_TRUE(world.WakeBody(b));
    EXPECT_FALSE(world.GetBody(c)->asleep);
    for (int i = 0; i < 180; ++i) world.Step();
    EXPECT_NEAR(world.GetJoint(bc)->value, 1.f, .02f);
    ASSERT_TRUE(world.SleepBody(b));
    ASSERT_TRUE(world.RemoveBody(b));
    EXPECT_FALSE(world.GetJoint(ab));
    EXPECT_FALSE(world.GetJoint(bc));
    EXPECT_TRUE(world.GetJoint(ad));
    EXPECT_FALSE(world.GetBody(c)->asleep);
    for (int i = 0; i < 20; ++i) world.Step();
    EXPECT_LT(world.GetBody(c)->position.y, -2.3f);
    EXPECT_TRUE(world.GetBody(d)->asleep);
    EXPECT_TRUE(world.SetTransform(a, {0, 1, 0}, Quat::Identity()));
    EXPECT_FALSE(world.GetBody(d)->asleep);
}

TEST(PhysicsJoints, ManualSleepIsAtomicAndSlackedTetherLimitsExtension)
{
    RigidBodyWorld world({.capacity = 4, .gravity = 0});
    const auto a = Particle(world, {});
    const auto b = Particle(world, {1, 0, 0}, BodyType::Dynamic, false);
    auto id = world.AddDistanceJoint(a, b, {{}, {1, 0, 0}, 0, 2});
    EXPECT_FALSE(world.SleepBody(a));
    EXPECT_FALSE(world.GetBody(a)->asleep);
    ASSERT_TRUE(world.ApplyImpulse(b, {4, 0, 0}));
    for (int i = 0; i < 60; ++i) world.Step();
    EXPECT_NEAR(world.GetJoint(id)->value, 2, .02f);
}
TEST(PhysicsJoints, RemovingOneTowerSupportLeavesTheOtherTowerSleeping)
{
    RigidBodyWorld world({.capacity = 12});
    const auto box = [&](float x, float y, BodyType type) {
        RigidBodyDesc d;
        d.type = type;
        d.position = {x, y, 0};
        d.shape = CollisionShape::Box(.5f, .5f, .5f);
        d.restitution = 0;
        return world.AddBody(d);
    };
    const auto support = box(-3, 0, BodyType::Static);
    box(3, 0, BodyType::Static);
    box(-3, 1, BodyType::Dynamic);
    box(3, 1, BodyType::Dynamic);
    const auto left = box(-3, 2, BodyType::Dynamic);
    const auto right = box(3, 2, BodyType::Dynamic);
    for (int i = 0; i < 240; ++i) world.Step();
    ASSERT_TRUE(world.GetBody(left)->asleep);
    ASSERT_TRUE(world.GetBody(right)->asleep);
    ASSERT_TRUE(world.RemoveBody(support));
    for (int i = 0; i < 30; ++i) world.Step();
    EXPECT_LT(world.GetBody(left)->position.y, 1.4f);
    EXPECT_TRUE(world.GetBody(right)->asleep);
}
} // namespace
} // namespace SagaEngine::Physics
