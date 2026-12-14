// SPDX-License-Identifier: MPL-2.0
#include <SagaEngine/Physics/RigidBodyWorld.h>
#include <SagaEngine/Math/HeightField.h>
#include <gtest/gtest.h>

#include <cmath>
#include <limits>
#include <stdexcept>

namespace SagaEngine::Physics
{
namespace
{
using Math::Vec3;
using Math::Quat;
const auto identity = Quat::Identity();
const auto ball = CollisionShape::Sphere(0.5f);
const auto box = CollisionShape::Box(0.5f, 0.5f, 0.5f);
const auto capsule = CollisionShape::Capsule(0.5f, 0.75f);

BodyId Place(RigidBodyWorld& world, Vec3 p, CollisionShape shape = box, unsigned layer = 1,
             bool sensor = false)
{
    RigidBodyDesc d;
    d.position = p;
    d.shape = shape;
    d.type = BodyType::Static;
    d.collisionLayer = layer;
    d.isTrigger = sensor;
    const auto id = world.AddBody(d);
    EXPECT_NE(id, BodyId::kInvalid);
    return id;
}

TEST(RigidBodyQueries, NonUnitRayUsesWorldDistanceAndExcludesFarEndpoint)
{
    RigidBodyWorld world;
    Place(world, {9, 0, 0});
    const auto id = Place(world, {4, 0, 0});
    const auto hit = world.Raycast({}, {5, 0, 0}, 10);
    ASSERT_EQ(hit.body, id);
    EXPECT_NEAR(hit.point.x, 3.5f, .0001f);
    EXPECT_NEAR(hit.distance, 3.5f, .0001f);
    EXPECT_NEAR(hit.normal.x, -1, .0001f);
    EXPECT_FALSE(world.Raycast({}, {5, 0, 0}, 3.5f).Hit());
    EXPECT_FALSE(world.Raycast({}, {-1, 0, 0}, 10).Hit());
}

TEST(RigidBodyQueries, RayOriginsInsideFollowTheExistingWorldConvention)
{
    for (auto shape : {box, ball, capsule})
    {
        RigidBodyWorld world;
        shape.offset = {2, 0, 0};
        const auto id = Place(world, {3, 0, 0}, shape);
        const auto hit = world.Raycast({5, 0, 0}, {1, 0, 0}, 1);
        ASSERT_EQ(hit.body, id);
        const bool round = shape.type != ShapeType::Box;
        EXPECT_NEAR(hit.distance, round ? .5f : 0.f, .0001f);
        if (round)
        {
            EXPECT_NEAR(hit.normal.x, 1, .0001f);
            EXPECT_FALSE(world.Raycast({5, 0, 0}, {1, 0, 0}, .25f).Hit());
        }
    }
}

TEST(RigidBodyQueries, ClosestHitFiltersApplyToEveryProbe)
{
    RigidBodyWorld world;
    const auto self = Place(world, {}, ball);
    const auto gate = Place(world, {2, 0, 0}, CollisionShape::Box(.01f, 1, 1), 2, true);
    const auto wall = Place(world, {6, 0, 0}, box, 1u << 31);
    QueryFilter f{.ignoreBody = self};
    EXPECT_EQ(world.Raycast({}, {1, 0, 0}, 10, f).body, gate);
    EXPECT_EQ(world.ShapeCast(ball, {}, identity, {10, 0, 0}, f).body, gate);
    f.includeTriggers = false;
    EXPECT_EQ(world.Raycast({}, {1, 0, 0}, 10, f).body, wall);
    EXPECT_EQ(world.ShapeCast(capsule, {}, identity, {10, 0, 0}, f).body, wall);
    EXPECT_FALSE(world.CastMotion(ball, {}, identity, {10, 0, 0}, f, wall).Hit());
    f.mask = 2;
    EXPECT_FALSE(world.Raycast({}, {1, 0, 0}, 10, f).Hit());
    f.includeTriggers = true;
    std::vector<BodyId> hits;
    ASSERT_EQ(world.OverlapSphere({}, 9, hits, f), 1u);
    EXPECT_EQ(hits.front(), gate);
    ASSERT_TRUE(world.SetCollisionFilter(gate, {1, 0}));
    EXPECT_FALSE(world.ShapeCast(ball, {}, identity, {10, 0, 0}, f).Hit());
    f.mask = 1;
    EXPECT_EQ(world.Raycast({}, {1, 0, 0}, 10, f).body, gate);
    f.mask = 0;
    EXPECT_EQ(world.OverlapSphere({}, 9, hits, f), 0u);
}

TEST(RigidBodyQueries, SweepPointIsOnTargetAndOffsetRotatesWithTheProbe)
{
    RigidBodyWorld world;
    const auto wall = Place(world, {16, 5, -2}, CollisionShape::Box(.5f, 4, 1));
    const auto rotation = Quat::FromAxisAngle({0, 0, 1}, -1.570796327f);
    for (auto probe : {ball, box, capsule})
    {
        probe.offset = {0, 1, 0};
        const auto hit = world.ShapeCast(probe, {10, 5, -2}, rotation, {10, 0, 0});
        ASSERT_EQ(hit.body, wall);
        EXPECT_FALSE(hit.startsInside);
        EXPECT_NEAR(hit.fraction, probe.type == ShapeType::Capsule ? .325f : .4f, .001f);
        EXPECT_NEAR(hit.normal.x, -1, .001f);
        EXPECT_NEAR(hit.point.x, 15.5f, .002f);
        EXPECT_NEAR(hit.point.z, -2.f, .51f);
    }
}

TEST(RigidBodyQueries, TouchAndEndPointAreIncludedInShapeSweep)
{
    RigidBodyWorld world;
    const auto obstacle = Place(world, {3, 0, 0});
    for (auto probe : {ball, box, capsule})
    {
        SCOPED_TRACE(static_cast<int>(probe.type));
        const auto end = world.ShapeCast(probe, {}, identity, {2, 0, 0});
        ASSERT_EQ(end.body, obstacle);
        EXPECT_NEAR(end.fraction, 1.f, .001f);
        EXPECT_TRUE(world.ShapeCast(probe, {2, 0, 0}, identity, {}).startsInside);
        EXPECT_FALSE(world.ShapeCast(probe, {}, identity, {}).Hit());
        EXPECT_FALSE(world.ShapeCast(probe, {1.99995f, 0, 0}, identity, {}).Hit());
        EXPECT_TRUE(world.ShapeCast(probe, {2, 0, 0}, identity, {1, 0, 0}).startsInside);
        std::vector<Penetration> depth;
        EXPECT_EQ(world.Penetrations(probe, {2, 0, 0}, identity, depth), 0u);
        const auto inside = world.ShapeCast(probe, {2.2f, 0, 0}, identity, {-1, 0, 0});
        EXPECT_EQ(inside.body, obstacle);
        EXPECT_TRUE(inside.startsInside);
        EXPECT_FALSE(world.CastMotion(probe, {2.2f, 0, 0}, identity, {-1, 0, 0}).Hit());
        EXPECT_EQ(world.CastMotion(probe, {2.2f, 0, 0}, identity, {1, 0, 0}).body, obstacle);
    }
}

TEST(RigidBodyQueries, MotionCastCanSlideAlongTheFloorAndStillFindAWall)
{
    RigidBodyWorld world;
    const auto floor = Place(world, {0, -.5f, 0}, CollisionShape::Box(12, .5f, 4));
    const auto wall = Place(world, {4, 1, 0}, CollisionShape::Box(.5f, 4, 4));
    for (float y : {1.25f, 1.24f})
    {
        const Vec3 start{0, y, 0};
        EXPECT_EQ(world.ShapeCast(capsule, start, identity, {6, 0, 0}).body, floor);
        const auto hit = world.CastMotion(capsule, start, identity, {6, 0, 0});
        EXPECT_EQ(hit.body, wall);
        EXPECT_NEAR(hit.fraction, .5f, .002f);
        EXPECT_FALSE(world.CastMotion(capsule, start, identity, {0, 2, 0}).Hit());
        EXPECT_EQ(world.CastMotion(capsule, start, identity, {0, -2, 0}).body, floor);
    }
}

TEST(RigidBodyQueries, AppendSortedOverlapsAndPositiveDepthWithoutTouchingPrefix)
{
    RigidBodyWorld world;
    const auto right = Place(world, {.75f, 0, 0}, ball);
    const auto left = Place(world, {-.75f, 0, 0}, ball);
    const auto touch = Place(world, {0, 1, 0}, ball);
    world.OptimizeBroadPhase();
    std::vector<BodyId> ids{right};
    ASSERT_EQ(world.Overlap(ball, {}, identity, ids), 3u);
    EXPECT_EQ(ids, (std::vector<BodyId>{right, right, left, touch}));
    std::vector<Penetration> hits{{left, {}, 123}};
    ASSERT_EQ(world.Penetrations(ball, {}, identity, hits), 2u);
    EXPECT_EQ(hits[0].depth, 123);
    EXPECT_EQ(hits[1].body, right);
    EXPECT_NEAR(hits[1].normal.x, -1.f, .001f);
    EXPECT_NEAR(hits[1].depth, .25f, .001f);
    EXPECT_EQ(hits[2].body, left);
    EXPECT_NEAR(hits[2].normal.x, 1.f, .001f);
}

TEST(RigidBodyQueries, BodyEditsSlotReuseAndTiesAreVisibleWithoutStepping)
{
    RigidBodyWorld world({.capacity = 2});
    const auto a = Place(world, {4, 0, 0});
    const auto b = Place(world, {4, 0, 0});
    const auto check = [&](BodyId expected) {
        world.OptimizeBroadPhase();
        EXPECT_EQ(world.Raycast({}, {1, 0, 0}, 10).body, expected);
        EXPECT_EQ(world.ShapeCast(ball, {}, identity, {10, 0, 0}).body, expected);
    };
    check(a);
    ASSERT_TRUE(world.RemoveBody(a));
    const auto c = Place(world, {4, 0, 0});
    check(b);
    ASSERT_TRUE(world.SetShape(c, CollisionShape::Sphere(1)));
    check(c);
    ASSERT_TRUE(world.SetTransform(c, {4, 6, 0}, identity));
    check(b);
    EXPECT_TRUE(world.GetContactEvents().empty());
}

TEST(RigidBodyQueries, AllCrossingsIncludeThinSensorsAndKeepOrderAndPrefix)
{
    RigidBodyWorld world;
    const auto thin = CollisionShape::Box(.01f, 2, 2);
    const auto wall = Place(world, {7, 0, 0});
    const auto far = Place(world, {9, 0, 0}, thin, 2, true);
    const auto nearGate = Place(world, {3, 0, 0}, thin, 2, true);
    const auto same = Place(world, {3, 0, 0}, thin, 2, true);
    const auto initial = Place(world, {0, .25f, 0}, thin, 2, true);
    world.OptimizeBroadPhase();
    std::vector<ShapeCastHit> hits(1);
    ASSERT_EQ(world.ShapeCastAll(ball, {}, identity, {10, 0, 0}, hits), 5u);
    EXPECT_FALSE(hits.front().Hit());
    EXPECT_EQ(hits[1].body, initial);
    EXPECT_TRUE(hits[1].startsInside);
    EXPECT_EQ(hits[2].body, nearGate);
    EXPECT_EQ(hits[3].body, same);
    EXPECT_EQ(hits[4].body, wall);
    EXPECT_EQ(hits[5].body, far);
    EXPECT_NEAR(hits[2].fraction, .249f, .001f);
    ASSERT_EQ(world.ShapeCastAll(ball, {}, identity, {10, 0, 0}, hits, {.includeTriggers = false}), 1u);
    ASSERT_EQ(hits.size(), 7u);
    EXPECT_EQ(hits.back().body, wall);
    ASSERT_EQ(world.ShapeCastAll(ball, {}, identity, {}, hits), 1u);
    EXPECT_EQ(hits.back().body, initial);
}

TEST(RigidBodyQueries, RejectedInputsAreNotReportedAsClearPaths)
{
    RigidBodyWorld world;
    const auto nan = std::numeric_limits<float>::quiet_NaN();
    std::vector<BodyId> hits{BodyId::kInvalid};
    EXPECT_THROW((void)world.Raycast({}, {}, 1), std::invalid_argument);
    EXPECT_THROW((void)world.Raycast({}, {1, 0, 0}, nan), std::invalid_argument);
    EXPECT_THROW((void)world.ShapeCast(ball, {}, identity, {nan, 0, 0}), std::invalid_argument);
    EXPECT_THROW((void)world.ShapeCast(ball, {}, {0, 0, 0, 0}, {}), std::invalid_argument);
    EXPECT_THROW(world.OverlapSphere({}, -1, hits), std::invalid_argument);
    EXPECT_THROW(world.Overlap(box, {nan, 0, 0}, identity, hits), std::invalid_argument);
    EXPECT_EQ(hits.size(), 1u);
}

TEST(RigidBodyQueries, QueriesDoNotWakeSleepingBodiesOrReplaceEvents)
{
    RigidBodyWorld world({.gravity = 0});
    const auto id = world.AddBody({});
    Place(world, {.8f, 0, 0}, box, 1, true);
    world.Step();
    ASSERT_EQ(world.GetContactEvents().size(), 1u);
    ASSERT_TRUE(world.SleepBody(id));
    std::vector<BodyId> hits;
    EXPECT_EQ(world.OverlapSphere({}, 1, hits), 2u);
    EXPECT_EQ(world.Raycast({-4, 0, 0}, {1, 0, 0}, 8).body, id);
    EXPECT_TRUE(world.GetBody(id)->asleep);
    ASSERT_EQ(world.GetContactEvents().size(), 1u);
    EXPECT_EQ(world.GetContactEvents()[0].phase, ContactPhase::Enter);
}

TEST(RigidBodyTerrain, RectangularTileMatchesBothFacesAfterRebasing)
{
    RigidBodyWorld world;
    const Math::WorldOrigin origin{{1024000000.,2.,-1024000000.}};
    const auto field = Math::HeightField::FromHeights(
        {1024000001,-1024000000,3,2},{2,3,2,3,6,1});
    ASSERT_TRUE(field);
    EXPECT_EQ(world.AddTerrain(*field),BodyId::kInvalid); // Collapsed float grid.
    EXPECT_EQ(world.AddTerrain(*field,{{NAN,0,0}}),BodyId::kInvalid);
    EXPECT_EQ(world.BodyCount(),0u);
    const auto tile = world.AddTerrain(*field,origin,{4,1},73);
    ASSERT_NE(tile,BodyId::kInvalid);
    const auto state = world.GetBody(tile);
    ASSERT_TRUE(state);
    EXPECT_EQ(state->type,BodyType::Static);
    EXPECT_EQ(state->userData,73u);
    EXPECT_EQ(state->filter.layer,4u);
    EXPECT_EQ(state->filter.mask,1u);
    for (float x : {1.2f,1.8f,2.2f,2.8f})
    for (float z : {.15f,.85f})
    {
        const auto sample = field->Sample(origin.position.x+x,origin.position.z+z);
        ASSERT_TRUE(sample);
        const Vec3 start{x,10,z};
        const auto hit = world.Raycast(start,{0,-1,0},20,{.mask=4});
        ASSERT_EQ(hit.body,tile);
        EXPECT_NEAR(hit.point.y,sample->height-2,.0001f);
        EXPECT_GT(hit.normal.Dot(sample->normal),.9999f);
        EXPECT_FALSE(world.Raycast(start,{0,-1,0},20,{.mask=1}).Hit());
        EXPECT_FALSE(world.Raycast(start,{0,-1,0},20,{.ignoreBody=tile}).Hit());
    }
    ASSERT_TRUE(world.RemoveBody(tile));
    EXPECT_FALSE(world.Raycast({1.5f,10,.5f},{0,-1,0},20).Hit());
    EXPECT_EQ(world.BodyCount(),0u);
}

TEST(RigidBodyTerrain, CapsuleRadiusStopsBeforeTheCentreReachesTheRidge)
{
    RigidBodyWorld world;
    const auto field = Math::HeightField::FromHeights(
        {-2,-1,5,3},{0,0,0,6,6, 0,0,0,6,6, 0,0,0,6,6});
    ASSERT_TRUE(field);
    const auto tile = world.AddTerrain(*field);
    ASSERT_NE(tile,BodyId::kInvalid);
    const Vec3 start{-1.5f,.91f,0}, delta{30,0,0};
    const auto shape = CollisionShape::Capsule(.4f,.5f);
    const auto hit = world.CastMotion(shape,start,identity,delta);
    ASSERT_EQ(hit.body,tile);
    EXPECT_LT(hit.normal.x,-.9f);
    EXPECT_NEAR(start.x+hit.fraction*delta.x,(.41f-.4f*std::sqrt(37.f))/6.f,.003f);
    EXPECT_FALSE(world.CastMotion(shape,start,identity,delta,{},tile).Hit());
    EXPECT_FALSE(world.CastMotion(shape,{-1.5f,8,0},identity,delta).Hit());
}

TEST(RigidBodyTerrain, MultipleTrianglesYieldOneHitPerBodyAndKeepThePrefix)
{
    RigidBodyWorld world;
    const auto field = Math::HeightField::FromHeights({-2,-2,5,5},std::vector<float>(25));
    ASSERT_TRUE(field);
    const auto tile = world.AddTerrain(*field);
    ASSERT_NE(tile,BodyId::kInvalid);
    const auto lower = Place(world,{0,-2,0});
    std::vector<ShapeCastHit> hits(1);
    hits.front().body = tile;
    ASSERT_EQ(world.ShapeCastAll(capsule,{0,3,0},identity,{0,-10,0},hits),2u);
    ASSERT_EQ(hits.size(),3u);
    EXPECT_EQ(hits[0].body,tile);
    EXPECT_EQ(hits[1].body,tile);
    EXPECT_NEAR(hits[1].fraction,.175f,.0002f);
    EXPECT_EQ(hits[2].body,lower);
    std::vector<Penetration> overlaps;
    ASSERT_EQ(world.Penetrations(ball,{0,.4f,0},identity,overlaps),1u);
    EXPECT_EQ(overlaps.front().body,tile);
    EXPECT_NEAR(overlaps.front().depth,.1f,.002f);
    EXPECT_GT(overlaps.front().normal.y,.99f);
}

TEST(RigidBodyTerrain, OwnsCookedTileAndSupportsFallingBodiesAcrossASeam)
{
    RigidBodyWorld world({.capacity=3});
    for (int x : {-2,0})
    {
        const auto field = Math::HeightField::FromHeights({x,-1,3,3},std::vector<float>(9));
        ASSERT_TRUE(field);
        ASSERT_NE(world.AddTerrain(*field),BodyId::kInvalid);
    }
    RigidBodyDesc actor;
    actor.shape = CollisionShape::Capsule(.4f,.5f);
    actor.fixedRotation = true;
    actor.restitution = 0;
    actor.position = {0,3,0};
    const auto id = world.AddBody(actor);
    ASSERT_NE(id,BodyId::kInvalid);
    const auto extra = Math::HeightField::FromHeights({2,0,2,2},{0,0,0,0});
    ASSERT_TRUE(extra);
    EXPECT_EQ(world.AddTerrain(*extra),BodyId::kInvalid);
    world.OptimizeBroadPhase();
    for (int i = 0; i < 180; ++i) world.Step();
    const auto state = world.GetBody(id);
    ASSERT_TRUE(state);
    EXPECT_NEAR(state->position.y,.9f,.025f);
    EXPECT_NEAR(state->velocity.y,0,.02f);
}

TEST(RigidBodyTerrain, TerrainTagAloneCannotCreateAProbeOrABody)
{
    RigidBodyWorld world;
    RigidBodyDesc desc;
    desc.shape.type = ShapeType::Terrain;
    EXPECT_EQ(world.AddBody(desc),BodyId::kInvalid);
    EXPECT_THROW((void)world.ShapeCast(desc.shape,{},identity,{0,-1,0}),std::invalid_argument);
}
} // namespace
} // namespace SagaEngine::Physics
