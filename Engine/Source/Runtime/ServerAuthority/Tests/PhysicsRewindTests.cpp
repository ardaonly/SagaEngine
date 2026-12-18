// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/ECS/Components/TransformComponent.h"
#include "SagaEngine/Input/Commands/InputCommand.h"
#include "SagaEngine/ServerAuthority/Simulation/PhysicsAuthority.h"

#include <gtest/gtest.h>
#include <limits>

namespace SagaEngine::ServerAuthority::Simulation
{
namespace
{
using namespace Physics;
using Math::Vec3;
using Status = HistoricalRayStatus;

struct RewindTest : testing::Test
{
    static void SetUpTestSuite() { RegisterPhysicsReplication(); }

    ECS::WorldState world;
    PhysicsAuthority sim{world, {.capacity = 16, .gravity = 0, .tickRateHz = 64}};
    PhysicsBinding Spawn(Vec3 position, ClientId owner = 0, bool trigger = false,
                         std::uint32_t layer = 1)
    {
        const auto entity = world.CreateEntity();
        world.AddComponent<ECS::TransformComponent>(entity).transform.position = position;
        RigidBodyDesc d;
        d.type = owner ? BodyType::Dynamic : BodyType::Kinematic;
        d.shape = CollisionShape::Box(.5f, .5f, .5f);
        d.isTrigger = trigger;
        d.collisionLayer = layer;
        return sim.Attach(entity, d, owner).value();
    }
    PhysicsBinding source = Spawn({-4, 0, 0}, 11);
    PhysicsBinding target = Spawn({4, 0, 0});
    void Step() { ASSERT_EQ(sim.Step(sim.LastTick() + 1, 1. / 64), PhysicsTickResult::Advanced); }
    HistoricalRayResult Shot(std::uint64_t tick)
    {
        return sim.RaycastAt(11, source, tick, {1, 0, 0}, 20);
    }
};

TEST_F(RewindTest, CompletedPosesAreIndependentOfLiveWorld)
{
    ASSERT_TRUE(sim.ConfigureRayHistory(4, 8));
    Step();
    ASSERT_TRUE(sim.SetTarget(target, {4, 3, 0}, Math::Quat::Identity()));
    Step();
    const auto before = sim.State(target).value();
    const auto contacts = sim.Contacts().size();
    EXPECT_EQ(Shot(2).status, Status::Miss);
    const auto hit = Shot(1);
    ASSERT_EQ(hit.status, Status::Hit);
    EXPECT_EQ(hit.target, target);
    EXPECT_NEAR(hit.distance, 7.5f, .0001f);
    EXPECT_NEAR(hit.normal.x, -1.f, .0001f);
    EXPECT_EQ(sim.State(target)->position, before.position);
    EXPECT_EQ(sim.State(target)->velocity, before.velocity);
    EXPECT_EQ(sim.LastTick(), 2u);
    EXPECT_EQ(sim.Contacts().size(), contacts);
    EXPECT_FALSE(sim.Queries().Raycast(hit.origin, {1, 0, 0}, 20,
        {.ignoreBody = sim.QueryId(source).value()}).Hit());
}

TEST_F(RewindTest, ReconstructsOwnedOriginAfterMovement)
{
    ASSERT_TRUE(sim.ConfigureRayHistory(4, 8));
    Step();
    InputCommand cmd;
    cmd.sequence = 1;
    cmd.clientTick = 2;
    cmd.moveX = 1;
    ASSERT_TRUE(sim.QueueMove(11, source, cmd));
    Step();
    const auto old = Shot(1);
    const auto now = Shot(2);
    ASSERT_EQ(old.status, Status::Hit);
    ASSERT_EQ(now.status, Status::Hit);
    EXPECT_FLOAT_EQ(old.origin.x, -4.f);
    EXPECT_GT(now.origin.x, old.origin.x);
    EXPECT_EQ(now.origin, sim.State(source)->position);
    EXPECT_NEAR(old.distance - now.distance, now.origin.x - old.origin.x, .0001f);
}

TEST_F(RewindTest, NoFallbackAcrossRingWrapClockErrorsOrConfigurationChanges)
{
    Step();
    EXPECT_EQ(Shot(1).status, Status::Disabled);
    ASSERT_TRUE(sim.ConfigureRayHistory(2, 8));
    EXPECT_EQ(Shot(1).status, Status::IncompleteFrame);
    Step();
    EXPECT_EQ(sim.Step(2, 1. / 64), PhysicsTickResult::Duplicate);
    EXPECT_EQ(sim.Step(4, 1. / 64), PhysicsTickResult::Gap);
    EXPECT_EQ(sim.Step(3, 1. / 32), PhysicsTickResult::WrongDelta);
    EXPECT_EQ(Shot(3).status, Status::OutOfWindow);
    EXPECT_EQ(Shot(0).status, Status::OutOfWindow);
    EXPECT_FALSE(sim.ConfigureRayHistory(65, 1));
    EXPECT_FALSE(sim.ConfigureRayHistory(64, 65536));
    EXPECT_FALSE(sim.ConfigureRayHistory(1, 0));
    Step();
    EXPECT_EQ(Shot(2).status, Status::Hit);
    Step();
    EXPECT_EQ(Shot(2).status, Status::OutOfWindow);
    EXPECT_EQ(Shot(3).status, Status::Hit);
    EXPECT_TRUE(sim.ConfigureRayHistory(0, 0));
    EXPECT_EQ(Shot(4).status, Status::Disabled);
}

TEST_F(RewindTest, OnlyTheCurrentOwnerMayUseAnExistingSource)
{
    ASSERT_TRUE(sim.ConfigureRayHistory(4, 16));
    Step();
    EXPECT_EQ(sim.RaycastAt(12, source, 1, {1, 0, 0}, 10).status, Status::Unauthorized);
    EXPECT_EQ(sim.RaycastAt(11, target, 1, {1, 0, 0}, 10).status, Status::Unauthorized);
    EXPECT_EQ(sim.RaycastAt(11, source, 1, {}, 10).status, Status::InvalidRay);
    EXPECT_EQ(sim.RaycastAt(11, source, 1, {1, 0, 0},
        std::numeric_limits<float>::infinity()).status, Status::InvalidRay);
    EXPECT_EQ(sim.RaycastAt(11, source, 1, {2, 0, 0}, 7.5f).status, Status::Miss);
    ASSERT_TRUE(sim.Teleport(source, {-3, 0, 0}, Math::Quat::Identity()));
    EXPECT_EQ(Shot(1).status, Status::MissingSource);
    Step();
    EXPECT_NEAR(Shot(2).origin.x, -3.f, .0001f);
    ASSERT_TRUE(sim.Detach(source));
    EXPECT_EQ(Shot(2).status, Status::Unauthorized);
    source = Spawn({-3, 0, 0}, 11);
    EXPECT_EQ(Shot(2).status, Status::MissingSource);
}

TEST_F(RewindTest, RemovedCoverStillOccludesAndReattachmentCannotStealTheHit)
{
    ASSERT_TRUE(sim.ConfigureRayHistory(4, 16));
    Spawn({-2, 0, 0}, 0, true);
    const auto cover = Spawn({}, 0, false, 2);
    Step();
    EXPECT_EQ(Shot(1).target, cover);
    EXPECT_EQ(sim.RaycastAt(11, source, 1, {1, 0, 0}, 20, 1).target, target);
    ASSERT_TRUE(sim.Detach(cover));
    const auto replacement = sim.Attach(cover.entity, RigidBodyDesc{}).value();
    EXPECT_NE(cover.generation, replacement.generation);
    EXPECT_EQ(Shot(1).status, Status::RetiredBlocker);
    EXPECT_EQ(Shot(1).target, PhysicsBinding{});
    ASSERT_TRUE(sim.Detach(replacement));
    Step();
    EXPECT_EQ(Shot(2).target, target);
    EXPECT_EQ(Shot(1).status, Status::RetiredBlocker);
}

TEST_F(RewindTest, OverCapacityNeverDropsBlockersSilently)
{
    ASSERT_TRUE(sim.ConfigureRayHistory(3, 2));
    Step();
    const auto wall = Spawn({});
    Step();
    ASSERT_TRUE(sim.Detach(wall));
    Step();
    EXPECT_EQ(Shot(1).target, target);
    EXPECT_EQ(Shot(2).status, Status::IncompleteFrame);
    EXPECT_EQ(Shot(3).target, target);
}

TEST(RaycastFrameTest, ShapeLifetimeOffsetsInsideHitsAndLayerChanges)
{
    RigidBodyWorld world({.capacity = 8});
    RigidBodyDesc d;
    d.shape = CollisionShape::Sphere(1);
    d.shape.offset = {0, 2, 0};
    d.position = {1, 0, 0};
    const auto id = world.AddBody(d);
    const auto frame = world.CaptureRayFrame(1).value();
    ASSERT_EQ(frame.Origin(id).value(), d.position);
    const Vec3 center{1, 2, 0};
    const auto live = world.Raycast(center, {1, 0, 0}, 4);
    ASSERT_TRUE(live.Hit());
    ASSERT_TRUE(world.SetCollisionFilter(id, {2, ~0u}));
    ASSERT_TRUE(world.RemoveBody(id));
    const auto old = frame.Raycast(center, {1, 0, 0}, 4, {.mask = 1});
    EXPECT_EQ(old.body, id);
    EXPECT_EQ(old.distance, live.distance);
    EXPECT_EQ(old.normal, live.normal);
    EXPECT_FALSE(frame.Raycast(center, {1, 0, 0}, 4, {.mask = 2}).Hit());
}

TEST(RaycastFrameTest, EqualDistanceUsesStableBodyOrderAfterShapeReplacement)
{
    RigidBodyWorld world({.capacity = 2});
    RigidBodyDesc d;
    d.position = {4, 0, 0};
    d.shape = CollisionShape::Box(.5f, .5f, .5f);
    const auto first = world.AddBody(d);
    const auto second = world.AddBody(d);
    const auto frame = world.CaptureRayFrame(2).value();
    ASSERT_TRUE(world.SetShape(second, CollisionShape::Sphere(1)));
    EXPECT_EQ(world.Raycast({}, {1, 0, 0}, 10).body, second);
    EXPECT_EQ(frame.Raycast({}, {1, 0, 0}, 10).body, first);
    EXPECT_EQ(frame.Raycast({}, {1, 0, 0}, 10, {.ignoreBody = first}).body, second);
}

TEST(RaycastFrameTest, CookedMeshSurvivesTheSourceWorld)
{
    const auto frame = [] {
        RigidBodyWorld world({.capacity = 8});
        const Vec3 points[]{{-3, 0, -2}, {-3, 0, 2}, {3, 0, 2}, {3, 0, -2}};
        const std::uint32_t indices[]{0, 1, 2, 0, 2, 3};
        const auto mesh = ColliderAsset::Mesh(points, indices);
        RigidBodyDesc d;
        d.type = BodyType::Static;
        EXPECT_NE(world.AddAsset(d, mesh, mesh.Version()), BodyId::kInvalid);
        return world.CaptureRayFrame(1).value();
    }();
    const auto hit = frame.Raycast({1, 5, 0}, {0, -1, 0}, 10);
    ASSERT_TRUE(hit.Hit());
    EXPECT_NEAR(hit.distance, 5.f, .0001f);
    EXPECT_GT(hit.normal.y, .99f);
}
} // namespace
} // namespace SagaEngine::ServerAuthority::Simulation
