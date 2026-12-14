// SPDX-License-Identifier: MPL-2.0
#include <SagaEngine/Physics/PhysicsDebugDraw.h>
#include <SagaEngine/Physics/RigidBodyWorld.h>
#include <SagaEngine/Math/HeightField.h>
#include <gtest/gtest.h>

namespace SagaEngine::Physics
{
namespace
{
using Math::Quat;
using Math::Vec3;
namespace DD = SagaEngine::DebugDraw;

TEST(PhysicsDebugDraw, RotatesLocalOffsetAndCapsuleAxisAboutBodyOrigin)
{
    DD::Recorder draw;
    ASSERT_TRUE(draw.BeginFrame(0));
    auto shape = CollisionShape::Capsule(.4f, 2);
    shape.offset = {1, 0, 0};
    const auto turn = Quat::FromAxisAngle({0, 0, 1}, 1.57079633f);
    ASSERT_TRUE(DrawCollider(draw, shape, {4, 2, 0}, turn));
    const auto frame = draw.Seal();
    ASSERT_TRUE(frame);
    ASSERT_EQ(frame->commands.size(), 1u);
    const auto& c = frame->commands.front();
    EXPECT_EQ(c.shape, DD::Shape::Capsule);
    EXPECT_EQ(c.style.category, DD::Category::Physics);
    EXPECT_FLOAT_EQ(c.radius, .4f);
    EXPECT_LT((c.a - Vec3{6, 3, 0}).LengthSq(), 1.e-10f);
    EXPECT_LT((c.b - Vec3{2, 3, 0}).LengthSq(), 1.e-10f);
}

TEST(PhysicsDebugDraw, RespectsPhysicsMaskAndRejectsUnsupportedShapes)
{
    DD::Recorder draw;
    draw.SetMask(static_cast<unsigned>(DD::Category::General));
    ASSERT_TRUE(draw.BeginFrame(0));
    EXPECT_FALSE(DrawCollider(draw, CollisionShape::Box(1, 2, 3), {}, {}));
    DrawContactPoint(draw, {}, Vec3::Up(), 1);
    EXPECT_FALSE(draw.Seal());
    draw.SetMask(static_cast<unsigned>(DD::Category::Physics));
    ASSERT_TRUE(draw.BeginFrame(0));
    CollisionShape terrain;
    terrain.type = ShapeType::Terrain;
    EXPECT_FALSE(DrawCollider(draw, terrain, {}, {}));
    EXPECT_FALSE(DrawCollider(draw, CollisionShape::Capsule(.5f, -1), {}, {}));
    EXPECT_FALSE(DrawCollider(draw, CollisionShape::Sphere(1), {}, {0, 0, 0, 0}));
    ASSERT_TRUE(DrawCollider(draw, CollisionShape::Capsule(.5f, 0), {}, {}));
    const auto frame = draw.Seal();
    ASSERT_TRUE(frame);
    ASSERT_EQ(frame->commands.size(), 1u);
    EXPECT_EQ(frame->commands[0].a, frame->commands[0].b);
}

TEST(PhysicsDebugDraw, PreservesSolverContactPointsAndNormalDirection)
{
    RigidBodyWorld world({.capacity = 4, .gravity = 0});
    RigidBodyDesc d;
    d.type = BodyType::Static;
    d.isTrigger = true;
    d.shape = CollisionShape::Box(.5f, 1, 1);
    ASSERT_NE(world.AddBody(d), BodyId::kInvalid);
    d.type = BodyType::Dynamic;
    d.isTrigger = false;
    d.position.x = .75f;
    ASSERT_NE(world.AddBody(d), BodyId::kInvalid);
    world.Step();
    const auto events = world.GetContactEvents();
    ASSERT_EQ(events.size(), 1u);
    const auto& e = events.front();
    ASSERT_GT(e.pointCount, 0u);
    DD::Recorder draw;
    ASSERT_TRUE(draw.BeginFrame(0));
    DrawContacts(draw, e, .75f, {.depth = DD::Depth::Overlay});
    const auto frame = draw.Seal();
    ASSERT_TRUE(frame);
    ASSERT_EQ(frame->commands.size(), 2u * e.pointCount);
    for (unsigned i = 0; i < e.pointCount; ++i)
    {
        const auto& marker = frame->commands[2*i];
        const auto& arrow = frame->commands[2*i + 1];
        EXPECT_EQ(marker.a, e.points[i]);
        EXPECT_EQ(arrow.shape, DD::Shape::Arrow);
        EXPECT_EQ(arrow.style.depth, DD::Depth::Overlay);
        EXPECT_EQ(arrow.style.category, DD::Category::Physics);
        EXPECT_EQ(arrow.a, e.points[i]);
        EXPECT_LT((arrow.b - (e.points[i] + e.normal * .75f)).LengthSq(), 1.e-10f);
    }
}

TEST(PhysicsDebugDraw, TerrainMatchesColliderAtBothSidesOfCellDiagonal)
{
    const auto field = Math::HeightField::FromHeights({-3, 5, 2, 2}, {0, 1, 2, 5});
    ASSERT_TRUE(field);
    RigidBodyWorld world({.capacity = 4});
    const auto id = world.AddTerrain(*field);
    const auto state = world.GetBody(id);
    ASSERT_TRUE(state);
    DD::Recorder draw;
    ASSERT_TRUE(draw.BeginFrame(0));
    ASSERT_TRUE(DrawTerrain(draw, *field, state->position, state->rotation, {.filled = true}));
    const auto frame = draw.Seal();
    ASSERT_TRUE(frame);
    ASSERT_EQ(frame->commands.size(), 2u);
    for (const auto& t : frame->commands)
    {
        EXPECT_EQ(t.shape, DD::Shape::Triangle);
        EXPECT_EQ(t.style.category, DD::Category::Physics);
        const auto centre = (t.a + t.b + t.third) / 3.f;
        const auto hit = world.Raycast(centre + Vec3{0, 10, 0}, {0, -1, 0}, 20);
        ASSERT_EQ(hit.body, id);
        EXPECT_NEAR(hit.point.y, centre.y, 1.e-4f);
    }
    DD::Recorder limited(1);
    ASSERT_TRUE(limited.BeginFrame(0));
    EXPECT_FALSE(DrawTerrain(limited, *field, {}, {}));
    const auto partial = limited.Seal();
    ASSERT_TRUE(partial);
    EXPECT_EQ(partial->commands.size(), 1u);
    EXPECT_EQ(partial->dropped, 1u);
}
} // namespace
} // namespace SagaEngine::Physics
