// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/Physics/TerrainColliderStream.h"
#include "SagaEngine/Math/HeightField.h"
#include <gtest/gtest.h>
#include <algorithm>
#include <vector>
#include <limits>

namespace
{
using namespace SagaEngine::Physics;
using SagaEngine::Math::HeightField;
using SagaEngine::Math::WorldOrigin;

HeightField Flat(int x, int z, float y = 0)
{
    return HeightField::FromHeights({x,z,2,2},{y,y,y,y}).value();
}

RaycastHit Ground(const RigidBodyWorld& world, float x, float z)
{
    return world.Raycast({x,10,z},{0,-1,0},20,{.mask=4});
}

TEST(TerrainColliderStream, LongWalkReusesSixBodiesAndEvictsOnlyTheOldStrip)
{
    RigidBodyWorld world({.capacity=12});
    TerrainColliderStream stream(world,{4,~0u});
    BodyId previous{};
    for (int step = 0; step < 128; ++step)
    {
        std::vector<HeightField> fields;
        for (int z = -1; z <= 1; ++z)
        for (int x = step-1; x <= step+1; ++x) fields.push_back(Flat(x,z));
        std::vector<TerrainColliderTile> window;
        for (const auto& field : fields) window.push_back({&field});
        if (step%2) std::reverse(window.begin(),window.end());
        const auto update = stream.Sync(window);
        ASSERT_TRUE(update) << step;
        EXPECT_EQ(update->added,step ? 3u : 9u);
        EXPECT_EQ(update->retained,step ? 6u : 0u);
        EXPECT_EQ(update->removed,step ? 3u : 0u);
        EXPECT_EQ(world.BodyCount(),9u);
        const float x = float(step)+.5f;
        if (step) EXPECT_EQ(Ground(world,x-1,.5f).body,previous);
        EXPECT_FALSE(Ground(world,x-2,.5f).Hit());
        previous = Ground(world,x,.5f).body;
        ASSERT_NE(previous,BodyId::kInvalid);
    }
    ASSERT_TRUE(stream.Sync({}));
    EXPECT_EQ(world.BodyCount(),0u);
}

TEST(TerrainColliderStream, FullWorldRollsBackPartialLoadAndLeavesOldGroundUsable)
{
    RigidBodyWorld world({.capacity=2});
    TerrainColliderStream stream(world,{4,~0u});
    auto a = Flat(0,0), b = Flat(1,0), c = Flat(2,0);
    const TerrainColliderTile current[]{{&a}}, pending[]{{&b},{&c}};
    ASSERT_TRUE(stream.Sync(current));
    const auto original = Ground(world,.5f,.5f).body;
    ASSERT_NE(original,BodyId::kInvalid);
    EXPECT_FALSE(stream.Sync(pending));
    EXPECT_EQ(stream.Size(),1u);
    EXPECT_EQ(world.BodyCount(),1u);
    EXPECT_EQ(Ground(world,.5f,.5f).body,original);
    EXPECT_FALSE(Ground(world,1.5f,.5f).Hit());
    ASSERT_TRUE(stream.Sync({pending,1}));
    EXPECT_FALSE(world.GetBody(original));
    EXPECT_TRUE(Ground(world,1.5f,.5f).Hit());
}

TEST(TerrainColliderStream, TeleportAndRebaseUseTheRequestedFrameOnlyAfterSuccess)
{
    RigidBodyWorld world;
    TerrainColliderStream stream(world,{4,~0u});
    auto near = Flat(0,0), far = Flat(1024000000,-1024000000,3);
    const TerrainColliderTile local[]{{&near}}, distant[]{{&far}};
    ASSERT_TRUE(stream.Sync(local));
    const WorldOrigin origin{{1024000000.,2,-1024000000.},1};
    ASSERT_TRUE(stream.Sync(distant,origin));
    const auto first = Ground(world,.5f,.5f);
    ASSERT_TRUE(first.Hit());
    EXPECT_NEAR(first.point.y,1,.001f);
    EXPECT_FALSE(stream.Sync(distant,{})); // Grid lines collapse in this frame.
    EXPECT_EQ(stream.Origin().position,origin.position);
    EXPECT_EQ(Ground(world,.5f,.5f).body,first.body);
    const auto moved = stream.Sync(distant,{{1024000001.,0,-1024000000.},2});
    ASSERT_TRUE(moved);
    EXPECT_EQ(moved->added,1u);
    EXPECT_EQ(moved->removed,1u);
    EXPECT_FALSE(Ground(world,.5f,.5f).Hit());
    EXPECT_NEAR(Ground(world,-.5f,.5f).point.y,3,.001f);
}

TEST(TerrainColliderStream, RevisionRefreshAndCleanupPreserveUnrelatedBodies)
{
    RigidBodyWorld world;
    const auto other = world.AddBody({});
    {
        TerrainColliderStream stream(world,{4,~0u});
        auto low = Flat(0,0), high = Flat(0,0,2);
        const TerrainColliderTile old[]{{&low,1}}, changed[]{{&high,2}};
        ASSERT_TRUE(stream.Sync(old));
        const auto first = Ground(world,.5f,.5f).body;
        const auto same = stream.Sync(old);
        ASSERT_TRUE(same);
        EXPECT_EQ(same->added,0u);
        EXPECT_EQ(same->retained,1u);
        ASSERT_TRUE(stream.Sync(changed));
        EXPECT_FALSE(world.GetBody(first));
        const auto second = Ground(world,.5f,.5f);
        ASSERT_TRUE(second.Hit());
        EXPECT_NEAR(second.point.y,2,.001f);
        ASSERT_TRUE(world.RemoveBody(second.body));
        ASSERT_TRUE(stream.Sync(changed));
        EXPECT_TRUE(Ground(world,.5f,.5f).Hit());
    }
    EXPECT_EQ(world.BodyCount(),1u);
    EXPECT_TRUE(world.GetBody(other));
}

TEST(TerrainColliderStream, InvalidRequestsCannotReplaceAnActiveTile)
{
    RigidBodyWorld world;
    TerrainColliderStream stream(world,{4,~0u});
    auto field = Flat(0,0);
    const TerrainColliderTile one[]{{&field}}, duplicate[]{{&field},{&field,2}}, missing[]{{}};
    ASSERT_TRUE(stream.Sync(one));
    const auto original = Ground(world,.5f,.5f).body;
    EXPECT_FALSE(stream.Sync(duplicate));
    EXPECT_FALSE(stream.Sync(missing));
    EXPECT_FALSE(stream.Sync(one,{{std::numeric_limits<double>::infinity(),0,0}}));
    EXPECT_EQ(Ground(world,.5f,.5f).body,original);
    EXPECT_EQ(world.BodyCount(),1u);
    stream.Clear();
    stream.Clear();
    EXPECT_EQ(world.BodyCount(),0u);
}

TEST(TerrainColliderStream, FallingBodySurvivesAWindowChangeAboveSharedGround)
{
    RigidBodyWorld world({.capacity=4});
    TerrainColliderStream stream(world);
    auto a = Flat(-1,0), b = Flat(0,0), c = Flat(1,0);
    const TerrainColliderTile start[]{{&a},{&b}}, shifted[]{{&b},{&c}};
    ASSERT_TRUE(stream.Sync(start));
    RigidBodyDesc desc;
    desc.position = {.5f,3.f,.5f};
    desc.shape = CollisionShape::Box(.25f,.25f,.25f);
    desc.restitution = 0;
    const auto cube = world.AddBody(desc);
    ASSERT_NE(cube,BodyId::kInvalid);
    for (int i = 0; i < 15; ++i) world.Step();
    const auto moved = stream.Sync(shifted);
    ASSERT_TRUE(moved);
    EXPECT_EQ(moved->retained,1u);
    for (int i = 0; i < 165; ++i) world.Step();
    const auto body = world.GetBody(cube);
    ASSERT_TRUE(body);
    EXPECT_NEAR(body->position.y,.25f,.025f);
    EXPECT_NEAR(body->velocity.y,0,.025f);
}
} // namespace
