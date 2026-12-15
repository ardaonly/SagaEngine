// SPDX-License-Identifier: MPL-2.0
/// @file CharacterMotorTests.cpp
/// @brief A character stands on ground, slides along walls, walks up gentle
///        slopes, stops at steep ones and ignores triggers and itself.

#include "CharacterCrushCases.h"
#include "SagaEngine/Gameplay/CharacterMotor.h"

#include "SagaEngine/Physics/PhysicsWorld.h"

#include <gtest/gtest.h>

#include <cmath>
#include <memory>
#include <vector>

namespace
{

using SagaEngine::Gameplay::CharacterMoveSettings;
using SagaEngine::Gameplay::MoveCharacter;
using SagaEngine::Math::Quat;
using SagaEngine::Math::Vec3;
using namespace SagaEngine::Physics;

constexpr float kRadius = 0.4F;
constexpr float kHalf = 0.5F;  // Capsule: feet are kRadius + kHalf below the centre.
constexpr float kFeet = kRadius + kHalf;

CollisionShape Capsule() { return CollisionShape::Capsule(kRadius, kHalf); }

BodyId AddStatic(PhysicsWorld& world, CollisionShape shape, Vec3 position,
                 Quat rotation = Quat::Identity(), bool trigger = false)
{
    RigidBodyDesc desc;
    desc.type = BodyType::Static;
    desc.shape = shape;
    desc.position = position;
    desc.rotation = rotation;
    desc.isTrigger = trigger;
    return world.AddBody(desc);
}

/// A floor whose top is at y = 0.
void AddFloor(PhysicsWorld& world) { AddStatic(world, CollisionShape::Box(20, 0.5F, 20), {0, -0.5F, 0}); }

TEST(PhysicsQueryTests, ShapeCastFindsTheFirstBodyInTheWay)
{
    PhysicsWorld world;
    const auto nearWall = AddStatic(world, CollisionShape::Box(0.5F, 2, 2), {3, 0, 0});
    AddStatic(world, CollisionShape::Box(0.5F, 2, 2), {6, 0, 0});
    const auto hit = world.ShapeCast(CollisionShape::Sphere(0.5F), {0, 0, 0}, Quat::Identity(), {10, 0, 0});
    ASSERT_TRUE(hit.Hit());
    EXPECT_EQ(hit.body, nearWall);
    EXPECT_FALSE(hit.startsInside);
    EXPECT_NEAR(hit.fraction * 10.0F, 2.0F, 0.02F);
    EXPECT_NEAR(hit.normal.x, -1.0F, 0.02F);

    QueryFilter filter;
    filter.ignoreBody = nearWall;
    const auto past = world.ShapeCast(CollisionShape::Sphere(0.5F), {0, 0, 0}, Quat::Identity(), {10, 0, 0}, filter);
    ASSERT_TRUE(past.Hit());
    EXPECT_NE(past.body, nearWall);
    EXPECT_FALSE(world.ShapeCast(CollisionShape::Sphere(0.5F), {0, 0, 0}, Quat::Identity(), {1, 0, 0}).Hit());
}

TEST(PhysicsQueryTests, PenetrationsSayHowToGetOut)
{
    PhysicsWorld world;
    AddFloor(world);
    std::vector<Penetration> out;
    EXPECT_EQ(world.Penetrations(CollisionShape::Sphere(0.5F), {0, 0.3F, 0}, Quat::Identity(), out), 1U);
    ASSERT_EQ(out.size(), 1U);
    EXPECT_NEAR(out[0].normal.y, 1.0F, 0.02F);
    EXPECT_NEAR(out[0].depth, 0.2F, 0.02F);
    out.clear();
    EXPECT_EQ(world.Penetrations(CollisionShape::Sphere(0.5F), {0, 2, 0}, Quat::Identity(), out), 0U);
}

TEST(CharacterMotorTests, FallsOntoTheFloorAndStandsOnIt)
{
    PhysicsWorld world;
    AddFloor(world);
    const auto result = MoveCharacter(world, Capsule(), {0, 3, 0}, {0, -5, 0});
    EXPECT_TRUE(result.grounded);
    EXPECT_NEAR(result.position.y, kFeet, 0.03F);
    EXPECT_NEAR(result.groundNormal.y, 1.0F, 0.02F);

    const auto still = MoveCharacter(world, Capsule(), result.position, {0, 0, 0});
    EXPECT_TRUE(still.grounded);
    EXPECT_NEAR(still.position.y, result.position.y, 0.01F);

    const auto air = MoveCharacter(world, Capsule(), {0, 3, 0}, {0, -0.5F, 0});
    EXPECT_FALSE(air.grounded);
    EXPECT_NEAR(air.position.y, 2.5F, 1e-4F);
}

TEST(CharacterMotorTests, SlidesAlongAWallWithoutPassingIt)
{
    PhysicsWorld world;
    AddFloor(world);
    AddStatic(world, CollisionShape::Box(0.5F, 3, 20), {2, 3, 0});  // Wall face at x = 1.5.
    const Vec3 start{0, kFeet + 0.005F, 0};
    const auto result = MoveCharacter(world, Capsule(), start, {3, 0, 3});
    EXPECT_TRUE(result.hitWall);
    EXPECT_LE(result.position.x, 1.5F - kRadius + 0.01F);
    EXPECT_GT(result.position.x, 1.0F);
    EXPECT_GT(result.position.z, 2.5F);  // Kept moving along the wall.
    EXPECT_NEAR(result.position.y, start.y, 0.03F);  // Did not climb it.
}

TEST(CharacterMotorTests, WalksUpAGentleSlopeButNotASteepOne)
{
    const auto slope = [](float degrees)
    {
        auto world = std::make_unique<PhysicsWorld>();
        AddFloor(*world);
        const float radians = degrees * 3.14159265F / 180.0F;
        // A ramp rising towards +x, starting at x = 1.
        const auto rotation = Quat::FromAxisAngle({0, 0, 1}, radians);
        const float length = 10.0F;
        const Vec3 centre{1.0F + std::cos(radians) * length * 0.5F - std::sin(radians) * 0.25F,
                          std::sin(radians) * length * 0.5F - std::cos(radians) * 0.25F, 0};
        AddStatic(*world, CollisionShape::Box(length * 0.5F, 0.25F, 5), centre, rotation);
        return world;
    };
    CharacterMoveSettings settings;
    settings.maxSlopeDegrees = 45.0F;

    auto gentle = slope(20.0F);
    Vec3 position{0, kFeet + 0.005F, 0};
    for (int i = 0; i < 40; ++i)
        position = MoveCharacter(*gentle, Capsule(), position, {0.1F, -0.05F, 0}, settings).position;
    EXPECT_GT(position.x, 3.0F);
    EXPECT_GT(position.y, kFeet + 0.5F);

    auto steep = slope(70.0F);
    position = {0, kFeet + 0.005F, 0};
    for (int i = 0; i < 40; ++i)
        position = MoveCharacter(*steep, Capsule(), position, {0.1F, -0.05F, 0}, settings).position;
    EXPECT_LT(position.x, 1.3F);
    EXPECT_LT(position.y, kFeet + 0.3F);

    settings.maxStepHeight = 0.3F;
    Vec3 climb{0,kFeet+0.005F,0}, blocked = climb;
    for (int i = 0; i < 40; ++i)
    {
        climb = MoveCharacter(*gentle,Capsule(),climb,{0.1F,-0.05F,0},settings).position;
        blocked = MoveCharacter(*steep,Capsule(),blocked,{0.1F,-0.05F,0},settings).position;
    }
    EXPECT_GT(climb.x,3.0F);
    EXPECT_GT(climb.y,kFeet+0.5F);
    EXPECT_LT(blocked.x,1.3F);
    EXPECT_LT(blocked.y,kFeet+0.3F);
}

TEST(CharacterMotorTests, TriggersAndItsOwnBodyAreNotInTheWay)
{
    PhysicsWorld world;
    AddFloor(world);
    AddStatic(world, CollisionShape::Box(0.5F, 2, 2), {2, 1, 0}, Quat::Identity(), true);
    RigidBodyDesc own;
    own.type = BodyType::Kinematic;
    own.shape = Capsule();
    own.position = {0, kFeet + 0.005F, 0};
    CharacterMoveSettings settings;
    settings.self = world.AddBody(own);
    const auto result = MoveCharacter(world, Capsule(), own.position, {4, 0, 0}, settings);
    EXPECT_NEAR(result.position.x, 4.0F, 0.01F);
    EXPECT_FALSE(result.hitWall);
    EXPECT_TRUE(result.grounded);
}

TEST(CharacterMotorTests, AJumpHitsTheCeiling)
{
    PhysicsWorld world;
    AddFloor(world);
    AddStatic(world, CollisionShape::Box(5, 0.5F, 5), {0, 3.5F, 0});  // Ceiling at y = 3.
    const auto result = MoveCharacter(world, Capsule(), {0, kFeet + 0.005F, 0}, {0, 4, 0});
    EXPECT_TRUE(result.hitCeiling);
    EXPECT_FALSE(result.grounded);
    EXPECT_LE(result.position.y, 3.0F - kFeet + 0.01F);
}

TEST(CharacterMotorTests, StartingInsideAWallPushesOut)
{
    PhysicsWorld world;
    AddFloor(world);
    const auto result = MoveCharacter(world, Capsule(), {0, kFeet - 0.2F, 0}, {0, 0, 0});
    EXPECT_GE(result.position.y, kFeet - 0.01F);
    EXPECT_TRUE(result.grounded);
}

BodyId Platform(PhysicsWorld& world)
{
    RigidBodyDesc desc;
    desc.type = BodyType::Kinematic;
    desc.shape = CollisionShape::Box(3,0.5F,3);
    desc.position = {0,-0.5F,0};
    return world.AddBody(desc);
}

TEST(CharacterMotorTests, StepHeightControlsShortStridesInBothDirections)
{
    PhysicsWorld world;
    AddFloor(world);
    const auto step = AddStatic(world,CollisionShape::Box(2,0.125F,2),{3,0.125F,0});
    CharacterMoveSettings settings;
    settings.maxStepHeight = 0.3F;
    Vec3 p{0,kFeet+settings.skin,0};
    bool climbed = false;
    for (int i = 0; i < 40; ++i)
    {
        const auto move = MoveCharacter(world,Capsule(),p,{0.05F,-0.01F,0},settings);
        climbed |= move.steppedUp;
        ASSERT_TRUE(move.grounded) << i;
        p = move.position;
    }
    EXPECT_TRUE(climbed);
    EXPECT_NEAR(p.x,2,0.02F);
    EXPECT_NEAR(p.y,kFeet+0.26F,0.02F);
    EXPECT_EQ(MoveCharacter(world,Capsule(),p,{},settings).groundBody,step);
    const auto down = MoveCharacter(world,Capsule(),p,{-2,0,0},settings);
    EXPECT_TRUE(down.grounded);
    EXPECT_NEAR(down.position.y,kFeet+settings.skin,0.01F);
}

TEST(CharacterMotorTests, StepsRequireClearanceWalkableSupportAndHeightBudget)
{
    for (int scenario = 0; scenario < 5; ++scenario)
    {
        PhysicsWorld world;
        if (scenario != 2) AddFloor(world);
        AddStatic(world,CollisionShape::Box(2,0.15F,2),{3,0.15F,0});
        if (scenario == 1) AddStatic(world,CollisionShape::Box(4,0.1F,2),{1,2.05F,0});
        CharacterMoveSettings settings;
        settings.maxStepHeight = scenario == 0 ? 0.2F : scenario == 3 ? 0.F : 0.32F;
        auto p = Vec3{0,kFeet+settings.skin,0};
        const auto move = MoveCharacter(world,Capsule(),p,{2,scenario == 4 ? 0.01F : 0,0},settings);
        EXPECT_FALSE(move.steppedUp) << scenario;
        EXPECT_LT(move.position.x,1) << scenario;
        EXPECT_TRUE(move.hitWall) << scenario;
    }
}

TEST(CharacterMotorTests, TangentFloorContactStillFindsWallAndAllowsJump)
{
    PhysicsWorld world;
    AddFloor(world);
    const auto wall = AddStatic(world,CollisionShape::Box(0.25F,2,4),{2,1,0});
    const auto shape = CollisionShape::Capsule(0.5F,0.5F);
    const Vec3 p{0,1,0};
    EXPECT_TRUE(world.ShapeCast(shape,p,Quat::Identity(),{3,0,0}).startsInside);
    EXPECT_EQ(world.CastMotion(shape,p,Quat::Identity(),{3,0,0}).body,wall);
    const auto move = MoveCharacter(world,shape,p,{3,0,2});
    EXPECT_TRUE(move.hitWall);
    EXPECT_NEAR(move.position.x,1.25F,0.02F);
    EXPECT_NEAR(move.position.z,2,0.01F);
    EXPECT_NEAR(MoveCharacter(world,shape,p,{0,1,0}).position.y,2,0.001F);
}

TEST(CharacterMotorTests, PlatformTranslationRotationAndJumpUseOneSnapshotPerMove)
{
    PhysicsWorld world;
    const auto lift = Platform(world);
    CharacterMoveSettings settings;
    auto move = MoveCharacter(world,Capsule(),{1,kFeet+0.01F,0},{});
    ASSERT_EQ(move.support.body,lift);
    settings.support = move.support;
    const auto turn = Quat::FromAxisAngle({0,1,0},1.57079633F);
    world.SetTransform(lift,{2,0.5F,0},turn);
    move = MoveCharacter(world,Capsule(),move.position,{},settings);
    EXPECT_TRUE(move.grounded);
    EXPECT_NEAR(move.position.x,2,0.001F);
    EXPECT_NEAR(move.position.y,kFeet+1.01F,0.001F);
    EXPECT_NEAR(move.position.z,-1,0.001F);
    settings.support = move.support;
    const auto jump = MoveCharacter(world,Capsule(),move.position,{0,1,0},settings);
    EXPECT_FALSE(jump.grounded);
    EXPECT_EQ(jump.support.body,BodyId::kInvalid);
    EXPECT_NEAR(jump.position.y,move.position.y+1,0.001F);
    EXPECT_NEAR(jump.position.x,move.position.x,0.001F);
}

TEST(CharacterMotorTests, CarryStopsAtWallAndLosesRemovedOrTeleportedSupport)
{
    PhysicsWorld world;
    const auto lift = Platform(world);
    AddStatic(world,CollisionShape::Box(0.1F,2,4),{1.5F,2,0});
    const Vec3 p{0,kFeet+0.01F,0};
    CharacterMoveSettings settings;
    settings.support = MoveCharacter(world,Capsule(),p,{}).support;
    world.SetTransform(lift,{2,-0.5F,0},Quat::Identity());
    const auto move = MoveCharacter(world,Capsule(),p,{},settings);
    EXPECT_TRUE(move.hitWall);
    EXPECT_FALSE(move.crushed);
    EXPECT_NEAR(move.position.x,1,0.02F);
    EXPECT_EQ(MoveCharacter(world,Capsule(),{10,2,0},{},settings).position.x,10);
    world.RemoveBody(lift);
    const auto detached = MoveCharacter(world,Capsule(),p,{},settings);
    EXPECT_FALSE(detached.grounded);
    EXPECT_EQ(detached.position,p);
}

TEST(CharacterMotorTests, WalkingOffAnEdgeCannotReuseAnEarlierGroundContact)
{
    PhysicsWorld world;
    (void)Platform(world);
    const auto move = MoveCharacter(world,Capsule(),{0,kFeet+0.01F,0},{6,-0.5F,0});
    EXPECT_GT(move.position.x,5.9F);
    EXPECT_FALSE(move.grounded);
    EXPECT_EQ(move.groundBody,BodyId::kInvalid);
    EXPECT_EQ(move.support.body,BodyId::kInvalid);
}

TEST(CharacterMotorTests, ClimbsAFlightOfStairsWithoutGainingHorizontalSpeed)
{
    PhysicsWorld world;
    AddFloor(world);
    for (int i = 0; i < 5; ++i)
    {
        const float h = (i+1)*0.18F;
        AddStatic(world,CollisionShape::Box(0.25F,h/2,2),{1.25F+i*0.5F,h/2,0});
    }
    CharacterMoveSettings settings;
    settings.maxStepHeight = 0.3F;
    for (int count : {32,64,128})
    {
        Vec3 p{0,kFeet+settings.skin,0};
        for (int i = 0; i < count; ++i)
        {
            auto move = MoveCharacter(world,Capsule(),p,{3.25F/count,-0.01F,0},settings);
            ASSERT_TRUE(move.grounded) << count << " / " << i;
            ASSERT_LE(move.position.x-p.x,3.25F/count+1e-5F);
            p = move.position;
        }
        EXPECT_NEAR(p.x,3.25F,0.025F) << count;
        EXPECT_NEAR(p.y,kFeet+0.91F,0.02F);
    }
}

TEST(CharacterMotorTests, LowStepBudgetCannotBeBypassedByTheRoundedCapsule)
{
    PhysicsWorld world;
    AddFloor(world);
    AddStatic(world,CollisionShape::Box(2,0.05F,2),{3,0.05F,0});
    CharacterMoveSettings settings;
    settings.maxStepHeight = 0.05F;
    Vec3 p{0,kFeet+settings.skin,0};
    for (int i = 0; i < 40; ++i)
        p = MoveCharacter(world,Capsule(),p,{0.05F,-0.01F,0},settings).position;
    EXPECT_LT(p.x,1);
    EXPECT_NEAR(p.y,kFeet+settings.skin,0.02F);
}

TEST(CharacterMotorTests, StepUsesOnlyAvailableHeadroom)
{
    PhysicsWorld world;
    AddFloor(world);
    AddStatic(world,CollisionShape::Box(2,0.09F,2),{3,0.09F,0});
    AddStatic(world,CollisionShape::Box(4,0.1F,2),{1,2.15F,0});
    CharacterMoveSettings settings;
    settings.maxStepHeight = 0.30F;
    const auto move = MoveCharacter(world,Capsule(),{0,kFeet+0.01F,0},{2,0,0},settings);
    EXPECT_TRUE(move.steppedUp);
    EXPECT_TRUE(move.grounded);
    EXPECT_NEAR(move.position.x,2,0.01F);
    EXPECT_NEAR(move.position.y,kFeet+0.19F,0.01F);
}

TEST(CharacterMotorTests, CarryHonoursSelfTriggersAndCollisionLayers)
{
    PhysicsWorld world;
    const auto lift = Platform(world);
    const Vec3 p{0,kFeet+0.01F,0};
    CharacterMoveSettings settings;
    settings.self = AddStatic(world,Capsule(),p);
    settings.support = MoveCharacter(world,Capsule(),p,{},settings).support;
    ASSERT_EQ(settings.support.body,lift);
    AddStatic(world,CollisionShape::Box(0.1F,1,1),{1,1,0},Quat::Identity(),true);
    world.SetTransform(lift,{2,-0.5F,0},Quat::Identity());
    EXPECT_NEAR(MoveCharacter(world,Capsule(),p,{},settings).position.x,2,0.001F);
    settings.mask = 2;
    const auto detached = MoveCharacter(world,Capsule(),p,{},settings);
    EXPECT_EQ(detached.position,p);
    EXPECT_FALSE(detached.grounded);
}

TEST(CharacterMotorTests, PinnedRiderStaysBelowRoofAndRecoversOnDescent)
{
    using SagaEngine::Gameplay::Tests::LiftCrush;
    LiftCrush<PhysicsWorld>(0.50F,0.01F,200);
    LiftCrush<PhysicsWorld>(0.10F,0.01F,200);
    LiftCrush<PhysicsWorld>(0.10F,0.00F,200);
    LiftCrush<PhysicsWorld>(0.10F,0.01F,1);
}

TEST(CharacterMotorTests, RecoverySweepsAgainstOtherSolids)
{
    SagaEngine::Gameplay::Tests::BlockedCorrection<PhysicsWorld>();
}

} // namespace
