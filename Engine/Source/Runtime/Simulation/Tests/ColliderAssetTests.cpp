// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/Physics/PhysicsDebugDraw.h"
#include "SagaEngine/Physics/PhysicsWorld.h"
#include "SagaEngine/Physics/RigidBodyWorld.h"
#include "SagaEngine/Math/HeightField.h"

#include <gtest/gtest.h>
#include <cmath>
#include <iterator>
#include <limits>
#include <vector>

namespace SagaEngine::Physics
{
namespace
{
using Math::Vec3;
using Math::Quat;
const Vec3 ramp[]{{-3, 0, -2}, {-3, 0, 2}, {3, 2, 2}, {3, 2, -2}};
constexpr std::uint32_t faces[]{0, 1, 2, 0, 2, 3};
const Vec3 pyramid[]{{-1, 0, -1}, {-1, 0, 1}, {1, 0, 1}, {1, 0, -1}, {0, 2, 0}, {0, .5f, 0}};

RigidBodyDesc Fixed(Vec3 position = {})
{
    RigidBodyDesc d;
    d.type = BodyType::Static;
    d.position = position;
    return d;
}

TEST(ColliderAsset, RejectsBrokenInputAndTagsWithoutGeometry)
{
    const std::uint32_t outside[]{0, 2, 4}, flat[]{0, 1, 1}, tail[]{0, 1, 2, 0};
    EXPECT_FALSE(ColliderAsset::Mesh(ramp, outside));
    EXPECT_FALSE(ColliderAsset::Mesh(ramp, flat));
    EXPECT_FALSE(ColliderAsset::Mesh(ramp, tail));
    EXPECT_FALSE(ColliderAsset::Mesh(ramp, faces, 0));
    EXPECT_FALSE(ColliderAsset::ConvexHull(ramp));
    Vec3 invalid[4]{};
    invalid[2].y = std::numeric_limits<float>::infinity();
    EXPECT_FALSE(ColliderAsset::ConvexHull(invalid));
    EXPECT_FALSE(ColliderAsset::Mesh(invalid, faces));
    ColliderPart children[2]{};
    children[0].rotation = {0, 0, 0, 0};
    EXPECT_FALSE(ColliderAsset::Compound(children));
    children[0].rotation = Quat::Identity();
    children[1].shape.type = ShapeType::Mesh;
    EXPECT_FALSE(ColliderAsset::Compound(children));
    PhysicsWorld simple;
    RigidBodyWorld world({.capacity = 4});
    for (auto type : {ShapeType::Mesh, ShapeType::ConvexHull, ShapeType::Compound, ShapeType::Terrain})
    {
        auto d = Fixed();
        d.shape.type = type;
        EXPECT_EQ(simple.AddBody(d), BodyId::kInvalid);
        EXPECT_EQ(world.AddBody(d), BodyId::kInvalid);
    }
}

TEST(ColliderAsset, IndependentCooksMatchAndRejectMismatchedManifests)
{
    auto a = ColliderAsset::Mesh(ramp, faces, 7);
    auto b = ColliderAsset::Mesh(ramp, faces, 7);
    ASSERT_TRUE(a && b);
    ASSERT_EQ(a.Version(), b.Version());
    RigidBodyWorld server({.capacity = 2}), client({.capacity = 2});
    auto d = Fixed({1, 2, 0});
    d.collisionLayer = 8;
    auto source = std::vector<Vec3>(std::begin(ramp), std::end(ramp));
    source[0].y += .125f;
    const auto changed = ColliderAsset::Mesh(source, faces, 7);
    ASSERT_TRUE(changed);
    EXPECT_NE(changed.Version().content, a.Version().content);
    EXPECT_EQ(client.AddAsset(d, changed, a.Version()), BodyId::kInvalid);
    auto bad = a.Version();
    ++bad.format;
    EXPECT_EQ(client.AddAsset(d, b, bad), BodyId::kInvalid);
    EXPECT_EQ(client.AddAsset(d, b, ColliderAsset::Mesh(ramp, faces, 8).Version()), BodyId::kInvalid);
    EXPECT_EQ(client.BodyCount(), 0u);
    const auto left = server.AddAsset(d, a, a.Version());
    const auto right = client.AddAsset(d, b, a.Version());
    ASSERT_NE(left, BodyId::kInvalid);
    ASSERT_NE(right, BodyId::kInvalid);
    a = b = {};
    EXPECT_EQ(server.GetBody(left)->shapeType, ShapeType::Mesh);
    for (float x : {-1.f, .5f, 2.f, 3.f})
    {
        Vec3 top{x, 10, .2f};
        auto s = server.Raycast(top, {0, -1, 0}, 15, {.mask = 8});
        auto c = client.Raycast(top, {0, -1, 0}, 15, {.mask = 8});
        ASSERT_EQ(s.body, left);
        ASSERT_EQ(c.body, right);
        EXPECT_NEAR(s.point.y, 3 + (x-1)/3, .001f);
        EXPECT_EQ(s.point, c.point);
        EXPECT_EQ(s.normal, c.normal);
        EXPECT_FALSE(client.Raycast(top, {0, -1, 0}, 15, {.mask = 1}).Hit());
        const auto ball = CollisionShape::Sphere(.2f);
        const auto sweep = client.ShapeCast(ball, top, Quat::Identity(), {0, -12, 0});
        EXPECT_EQ(sweep.body, right);
        EXPECT_EQ(sweep.fraction, server.ShapeCast(ball, top, Quat::Identity(), {0, -12, 0}).fraction);
    }
}

TEST(ColliderAsset, ReusableGridPreservesRenderedDiagonalAndStaticRestrictions)
{
    auto grid = Math::HeightField::FromHeights({0, 0, 3, 2}, {0, 1, 2, 2, 5, 1}).value();
    auto tile = ColliderAsset::HeightField(grid);
    const auto mesh = ColliderAsset::Mesh(ramp, faces);
    RigidBodyWorld world({.capacity = 4});
    for (const auto& asset : {tile, mesh})
    {
        ASSERT_TRUE(asset);
        for (auto type : {BodyType::Dynamic, BodyType::Kinematic})
        {
            auto body = Fixed();
            body.type = type;
            EXPECT_FALSE(asset.Supports(type));
            EXPECT_EQ(world.AddAsset(body, asset, asset.Version()), BodyId::kInvalid);
        }
    }
    EXPECT_EQ(world.AddAsset(Fixed({1.e9f, 0, 0}), tile, tile.Version()), BodyId::kInvalid);
    for (float offset : {0.f, 5.f})
    {
        const auto id = world.AddAsset(Fixed({offset, 0, 0}), tile, tile.Version());
        ASSERT_NE(id, BodyId::kInvalid);
        for (float x : {.2f, .8f, 1.4f})
        {
            const auto hit = world.Raycast({offset + x, 10, .4f}, {0, -1, 0});
            ASSERT_EQ(hit.body, id);
            EXPECT_NEAR(hit.point.y, grid.Sample(x, .4)->height, .001f);
        }
    }
}

TEST(ColliderAsset, DynamicHullSettlesOnMeshAndDrawsItsCookedFaces)
{
    const Vec3 pad[]{{-5, 0, -5}, {-5, 0, 5}, {5, 0, 5}, {5, 0, -5}};
    const auto mesh = ColliderAsset::Mesh(pad, faces);
    auto hull = ColliderAsset::ConvexHull(pyramid);
    ASSERT_TRUE(hull);
    RigidBodyWorld world({.capacity = 4});
    ASSERT_NE(world.AddAsset(Fixed(), mesh, mesh.Version()), BodyId::kInvalid);
    RigidBodyDesc d;
    d.position = {0, 3, 0};
    d.restitution = 0;
    const auto id = world.AddAsset(d, hull, hull.Version());
    ASSERT_NE(id, BodyId::kInvalid);
    for (int i = 0; i < 180; ++i) world.Step();
    auto state = world.GetBody(id).value();
    EXPECT_NEAR(state.position.y, 0, .05f);
    EXPECT_EQ(state.shapeType, ShapeType::ConvexHull);
    EXPECT_EQ(world.Raycast({0, 4, 0}, {0, -1, 0}).body, id);
    DebugDraw::Recorder draw;
    ASSERT_TRUE(draw.BeginFrame(0));
    ASSERT_TRUE(DrawAsset(draw, hull, {2, 3, 4}, Quat::Identity(), {}));
    auto frame = draw.Seal();
    ASSERT_TRUE(frame);
    EXPECT_EQ(frame->commands.size(), 6u);
    for (auto& face : frame->commands)
        for (auto p : {face.a, face.b, face.third})
            EXPECT_NEAR(std::abs(p.y - 4.f), 1.f, .0001f);
    DebugDraw::Recorder limited{1};
    ASSERT_TRUE(limited.BeginFrame(0));
    EXPECT_FALSE(DrawAsset(limited, mesh, {}, Quat::Identity(), {}));
}

TEST(ColliderAsset, CompoundPreservesGapOffsetsAndOneBodyIdentity)
{
    ColliderPart parts[]{{CollisionShape::Box(.25f, .5f, .5f), {-1, 0, 0}},
                         {CollisionShape::Box(.25f, .5f, .5f), {1, 0, 0}}};
    parts[1].shape.offset = {0, 1, 0};
    parts[1].rotation = Quat::FromAxisAngle({0, 0, 1}, -1.57079633f);
    const auto pair = ColliderAsset::Compound(parts);
    ASSERT_TRUE(pair);
    RigidBodyWorld world({.capacity = 4, .gravity = 0});
    RigidBodyDesc d;
    d.type = BodyType::Kinematic;
    auto id = world.AddAsset(d, pair, pair.Version());
    ASSERT_NE(id, BodyId::kInvalid);
    EXPECT_EQ(world.Raycast({-1, 3, 0}, {0, -1, 0}).body, id);
    EXPECT_EQ(world.Raycast({2, 3, 0}, {0, -1, 0}).body, id);
    EXPECT_FALSE(world.Raycast({0, 3, 0}, {0, -1, 0}).Hit());
    std::vector<BodyId> hits;
    EXPECT_EQ(world.OverlapSphere({}, 4, hits), 1u);
    ASSERT_TRUE(world.SetKinematicTarget(id, {1, 0, 0}, Quat::Identity()));
    world.Step();
    EXPECT_EQ(world.Raycast({0, 3, 0}, {0, -1, 0}).body, id);
    EXPECT_TRUE(world.RemoveBody(id));
    d.type = BodyType::Dynamic;
    d.mass = 2;
    id = world.AddAsset(d, pair, pair.Version());
    ASSERT_NE(id, BodyId::kInvalid);
    ASSERT_TRUE(world.ApplyImpulse(id, {2, 0, 0}));
    world.Step();
    EXPECT_NEAR(world.GetBody(id)->velocity.x, 1.f, .01f);
}
} // namespace
} // namespace SagaEngine::Physics
