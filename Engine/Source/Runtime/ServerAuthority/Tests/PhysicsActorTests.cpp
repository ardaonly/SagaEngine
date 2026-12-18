// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/ServerAuthority/Simulation/PhysicsAuthority.h"
#include "SagaEngine/ECS/Components/TransformComponent.h"
#include <gtest/gtest.h>

namespace SagaEngine::ServerAuthority::Simulation
{
namespace
{
using namespace Physics;
using Math::Vec3;

class PhysicsActors : public testing::Test
{
protected:
    static void SetUpTestSuite() { RegisterPhysicsReplication(); }
    ECS::WorldState world;
    PhysicsAuthority sim{world, {.capacity = 24, .tickRateHz = 64}};

    ECS::EntityHandle At(Vec3 p)
    {
        const auto e = world.CreateEntity();
        world.AddComponent<ECS::TransformComponent>(e).transform.position = p;
        return e;
    }

    void Step()
    {
        ASSERT_EQ(sim.Step(sim.LastTick() + 1, 1. / 64), PhysicsTickResult::Advanced);
    }
};

TEST_F(PhysicsActors, TransferDiscardsAlreadyQueuedAndStaleInputsEvenOnReentry)
{
    RigidBodyDesc d;
    d.mass = 1200;
    d.shape = CollisionShape::Box(.85f, .25f, 1.8f);
    auto entity = At({0, 1, 0});
    auto car = sim.AttachVehicle(entity, d).value();
    const auto first = sim.SetDriver(car, 7);
    ASSERT_NE(first, 0u);
    DriveCommand cmd{first, 1, 42, {.throttle = .8f}};
    EXPECT_FALSE(sim.QueueDrive(8, car, cmd));
    EXPECT_TRUE(sim.QueueDrive(7, car, cmd));
    EXPECT_FALSE(sim.QueueDrive(7, car, cmd));
    const auto second = sim.SetDriver(car, 8);
    EXPECT_NE(first, second);
    EXPECT_FALSE(sim.QueueDrive(7, car, cmd));
    EXPECT_FALSE(sim.QueueDrive(8, car, cmd));
    Step();
    EXPECT_EQ(sim.Vehicle(car)->input, VehicleInput{});
    EXPECT_FALSE(sim.QueueDrive(8, car, {second, 1, 1, {}}));
    EXPECT_FALSE(sim.QueueDrive(8, car, {second, 3, 1, {}}));
    EXPECT_FALSE(sim.QueueDrive(8, car, {second, 2, 1, {.brake = 2}}));
    ASSERT_TRUE(sim.QueueDrive(8, car, {second, 2, 1, {.steering = .25f}}));
    Step();
    EXPECT_FLOAT_EQ(sim.Vehicle(car)->input.steering, .25f);
    EXPECT_FALSE(sim.QueueDrive(8, car, {second, 3, 1, {}}));
    Step();
    EXPECT_EQ(sim.Vehicle(car)->input, VehicleInput{});
    const auto third = sim.SetDriver(car, 7);
    cmd.tick = 4;
    EXPECT_FALSE(sim.QueueDrive(7, car, cmd));
    cmd.epoch = third;
    ASSERT_TRUE(sim.QueueDrive(7, car, cmd));
    sim.ReleaseDriver(7);
    EXPECT_FALSE(sim.QueueDrive(7, car, cmd));
    Step();
    EXPECT_EQ(sim.Vehicle(car)->input.brake, 1);
    ASSERT_TRUE(sim.Detach(car));
    auto replacement = sim.AttachVehicle(entity, d).value();
    EXPECT_FALSE(sim.QueueDrive(7, car, cmd));
    EXPECT_FALSE(sim.Vehicle(car));
    EXPECT_EQ(sim.SetDriver(car, 7), 0u);
    EXPECT_NE(car.generation, replacement.generation);
}

TEST_F(PhysicsActors, ArticulatedDropKeepsTheSkeletonTogetherAndCleansUp)
{
    RigidBodyDesc d;
    d.type = BodyType::Static;
    d.shape = CollisionShape::Box(10, .25f, 10);
    ASSERT_TRUE(sim.Attach(At({0, -.25f, 0}), d));
    auto doll = sim.SpawnRagdoll({0, 2, 0}, Math::Quat::FromAxisAngle({0, 0, 1}, .42f)).value();
    ASSERT_EQ(sim.Queries().BodyCount(), 12u);
    // Check translation before floor contact. After landing a bent limb can
    // push the pelvis back across its starting position.
    const auto centre = [&] {
        constexpr float mass[]{11, 17, 5, 3, 2, 3, 2, 8, 5, 8, 5};
        Vec3 sum{};
        for (std::size_t i = 0; i < doll.parts.size(); ++i)
            sum += sim.State(doll.parts[i])->position * mass[i];
        return sum / 69.f;
    };
    const auto start = centre();
    ASSERT_TRUE(sim.Impulse(doll[DollPart::Chest], {24, 0, 18}));
    for (int i = 0; i < 16; ++i) Step();
    EXPECT_NEAR((centre() - start).x, 24.f / 69 * .25f, .005f);
    EXPECT_NEAR((centre() - start).z, 18.f / 69 * .25f, .005f);
    for (int i = 16; i < 240; ++i) Step();
    const auto pelvis = sim.State(doll[DollPart::Pelvis]).value().position;
    EXPECT_LT(pelvis.y, 1.f);
    unsigned hinges{}, cones{};
    for (auto part : doll.parts)
    {
        const auto state = sim.State(part).value();
        EXPECT_TRUE(state.position.IsFinite());
        EXPECT_GT(state.position.y, .01f);
        EXPECT_LT((state.position - pelvis).Length(), 1.5f);
        EXPECT_FALSE(world.HasComponent<ReplicatedBody>(part.entity));
        if (part == doll[DollPart::Pelvis]) continue;
        const auto link = sim.Joint(part).value();
        EXPECT_FALSE(link.broken);
        EXPECT_GE(link.value, link.minimum - .15f);
        EXPECT_LE(link.value, link.maximum + .15f);
        if (link.kind == JointKind::Hinge) ++hinges;
        if (link.kind == JointKind::SwingTwist) ++cones;
    }
    EXPECT_EQ(hinges, 4u);
    EXPECT_EQ(cones, 6u);
    sim.DestroyRagdoll(doll);
    sim.DestroyRagdoll(doll);
    Step();
    EXPECT_EQ(sim.Queries().BodyCount(), 1u);
    for (auto part : doll.parts) EXPECT_FALSE(world.IsValid(part.entity));
}

TEST_F(PhysicsActors, PartialSpawnRollsBackAndLocalDollCannotPushServerBodies)
{
    ECS::WorldState local;
    PhysicsAuthority small(local, {.capacity = 6});
    EXPECT_FALSE(small.SpawnRagdoll({}));
    EXPECT_EQ(small.Queries().BodyCount(), 0u);
    EXPECT_FALSE(sim.SpawnRagdoll({}, {}, {1, 1}));
    ECS::WorldState effects;
    PhysicsAuthority cosmetic(effects, {.capacity = 16, .tickRateHz = 64});
    auto doll = cosmetic.SpawnRagdoll({0, 1, 0}).value();
    RigidBodyDesc d;
    d.gravityScale = 0;
    const auto body = sim.Attach(At({0, 1, 0}), d).value();
    ASSERT_TRUE(cosmetic.Impulse(doll[DollPart::Head], {35, 0, 0}));
    for (int i = 1; i <= 80; ++i)
    {
        ASSERT_EQ(cosmetic.Step(i, 1. / 64), PhysicsTickResult::Advanced);
        Step();
    }
    EXPECT_EQ(sim.State(body)->position, (Vec3{0, 1, 0}));
    EXPECT_EQ(sim.Queries().BodyCount(), 1u);
    EXPECT_TRUE(sim.Contacts().empty());
    EXPECT_FALSE(sim.State(doll[DollPart::Head]));
}
} // namespace
} // namespace SagaEngine::ServerAuthority::Simulation
