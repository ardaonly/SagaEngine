// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEngine/Gameplay/CharacterMotor.h"
#include <gtest/gtest.h>

namespace SagaEngine::Gameplay::Tests
{
template<class World>
void LiftCrush(float thickness, float skin, int ticks)
{
    using namespace Physics;
    World world;
    RigidBodyDesc body;
    body.type = BodyType::Kinematic;
    body.position = {0,-0.5F,0};
    body.shape = CollisionShape::Box(2,0.5F,2);
    const auto lift = world.AddBody(body);
    ASSERT_NE(lift,BodyId::kInvalid);
    body.type = BodyType::Static;
    body.position = {0,2.25F+thickness/2,0};
    body.shape = CollisionShape::Box(3,thickness/2,3);
    ASSERT_NE(world.AddBody(body),BodyId::kInvalid);

    const auto shape = CollisionShape::Capsule(0.4F,0.5F);
    CharacterMoveSettings settings;
    settings.skin = skin;
    settings.maxStepHeight = 0.3F;
    auto actor = MoveCharacter(world,shape,{0,0.91F,0},{},settings);
    ASSERT_EQ(actor.support.body,lift);
    for (int tick = 1; tick <= ticks; ++tick)
    {
        SCOPED_TRACE(tick);
        const float rise = 2.0F * static_cast<float>(tick) / static_cast<float>(ticks);
        (void)world.SetTransform(lift,{0,rise-0.5F,0},Math::Quat::Identity());
        settings.support = actor.support;
        actor = MoveCharacter(world,shape,actor.position,{0,-0.01F,0},settings);
        ASSERT_LE(actor.position.y,1.351F);
        if (rise <= 0.45F) EXPECT_FALSE(actor.crushed);
        else
        {
            ASSERT_TRUE(actor.crushed);
            ASSERT_TRUE(actor.hitCeiling);
            ASSERT_GE(actor.position.y,1.339F);
            ASSERT_EQ(actor.support.body,lift);
            ASSERT_FALSE(actor.grounded);
        }
    }
    settings.support = actor.support;
    const auto held = MoveCharacter(world,shape,actor.position,{0,2,0},settings);
    ASSERT_TRUE(held.crushed);
    EXPECT_NEAR(held.position.y,actor.position.y,0.001F);
    // Lower the platform partway first. It is still too high to release.
    (void)world.SetTransform(lift,{0,0.1F,0},Math::Quat::Identity());
    settings.support = held.support;
    const auto lowering = MoveCharacter(world,shape,held.position,{},settings);
    ASSERT_TRUE(lowering.crushed);
    EXPECT_NEAR(lowering.position.y,held.position.y,0.001F);
    (void)world.SetTransform(lift,{0,-0.5F,0},Math::Quat::Identity());
    settings.support = lowering.support;
    const auto released = MoveCharacter(world,shape,lowering.position,{},settings);
    EXPECT_FALSE(released.crushed);
    EXPECT_TRUE(released.grounded);
    EXPECT_NEAR(released.position.y,0.9F+skin,0.012F);
}

template<class World>
void BlockedCorrection()
{
    using namespace Physics;
    World world;
    RigidBodyDesc body;
    body.type = BodyType::Static;
    body.shape = CollisionShape::Box(1,2,2);
    body.position = {-0.8F,0,0};
    ASSERT_NE(world.AddBody(body),BodyId::kInvalid);
    const auto shape = CollisionShape::Sphere(0.4F);
    const auto free = MoveCharacter(world,shape,{0,0,0},{});
    EXPECT_FALSE(free.crushed);
    EXPECT_NEAR(free.position.x,0.61F,0.002F);

    // The correction would push the sphere through this thin wall.
    body.shape = CollisionShape::Box(0.01F,2,2);
    body.position = {0.46F,0,0};
    const auto wall = world.AddBody(body);
    ASSERT_NE(wall,BodyId::kInvalid);
    const auto pinned = MoveCharacter(world,shape,{0,0,0},{1,0,0});
    EXPECT_TRUE(pinned.crushed);
    EXPECT_TRUE(pinned.hitWall);
    EXPECT_LE(pinned.position.x,0.051F);
    CharacterMoveSettings settings;
    settings.self = wall;
    const auto ignored = MoveCharacter(world,shape,{0,0,0},{},settings);
    EXPECT_FALSE(ignored.crushed);
    EXPECT_NEAR(ignored.position.x,free.position.x,0.001F);
}
} // namespace SagaEngine::Gameplay::Tests
