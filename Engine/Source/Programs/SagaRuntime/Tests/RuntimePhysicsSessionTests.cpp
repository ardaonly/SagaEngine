// SPDX-License-Identifier: MPL-2.0

#include "RuntimePhysicsSession.h"
#include "RuntimeScriptSession.h"

#include <SagaRuntime/Play/RuntimePlayContracts.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <vector>

namespace
{
namespace Play = SagaRuntime::Play;
using SagaRuntimeApp::RuntimePhysicsSession;
using SagaRuntimeApp::RuntimeWorld;

constexpr double kStep = 1.0 / 60.0;

Play::RuntimeSceneEntity Floor()
{
    Play::RuntimeSceneEntity floor;
    floor.entityId = "floor";
    floor.transform.position = {0.0, -0.5, 0.0};
    floor.collider.emplace().size = {20.0, 1.0, 20.0};
    return floor;
}

Play::RuntimeSceneEntity Crate(std::string id, double height)
{
    Play::RuntimeSceneEntity crate;
    crate.entityId = std::move(id);
    crate.transform.position = {0.0, height, 0.0};
    crate.collider.emplace();
    crate.rigidBody.emplace();
    return crate;
}

double Height(const RuntimeWorld& world, std::string_view id)
{
    const auto position = world.Script().GetPosition(world.Handle(id));
    return position.Succeeded() ? position.position.y : NAN;
}

void Simulate(RuntimePhysicsSession& physics, double seconds)
{
    for (double time = 0.0; time < seconds; time += kStep) physics.Tick(kStep);
}

bool Contains(const std::vector<SagaEngine::Scripting::ScriptEntityHandle>& handles,
    SagaEngine::Scripting::ScriptEntityHandle wanted)
{
    return std::any_of(handles.begin(), handles.end(),
        [wanted](const auto& handle) { return handle.value == wanted.value; });
}
} // namespace

TEST(RuntimePhysicsSessionTests, DynamicCrateFallsAndRestsOnStaticFloor)
{
    Play::RuntimeSceneArtifact scene;
    scene.entities = {Floor(), Crate("crate", 3.0)};
    RuntimeWorld world(scene);
    RuntimePhysicsSession physics(world);
    Simulate(physics, 3.0);
    EXPECT_EQ(physics.BodyCount(), 2u);
    EXPECT_NEAR(Height(world, "crate"), 0.5, 0.03);
    EXPECT_NEAR(Height(world, "floor"), -0.5, 1e-6);
}

TEST(RuntimePhysicsSessionTests, OnlyLiveRootsAreSimulatedAfterReparenting)
{
    Play::RuntimeSceneArtifact scene;
    auto crate = Crate("crate", 3.0);
    crate.parentEntityId = "floor";
    scene.entities = {crate, Floor()};
    RuntimeWorld world(scene);
    RuntimePhysicsSession physics(world);
    const auto handle = world.Handle("crate");
    physics.Tick(kStep);
    EXPECT_EQ(physics.BodyCount(), 1u);
    EXPECT_FLOAT_EQ(world.WorldTransforms().at(0).position.y, 2.5f);
    ASSERT_TRUE(world.Script().ClearParent(handle, SagaEngine::ECS::ReparentMode::KeepWorld));
    EXPECT_DOUBLE_EQ(Height(world, "crate"), 2.5);
    physics.Tick(kStep);
    EXPECT_EQ(physics.BodyCount(), 2u);
    ASSERT_TRUE(world.Script().SetParent(handle, world.Handle("floor")));
    physics.Tick(kStep);
    EXPECT_EQ(physics.BodyCount(), 1u);
}

TEST(RuntimePhysicsSessionTests, ScriptMovesAndCommandsReachTheBody)
{
    Play::RuntimeSceneArtifact scene;
    scene.entities = {Floor(), Crate("crate", 0.5)};
    RuntimeWorld world(scene);
    RuntimePhysicsSession physics(world);
    Simulate(physics, 0.5);

    // A script teleport is taken as the new position, not undone.
    ASSERT_TRUE(world.Script().SetPosition(world.Handle("crate"), {4.0F, 5.0F, 0.0F}).Succeeded());
    physics.Tick(kStep);
    EXPECT_GT(Height(world, "crate"), 4.9);

    Simulate(physics, 3.0);
    ASSERT_TRUE(physics.AddImpulse("crate", {0.0F, 5.0F, 0.0F}));
    physics.Tick(kStep);
    const auto velocity = physics.GetVelocity("crate");
    ASSERT_TRUE(velocity.has_value());
    EXPECT_GT(velocity->y, 4.0F);
    EXPECT_FALSE(physics.AddImpulse("missing", {0.0F, 1.0F, 0.0F}));
}

TEST(RuntimePhysicsSessionTests, RaycastNamesTheEntityAndSkipsTheCaller)
{
    Play::RuntimeSceneArtifact scene;
    scene.entities = {Floor(), Crate("crate", 0.5)};
    RuntimeWorld world(scene);
    RuntimePhysicsSession physics(world);
    physics.Tick(kStep);

    const auto first = physics.Raycast({0.0F, 5.0F, 0.0F}, {0.0F, -1.0F, 0.0F}, 10.0F);
    ASSERT_TRUE(first.has_value());
    EXPECT_EQ(first->entityId, "crate");
    EXPECT_NEAR(first->distance, 4.0F, 0.05F);

    const auto skipping = physics.Raycast({0.0F, 5.0F, 0.0F}, {0.0F, -1.0F, 0.0F}, 10.0F, "crate");
    ASSERT_TRUE(skipping.has_value());
    EXPECT_EQ(skipping->entityId, "floor");
    EXPECT_NEAR(skipping->normal.y, 1.0F, 1e-4F);
}

TEST(RuntimePhysicsSessionTests, DisabledDestroyedAndTriggerEntitiesDoNotBlock)
{
    Play::RuntimeSceneArtifact scene;
    auto zone = Crate("zone", 2.0);
    zone.rigidBody.reset();
    zone.collider->isTrigger = true;
    scene.entities = {Floor(), Crate("crate", 4.0), zone};
    RuntimeWorld world(scene);
    RuntimePhysicsSession physics(world);
    Simulate(physics, 3.0);
    EXPECT_NEAR(Height(world, "crate"), 0.5, 0.03);  // fell through the trigger

    ASSERT_TRUE(world.Script().SetActive(world.Handle("floor"), false).Succeeded());
    Simulate(physics, 0.5);
    EXPECT_LT(Height(world, "crate"), 0.0);
    ASSERT_TRUE(world.Script().DestroyEntity(world.Handle("crate")).Succeeded());
    physics.Tick(kStep);
    EXPECT_EQ(physics.BodyCount(), 1u);  // only the trigger remains
}

TEST(RuntimePhysicsSessionTests, KinematicPlatformCarriesItsVelocityIntoContacts)
{
    Play::RuntimeSceneArtifact scene;
    auto pusher = Crate("pusher", 0.5);
    pusher.transform.position = {-2.0, 0.5, 0.0};
    pusher.rigidBody->bodyType = "Kinematic";
    scene.entities = {Floor(), Crate("crate", 0.5), pusher};
    RuntimeWorld world(scene);
    RuntimePhysicsSession physics(world);
    Simulate(physics, 0.5);
    const auto pusherHandle = world.Handle("pusher");
    for (int tick = 0; tick < 120; ++tick)
    {
        const auto x = -2.0F + 3.0F * static_cast<float>(tick + 1) / 120.0F;
        ASSERT_TRUE(world.Script().SetPosition(pusherHandle, {x, 0.5F, 0.0F}).Succeeded());
        physics.Tick(kStep);
    }
    const auto crate = world.Script().GetPosition(world.Handle("crate"));
    ASSERT_TRUE(crate.Succeeded());
    EXPECT_GT(crate.position.x, 1.5F);  // pushed ahead of the pusher at x = 1
    EXPECT_NEAR(Height(world, "pusher"), 0.5, 1e-6);
}

TEST(RuntimePhysicsSessionTests, ResetDropsVelocitiesAndRebuildsFromTheScene)
{
    Play::RuntimeSceneArtifact scene;
    scene.entities = {Floor(), Crate("crate", 0.5)};
    RuntimeWorld world(scene);
    RuntimePhysicsSession physics(world);
    physics.Tick(kStep);
    ASSERT_TRUE(physics.SetVelocity("crate", {3.0F, 0.0F, 0.0F}));
    physics.Reset();
    EXPECT_EQ(physics.BodyCount(), 0u);
    physics.Tick(kStep);
    EXPECT_EQ(physics.BodyCount(), 2u);
    const auto velocity = physics.GetVelocity("crate");
    ASSERT_TRUE(velocity.has_value());
    EXPECT_NEAR(velocity->x, 0.0F, 0.05F);  // the 3 m/s is gone; only settling jitter is left
}

TEST(RuntimePhysicsSessionTests, ScriptCapsuleClimbsStepsWithSmallFixedMoves)
{
    auto stair = Floor();
    stair.entityId = "step";
    stair.collider->size = {3.0,0.25,4.0};
    stair.transform.position = {2.5,0.125,0};
    Play::RuntimeSceneEntity walker;
    walker.entityId = "walker";
    walker.transform.position = {0,0.91,0};
    Play::RuntimeSceneArtifact scene;
    scene.entities = {Floor(),stair,walker};
    RuntimeWorld world(scene);
    RuntimePhysicsSession physics(world);
    const auto handle = world.Handle("walker");
    for (int i = 0; i < 40; ++i)
    {
        physics.Tick(kStep);
        const auto move = world.Script().MoveCharacter(handle,{0.05F,-0.01F,0});
        EXPECT_TRUE(move.grounded) << i;
    }
    EXPECT_NEAR(world.Script().GetPosition(handle).position.x,2,0.03);
    EXPECT_NEAR(Height(world,"walker"),1.16,0.02);
}

TEST(RuntimePhysicsSessionTests, ScriptRiderWithoutColliderFollowsPlatformOnceAndResetDetaches)
{
    auto platform = Floor();
    platform.rigidBody.emplace().bodyType = "Kinematic";
    Play::RuntimeSceneEntity rider;
    rider.entityId = "rider";
    rider.transform.position = {0,0.91,0};
    Play::RuntimeSceneArtifact scene;
    scene.entities = {platform,rider};
    RuntimeWorld world(scene);
    RuntimePhysicsSession physics(world);
    const auto handle = world.Handle("rider");
    const auto floor = world.Handle("floor");
    physics.Tick(kStep);
    ASSERT_TRUE(world.Script().MoveCharacter(handle,{}).grounded);
    ASSERT_TRUE(world.Script().SetPosition(floor,{1,-0.25F,0}).Succeeded());
    physics.Tick(kStep);
    for (int i = 0; i < 2; ++i)
    {
        const auto move = world.Script().MoveCharacter(handle,{});
        EXPECT_TRUE(move.grounded);
        EXPECT_NEAR(move.position.x,1,0.001);
        EXPECT_NEAR(move.position.y,1.16,0.002);
    }
    physics.Reset();
    ASSERT_TRUE(world.Script().SetPosition(floor,{2,-0.25F,0}).Succeeded());
    physics.Tick(kStep);
    EXPECT_NEAR(world.Script().MoveCharacter(handle,{}).position.x,1,0.001);
}

TEST(RuntimePhysicsSessionTests, ScriptReportsCrushOnlyWhileLiftPinsTheRider)
{
    auto platform = Floor();
    platform.rigidBody.emplace().bodyType = "Kinematic";
    auto roof = Floor();
    roof.entityId = "roof";
    roof.transform.position = {0,2.30,0};
    roof.collider->size = {4,0.10,4};
    Play::RuntimeSceneEntity rider;
    rider.entityId = "rider";
    rider.transform.position = {0,0.91,0};
    Play::RuntimeSceneArtifact scene;
    scene.entities = {platform,roof,rider};
    RuntimeWorld world(scene);
    RuntimePhysicsSession physics(world);
    const auto handle = world.Handle("rider");
    const auto floor = world.Handle("floor");
    physics.Tick(kStep);
    ASSERT_TRUE(world.Script().MoveCharacter(handle,{}).grounded);
    ASSERT_TRUE(world.Script().SetPosition(floor,{0,0.50F,0}).Succeeded());
    physics.Tick(kStep);
    for (int i = 0; i < 2; ++i)
    {
        const auto pinned = world.Script().MoveCharacter(handle,{0,-0.01F,0});
        ASSERT_TRUE(pinned.Succeeded());
        EXPECT_TRUE(pinned.crushed);
        EXPECT_TRUE(pinned.hitCeiling);
        EXPECT_NEAR(Height(world,"rider"),1.34,0.011);
    }
    ASSERT_TRUE(world.Script().SetPosition(floor,{0,-0.50F,0}).Succeeded());
    physics.Tick(kStep);
    const auto released = world.Script().MoveCharacter(handle,{});
    EXPECT_FALSE(released.crushed);
    EXPECT_TRUE(released.grounded);
    EXPECT_NEAR(released.position.y,0.91,0.011);
}

// ── com.saga.physics: body settings, overlap, force at a point ────────────

TEST(RuntimePhysicsSessionTests, BodySettingsFloatFreezeAndGround)
{
    namespace Scripting = SagaEngine::Scripting;
    Play::RuntimeSceneArtifact scene;
    scene.entities = {Floor(), Crate("crate", 3.0), Crate("still", 6.0)};
    RuntimeWorld world(scene);
    RuntimePhysicsSession physics(world);
    physics.Tick(kStep);
    const auto crate = world.Handle("crate");
    const auto still = world.Handle("still");
    const double crate_start = Height(world, "crate");
    const double still_start = Height(world, "still");

    // Off, gravity holds the crate where it is; the static floor takes no settings.
    ASSERT_TRUE(physics.SetVector(crate, Scripting::ScriptPhysicsVector::Velocity, {}));
    ASSERT_TRUE(physics.SetBodySetting(crate, Scripting::ScriptBodySetting::GravityScale, 0.0));
    EXPECT_FALSE(physics.SetBodySetting(world.Handle("floor"), Scripting::ScriptBodySetting::GravityScale, 0.0));
    EXPECT_FALSE(physics.SetBodySetting(crate, Scripting::ScriptBodySetting::Mass, 3.0));
    ASSERT_TRUE(physics.SetBodySetting(still, Scripting::ScriptBodySetting::Frozen, 1.0));
    Simulate(physics, 1.0);
    EXPECT_NEAR(Height(world, "crate"), crate_start, 1e-3);
    EXPECT_NEAR(Height(world, "still"), still_start, 1e-3);
    EXPECT_EQ(physics.GetBodySetting(still, Scripting::ScriptBodySetting::Frozen), 1.0);
    EXPECT_GT(physics.GetBodySetting(still, Scripting::ScriptBodySetting::Mass).value_or(0.0), 0.0);
    EXPECT_EQ(physics.GetBodySetting(crate, Scripting::ScriptBodySetting::Grounded), 0.0);

    // Settings survive the body being rebuilt by the freeze.
    ASSERT_TRUE(physics.SetBodySetting(crate, Scripting::ScriptBodySetting::GravityScale, 1.0));
    ASSERT_TRUE(physics.SetBodySetting(still, Scripting::ScriptBodySetting::Frozen, 0.0));
    Simulate(physics, 3.0);
    EXPECT_NEAR(Height(world, "crate"), 0.5, 0.05);
    EXPECT_GT(Height(world, "still"), 1.0);
    EXPECT_LT(Height(world, "still"), 6.0);
    EXPECT_EQ(physics.GetBodySetting(crate, Scripting::ScriptBodySetting::Grounded), 1.0);

    // Asleep stops the body until it is woken.
    ASSERT_TRUE(physics.SetBodySetting(crate, Scripting::ScriptBodySetting::Asleep, 1.0));
    EXPECT_EQ(physics.GetBodySetting(crate, Scripting::ScriptBodySetting::Asleep), 1.0);
    ASSERT_TRUE(physics.SetBodySetting(crate, Scripting::ScriptBodySetting::Asleep, 0.0));
    EXPECT_EQ(physics.GetBodySetting(crate, Scripting::ScriptBodySetting::Asleep), 0.0);
    EXPECT_FALSE(physics.SetBodySetting(crate, Scripting::ScriptBodySetting::Asleep, 0.5));
}

TEST(RuntimePhysicsSessionTests, LayersDecideWhatCollidesAndWhatQueriesSee)
{
    namespace Scripting = SagaEngine::Scripting;
    Play::RuntimeSceneArtifact scene;
    scene.entities = {Floor(), Crate("ghost", 3.0)};
    RuntimeWorld world(scene);
    RuntimePhysicsSession physics(world);
    physics.Tick(kStep);
    const auto ghost = world.Handle("ghost");
    ASSERT_TRUE(physics.SetBodySetting(ghost, Scripting::ScriptBodySetting::Layers, 4.0));
    ASSERT_TRUE(physics.SetBodySetting(ghost, Scripting::ScriptBodySetting::CollidesWith, 0.0));
    EXPECT_FALSE(physics.SetBodySetting(ghost, Scripting::ScriptBodySetting::Layers, -1.0));
    EXPECT_EQ(physics.GetBodySetting(ghost, Scripting::ScriptBodySetting::Layers), 4.0);

    const auto seen = physics.RaycastLayers({0.0F, 5.0F, 0.0F}, {0.0F, -1.0F, 0.0F}, 10.0F, {}, 4U);
    ASSERT_TRUE(seen.has_value());
    EXPECT_EQ(seen->entity.value, ghost.value);
    const auto passed = physics.RaycastLayers({0.0F, 5.0F, 0.0F}, {0.0F, -1.0F, 0.0F}, 10.0F, {}, ~4U);
    ASSERT_TRUE(passed.has_value());
    EXPECT_EQ(passed->entity.value, world.Handle("floor").value);

    // Colliding with no layer, it falls through the floor.
    Simulate(physics, 2.0);
    EXPECT_LT(Height(world, "ghost"), -1.0);
}

TEST(RuntimePhysicsSessionTests, OverlapSphereAndForceAtAPoint)
{
    namespace Scripting = SagaEngine::Scripting;
    Play::RuntimeSceneArtifact scene;
    auto left = Crate("left", 0.5);
    left.transform.position = {-1.5, 0.5, 0.0};
    auto right = Crate("right", 0.5);
    right.transform.position = {1.5, 0.5, 0.0};
    auto far = Crate("far", 0.5);
    far.transform.position = {20.0, 0.5, 0.0};
    scene.entities = {Floor(), left, right, far};
    RuntimeWorld world(scene);
    RuntimePhysicsSession physics(world);
    physics.Tick(kStep);

    const auto found = physics.OverlapSphere({0.0F, 0.5F, 0.0F}, 2.5F, ~0U, world.Handle("left"));
    ASSERT_TRUE(found.has_value());
    // The floor is in reach too; the ignored left crate and the far one are not.
    EXPECT_TRUE(Contains(*found, world.Handle("right")));
    EXPECT_TRUE(Contains(*found, world.Handle("floor")));
    EXPECT_FALSE(Contains(*found, world.Handle("left")));
    EXPECT_FALSE(Contains(*found, world.Handle("far")));

    // Pushed sideways at its top, a crate turns as well as moves.
    const auto right_handle = world.Handle("right");
    ASSERT_TRUE(physics.ApplyForceAtPoint(right_handle, Scripting::ScriptForceMode::Impulse,
        {2.0F, 0.0F, 0.0F}, {1.5F, 0.95F, 0.0F}));
    EXPECT_FALSE(physics.ApplyForceAtPoint(right_handle, Scripting::ScriptForceMode::Torque,
        {2.0F, 0.0F, 0.0F}, {1.5F, 0.95F, 0.0F}));
    physics.Tick(kStep);
    const auto spin = physics.GetVector(right_handle, Scripting::ScriptPhysicsVector::AngularVelocity);
    ASSERT_TRUE(spin.has_value());
    EXPECT_GT(std::abs(spin->z), 0.1F);
}

TEST(RuntimePhysicsSessionTests, TwoDimensionalScenesKeepBodiesOnTheirPlane)
{
    Play::RuntimeSceneArtifact scene;
    scene.twoDimensional = true;
    scene.entities = {Floor(), Crate("crate", 3.0)};
    RuntimeWorld world(scene);
    RuntimePhysicsSession physics(world);
    physics.Tick(kStep);
    // A push into depth and a tumble are taken back on the next step.
    ASSERT_TRUE(physics.SetVelocity("crate", {1.0F, 0.0F, 4.0F}));
    ASSERT_TRUE(physics.SetAngularVelocity("crate", {3.0F, 2.0F, 1.0F}));
    Simulate(physics, 2.0);
    const auto position = world.Script().GetPosition(world.Handle("crate"));
    ASSERT_TRUE(position.Succeeded());
    EXPECT_NEAR(position.position.z, 0.0F, 1.0e-5F);
    EXPECT_GT(position.position.x, 0.1F);
    const auto rotation = world.Script().GetRotation(world.Handle("crate"));
    ASSERT_TRUE(rotation.Succeeded());
    EXPECT_NEAR(rotation.rotation.x, 0.0F, 1.0e-6F);
    EXPECT_NEAR(rotation.rotation.y, 0.0F, 1.0e-6F);

    // A character walks left, right, up and down, never into depth.
    Play::RuntimeSceneEntity walker;
    walker.entityId = "walker";
    walker.transform.position = {-3.0, 1.0, 0.0};
    scene.entities.push_back(walker);
    RuntimeWorld flat(scene);
    RuntimePhysicsSession walking(flat);
    walking.Tick(kStep);
    const auto moved = walking.MoveCharacter(flat.Handle("walker"), {-3.0F, 1.0F, 0.0F}, {0.5F, 0.0F, 2.0F});
    ASSERT_TRUE(moved.has_value());
    EXPECT_NEAR(moved->position.x, -2.5F, 1.0e-3F);
    EXPECT_FLOAT_EQ(moved->position.z, 0.0F);
}

TEST(RuntimePhysicsSessionTests, TwoDimensionalScenesHaveOneWayPlatformsPolygonsAndEdges)
{
    Play::RuntimeSceneArtifact scene;
    scene.twoDimensional = true;
    // A slope made of an edge, a one-way ledge above it and a wedge.
    Play::RuntimeSceneEntity slope;
    slope.entityId = "slope";
    auto& line = slope.collider.emplace();
    line.shape = "Edge";
    line.points = {{-10.0, 0.0}, {10.0, 0.0}};
    Play::RuntimeSceneEntity ledge;
    ledge.entityId = "ledge";
    ledge.transform.position = {0.0, 2.0, 0.0};
    auto& board = ledge.collider.emplace();
    board.size = {6.0, 0.2, 1.0};
    board.oneWay = true;
    Play::RuntimeSceneEntity wedge = Crate("wedge", 5.0);
    wedge.transform.position[0] = 4.0;
    wedge.collider->shape = "Polygon";
    wedge.collider->points = {{-0.5, -0.5}, {0.5, -0.5}, {0.0, 0.5}};
    // Thrown up from under the ledge.
    Play::RuntimeSceneEntity ball = Crate("ball", 0.5);
    ball.collider->shape = "Sphere";
    ball.collider->size = {0.5, 0.5, 0.5};
    scene.entities = {slope, ledge, wedge, ball};
    RuntimeWorld world(scene);
    RuntimePhysicsSession physics(world);
    physics.Tick(kStep);
    EXPECT_EQ(physics.BodyCount(), 4u);
    ASSERT_TRUE(physics.SetVelocity("ball", {0.0F, 12.0F, 0.0F}));
    double highest = 0.0;
    for (int i = 0; i < 90; ++i)
    {
        physics.Tick(kStep);
        highest = std::max(highest, Height(world, "ball"));
    }
    // It went up through the ledge and came down onto it.
    EXPECT_GT(highest, 3.0);
    Simulate(physics, 2.0);
    EXPECT_NEAR(Height(world, "ball"), 2.1 + 0.25, 0.05);
    EXPECT_TRUE(Contains(physics.Touching(world.Handle("ball")), world.Handle("ledge")));
    // The wedge lands on the edge on its flat side.
    EXPECT_NEAR(Height(world, "wedge"), 0.5, 0.05);
    const auto grounded = physics.GetBodySetting(world.Handle("wedge"),
        SagaEngine::Scripting::ScriptBodySetting::Grounded);
    ASSERT_TRUE(grounded.has_value());
    EXPECT_EQ(*grounded, 1.0);
}

TEST(RuntimePhysicsSessionTests, TwoDimensionalCharactersStandOnOneWayLedgesAndRideTheirBodies)
{
    Play::RuntimeSceneArtifact scene;
    scene.twoDimensional = true;
    Play::RuntimeSceneEntity ledge;
    ledge.entityId = "ledge";
    ledge.transform.position = {0.0, 2.0, 0.0};
    auto& board = ledge.collider.emplace();
    board.size = {6.0, 0.2, 1.0};
    board.oneWay = true;
    Play::RuntimeSceneEntity hero;
    hero.entityId = "hero";
    hero.transform.position = {0.0, 0.0, 1.5};
    auto& body = hero.collider.emplace();
    body.shape = "Capsule";
    body.size = {0.6, 1.4, 0.6};
    scene.entities = {Floor(), ledge, hero};
    RuntimeWorld world(scene);
    RuntimePhysicsSession physics(world);
    physics.Tick(kStep);
    const auto handle = world.Handle("hero");
    SagaEngine::Scripting::ScriptVector3 at{0.0F, 0.71F, 1.5F};
    // Jumps up through the ledge, then falls back onto it.
    for (int i = 0; i < 20; ++i)
    {
        const auto move = physics.MoveCharacter(handle, at, {0.0F, 0.15F, 0.0F});
        ASSERT_TRUE(move.has_value());
        at = move->position;
    }
    std::optional<SagaEngine::Scripting::ISagaScriptPhysicsPort::CharacterMove> move;
    for (int i = 0; i < 40; ++i)
    {
        move = physics.MoveCharacter(handle, at, {0.0F, -0.1F, 0.0F});
        ASSERT_TRUE(move.has_value());
        at = move->position;
    }
    EXPECT_NEAR(at.y, 2.1F + 0.7F, 0.03F);
    EXPECT_TRUE(move->grounded);
    // Depth stays as the scene has it.
    EXPECT_FLOAT_EQ(at.z, 1.5F);
}

TEST(RuntimePhysicsSessionTests, TwoDimensionalJointsHangSwingAndBreak)
{
    Play::RuntimeSceneArtifact scene;
    scene.twoDimensional = true;
    // A lamp hangs on a 1 m chain from a fixed hook; a sign hangs from a
    // beam that is too weak for it.
    auto lamp = Crate("lamp", 2.0);
    lamp.collider->size = {0.4, 0.4, 0.4};
    auto& chain = lamp.joints2D.emplace_back();
    chain.joint = "Distance";
    chain.connectedAnchor = {0.0, 1.0};
    auto beam = Floor();
    beam.entityId = "beam";
    beam.transform.position = {10.0, 3.0, 0.0};
    beam.collider->size = {2.0, 0.2, 1.0};
    auto sign = Crate("sign", 2.0);
    sign.transform.position = {10.0, 2.0, 0.0};
    sign.rigidBody->mass = 100.0;
    auto& hook = sign.joints2D.emplace_back();
    hook.connectedEntityId = "beam";
    hook.anchor = {0.0, 0.9};
    hook.breakForce = 50.0;
    scene.entities = {lamp, beam, sign};
    RuntimeWorld world(scene);
    RuntimePhysicsSession physics(world);
    // Accessing the body builds the joints without stepping. The first
    // gravity step can already break the 50 N hook under the 100 kg sign.
    ASSERT_TRUE(physics.SetVelocity("lamp", {2.0F, 0.0F, 0.0F}));
    EXPECT_EQ(physics.JointCount(), 2u);
    Simulate(physics, 1.0);
    const auto at = world.Script().GetPosition(world.Handle("lamp"));
    ASSERT_TRUE(at.Succeeded());
    EXPECT_NEAR(std::hypot(at.position.x, at.position.y - 3.0F), 1.0F, 0.03F) << "the chain keeps the lamp 1 m away";
    EXPECT_EQ(physics.JointCount(), 1u) << "the sign pulled its hook off";
    EXPECT_LT(Height(world, "sign"), 1.0);

    // A new start makes every joint again.
    physics.Reset();
    RuntimeWorld again(scene);
    RuntimePhysicsSession restarted(again);
    ASSERT_TRUE(restarted.GetVelocity("sign").has_value());
    EXPECT_EQ(restarted.JointCount(), 2u);
    Simulate(restarted, 1.0);
    EXPECT_EQ(restarted.JointCount(), 1u);
}
