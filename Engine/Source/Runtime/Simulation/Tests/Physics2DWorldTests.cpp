// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/Physics/Physics2DWorld.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>

using namespace SagaEngine::Physics;

namespace
{
constexpr float kStep = 1.0f / 60.0f;

void Simulate(Physics2DWorld& world, float seconds)
{
    for (float time = 0.0f; time < seconds; time += kStep) world.Step(kStep);
}

Body2DId Ground(Physics2DWorld& world, float top = 0.0f, float halfWidth = 20.0f)
{
    Body2DDesc ground;
    ground.type = Body2DType::Static;
    ground.shape.halfSize = {halfWidth, 0.5f};
    ground.position = {0.0f, top - 0.5f};
    return world.AddBody(ground);
}

Body2DId Crate(Physics2DWorld& world, Vec2f at, float half = 0.5f)
{
    Body2DDesc crate;
    crate.shape.halfSize = {half, half};
    crate.position = at;
    return world.AddBody(crate);
}

bool Has(const std::vector<Body2DId>& ids, Body2DId id)
{
    return std::find(ids.begin(), ids.end(), id) != ids.end();
}
} // namespace

TEST(Physics2DWorldTests, ACrateFallsAndRestsOnTheGround)
{
    Physics2DWorld world;
    const auto ground = Ground(world);
    const auto crate = Crate(world, {0.0f, 5.0f});
    ASSERT_NE(ground, Body2DId::kInvalid);
    ASSERT_NE(crate, Body2DId::kInvalid);
    Simulate(world, 3.0f);
    const auto state = world.State(crate);
    ASSERT_TRUE(state.has_value());
    EXPECT_NEAR(state->position.y, 0.5f, 0.03f);
    EXPECT_NEAR(state->position.x, 0.0f, 0.05f);
    EXPECT_TRUE(Has(world.Touching(crate), ground));
    EXPECT_TRUE(Has(world.Touching(ground), crate));
    EXPECT_TRUE(world.Grounded(crate));
    EXPECT_FALSE(world.Grounded(ground));
}

TEST(Physics2DWorldTests, ASleepingBodyHoldsStillUntilWoken)
{
    Physics2DWorld world;
    const auto crate = Crate(world, {0.0f, 5.0f});
    world.SetAwake(crate, false);
    Simulate(world, 1.0f);
    EXPECT_NEAR(world.State(crate)->position.y, 5.0f, 1.0e-4f);
    EXPECT_FALSE(world.State(crate)->awake);
    world.SetAwake(crate, true);
    Simulate(world, 0.5f);
    EXPECT_LT(world.State(crate)->position.y, 4.0f);
    EXPECT_FALSE(world.Grounded(crate));
}

TEST(Physics2DWorldTests, MassChangesHowFarAnImpulseThrows)
{
    Physics2DWorld world(Physics2DConfig{{0.0f, 0.0f}});
    Body2DDesc light;
    light.mass = 1.0f;
    Body2DDesc heavy = light;
    heavy.mass = 4.0f;
    heavy.position = {0.0f, 10.0f};
    const auto a = world.AddBody(light);
    const auto b = world.AddBody(heavy);
    world.ApplyImpulse(a, {2.0f, 0.0f});
    world.ApplyImpulse(b, {2.0f, 0.0f});
    world.Step(kStep);
    EXPECT_NEAR(world.State(a)->velocity.x, 2.0f, 0.01f);
    EXPECT_NEAR(world.State(b)->velocity.x, 0.5f, 0.01f);
}

TEST(Physics2DWorldTests, FixedRotationKeepsABodyUpright)
{
    Physics2DWorld world;
    Ground(world);
    Body2DDesc tilted;
    tilted.shape.halfSize = {0.5f, 0.5f};
    tilted.position = {0.0f, 3.0f};
    tilted.angle = 0.3f;
    tilted.fixedRotation = true;
    const auto id = world.AddBody(tilted);
    world.ApplyTorque(id, 50.0f);
    Simulate(world, 1.0f);
    EXPECT_NEAR(world.State(id)->angle, 0.3f, 1.0e-4f);
}

TEST(Physics2DWorldTests, PolygonsAndEdgesCollide)
{
    Physics2DWorld world;
    Body2DDesc slope;
    slope.type = Body2DType::Static;
    slope.shape.type = Shape2DType::Edge;
    slope.shape.points = {{-10.0f, 0.0f}, {10.0f, 0.0f}};
    const auto floor = world.AddBody(slope);
    ASSERT_NE(floor, Body2DId::kInvalid);

    Body2DDesc wedge;
    wedge.shape.type = Shape2DType::Polygon;
    wedge.shape.points = {{-0.5f, -0.5f}, {0.5f, -0.5f}, {0.0f, 0.5f}};
    wedge.position = {0.0f, 4.0f};
    const auto rock = world.AddBody(wedge);
    ASSERT_NE(rock, Body2DId::kInvalid);
    Simulate(world, 3.0f);
    EXPECT_NEAR(world.State(rock)->position.y, 0.5f, 0.05f);

    // Too few points, or all on a line, is no polygon.
    Body2DDesc flat = wedge;
    flat.shape.points = {{0.0f, 0.0f}, {1.0f, 0.0f}, {2.0f, 0.0f}};
    EXPECT_EQ(world.AddBody(flat), Body2DId::kInvalid);
    flat.shape.points = {{0.0f, 0.0f}, {1.0f, 0.0f}};
    EXPECT_EQ(world.AddBody(flat), Body2DId::kInvalid);
}

TEST(Physics2DWorldTests, AOneWayPlatformHoldsFromAboveOnly)
{
    Physics2DWorld world;
    Body2DDesc platform;
    platform.type = Body2DType::Static;
    platform.shape.halfSize = {3.0f, 0.1f};
    platform.position = {0.0f, 2.0f};
    platform.oneWay = true;
    const auto ledge = world.AddBody(platform);

    // Thrown up from below, the ball passes through the platform.
    Body2DDesc ball;
    ball.shape.type = Shape2DType::Circle;
    ball.shape.radius = 0.25f;
    ball.position = {0.0f, 0.5f};
    const auto rising = world.AddBody(ball);
    world.SetLinearVelocity(rising, {0.0f, 12.0f});
    float highest = 0.0f;
    for (int i = 0; i < 90; ++i)
    {
        world.Step(kStep);
        highest = std::max(highest, world.State(rising)->position.y);
    }
    EXPECT_GT(highest, 3.0f);
    // On the way down it lands on top and stays.
    Simulate(world, 2.0f);
    EXPECT_NEAR(world.State(rising)->position.y, 2.1f + 0.25f, 0.05f);
    EXPECT_TRUE(Has(world.Touching(rising), ledge));
}

TEST(Physics2DWorldTests, TriggersSeeWhatIsInsideAndBlockNothing)
{
    Physics2DWorld world;
    Ground(world);
    Body2DDesc zone;
    zone.type = Body2DType::Static;
    zone.isTrigger = true;
    zone.shape.halfSize = {1.0f, 1.0f};
    zone.position = {0.0f, 1.0f};
    const auto trigger = world.AddBody(zone);
    const auto crate = Crate(world, {0.0f, 4.0f}, 0.25f);
    Simulate(world, 2.0f);
    // It fell through the trigger to the ground.
    EXPECT_NEAR(world.State(crate)->position.y, 0.25f, 0.03f);
    EXPECT_TRUE(Has(world.Touching(trigger), crate));
    EXPECT_TRUE(Has(world.Touching(crate), trigger));
    // Rays pass through triggers unless they ask for them.
    const auto hit = world.Raycast({0.0f, 5.0f}, {0.0f, -1.0f}, 10.0f);
    ASSERT_TRUE(hit.hit);
    EXPECT_EQ(hit.body, crate);
    const auto touched = world.Raycast({0.0f, 5.0f}, {0.0f, -1.0f}, 10.0f, ~0u, Body2DId::kInvalid, true);
    EXPECT_EQ(touched.body, trigger);
}

TEST(Physics2DWorldTests, RaycastSkipsTheCallerAndKeepsToItsLayers)
{
    Physics2DWorld world;
    const auto ground = Ground(world);
    const auto crate = Crate(world, {0.0f, 2.0f});
    world.Step(kStep);
    const auto first = world.Raycast({0.0f, 5.0f}, {0.0f, -2.0f}, 10.0f);
    ASSERT_TRUE(first.hit);
    EXPECT_EQ(first.body, crate);
    EXPECT_NEAR(first.normal.y, 1.0f, 1.0e-4f);
    const auto past = world.Raycast({0.0f, 5.0f}, {0.0f, -1.0f}, 10.0f, ~0u, crate);
    ASSERT_TRUE(past.hit);
    EXPECT_EQ(past.body, ground);
    EXPECT_NEAR(past.distance, 5.0f, 0.01f);

    world.SetLayers(crate, 1u << 3, ~0u);
    const auto groundOnly = world.Raycast({0.0f, 5.0f}, {0.0f, -1.0f}, 10.0f, 1u);
    EXPECT_EQ(groundOnly.body, ground);
    EXPECT_FALSE(world.Raycast({0.0f, 5.0f}, {0.0f, 1.0f}, 10.0f).hit);
}

TEST(Physics2DWorldTests, OverlapCircleFindsBodiesButNotTriggers)
{
    Physics2DWorld world(Physics2DConfig{{0.0f, 0.0f}});
    const auto near = Crate(world, {1.0f, 0.0f});
    const auto far = Crate(world, {10.0f, 0.0f});
    Body2DDesc zone;
    zone.type = Body2DType::Static;
    zone.isTrigger = true;
    const auto trigger = world.AddBody(zone);
    const auto found = world.OverlapCircle({0.0f, 0.0f}, 1.0f);
    EXPECT_TRUE(Has(found, near));
    EXPECT_FALSE(Has(found, far));
    EXPECT_FALSE(Has(found, trigger));
    EXPECT_TRUE(world.OverlapCircle({0.0f, 0.0f}, 1.0f, ~0u, near).empty());
}

TEST(Physics2DWorldTests, ACharacterWalksStopsAtWallsAndStandsOnGround)
{
    Physics2DWorld world;
    Ground(world);
    Body2DDesc wall;
    wall.type = Body2DType::Static;
    wall.shape.halfSize = {0.5f, 3.0f};
    wall.position = {3.0f, 3.0f};
    ASSERT_NE(world.AddBody(wall), Body2DId::kInvalid);

    Character2DSettings settings;
    settings.radius = 0.3f;
    settings.halfHeight = 0.5f;
    Vec2f at{0.0f, 0.8f + 0.01f};
    // Falls onto the ground.
    Character2DMove move = world.MoveCharacter(at, {0.0f, -0.5f}, settings);
    EXPECT_TRUE(move.grounded);
    EXPECT_NEAR(move.position.y, 0.8f, 0.02f);
    EXPECT_NEAR(move.groundNormal.y, 1.0f, 1.0e-3f);
    at = move.position;
    // Walks right into the wall and stops at it.
    for (int i = 0; i < 60; ++i)
    {
        move = world.MoveCharacter(at, {0.1f, -0.02f}, settings);
        at = move.position;
    }
    EXPECT_NEAR(at.x, 3.0f - 0.5f - 0.3f, 0.02f);
    EXPECT_TRUE(move.hitWall);
    EXPECT_TRUE(move.grounded);
    // Jumping, it is not on ground.
    move = world.MoveCharacter(at, {0.0f, 0.2f}, settings);
    EXPECT_FALSE(move.grounded);
    EXPECT_NEAR(move.position.y, at.y + 0.2f, 0.01f);
}

TEST(Physics2DWorldTests, ACharacterJumpsUpThroughAOneWayPlatformAndLandsOnIt)
{
    Physics2DWorld world;
    Ground(world);
    Body2DDesc platform;
    platform.type = Body2DType::Static;
    platform.shape.halfSize = {3.0f, 0.1f};
    platform.position = {0.0f, 2.0f};
    platform.oneWay = true;
    const auto ledge = world.AddBody(platform);

    Character2DSettings settings;
    settings.radius = 0.3f;
    settings.halfHeight = 0.4f;
    Vec2f at{0.0f, 0.7f};
    // Up through the platform from below.
    for (int i = 0; i < 20; ++i) at = world.MoveCharacter(at, {0.0f, 0.15f}, settings).position;
    EXPECT_GT(at.y - 0.7f, 2.1f);
    // Then down onto it.
    Character2DMove move;
    for (int i = 0; i < 40; ++i)
    {
        move = world.MoveCharacter(at, {0.0f, -0.1f}, settings);
        at = move.position;
    }
    EXPECT_NEAR(at.y, 2.1f + 0.7f, 0.03f);
    EXPECT_TRUE(move.grounded);
    EXPECT_EQ(move.ground, ledge);
}

TEST(Physics2DWorldTests, ACharacterLeavesItsOwnBodyOutAndCarriesItAlong)
{
    Physics2DWorld world;
    Ground(world);
    Body2DDesc own;
    own.type = Body2DType::Static;
    own.shape.type = Shape2DType::Capsule;
    own.shape.radius = 0.3f;
    own.shape.halfHeight = 0.5f;
    own.position = {0.0f, 0.8f};
    const auto self = world.AddBody(own);
    Character2DSettings settings;
    settings.radius = 0.3f;
    settings.halfHeight = 0.5f;
    settings.self = self;
    const auto move = world.MoveCharacter({0.0f, 0.8f}, {1.0f, 0.0f}, settings);
    EXPECT_NEAR(move.position.x, 1.0f, 1.0e-3f);
    EXPECT_NEAR(world.State(self)->position.x, 1.0f, 1.0e-3f);
}

TEST(Physics2DWorldTests, KinematicBodiesPushAndRemovedHandlesStayGone)
{
    Physics2DWorld world(Physics2DConfig{{0.0f, 0.0f}});
    Body2DDesc pusher;
    pusher.type = Body2DType::Kinematic;
    pusher.shape.halfSize = {0.5f, 0.5f};
    const auto paddle = world.AddBody(pusher);
    const auto crate = Crate(world, {1.2f, 0.0f});
    for (int i = 1; i <= 60; ++i)
    {
        world.MoveKinematic(paddle, {0.05f * static_cast<float>(i), 0.0f}, 0.0f, kStep);
        world.Step(kStep);
    }
    EXPECT_NEAR(world.State(paddle)->position.x, 3.0f, 0.05f);
    EXPECT_GT(world.State(crate)->position.x, 3.9f);

    world.RemoveBody(crate);
    EXPECT_FALSE(world.Contains(crate));
    EXPECT_FALSE(world.State(crate).has_value());
    const auto next = Crate(world, {5.0f, 0.0f});
    EXPECT_NE(next, crate);
    EXPECT_EQ(world.BodyCount(), 2u);
}

TEST(Physics2DWorldTests, BadInputIsRefused)
{
    Physics2DWorld world;
    Body2DDesc bad;
    bad.position = {std::nanf(""), 0.0f};
    EXPECT_EQ(world.AddBody(bad), Body2DId::kInvalid);
    bad.position = {};
    bad.shape.halfSize = {0.0f, 1.0f};
    EXPECT_EQ(world.AddBody(bad), Body2DId::kInvalid);
    EXPECT_EQ(world.BodyCount(), 0u);
    EXPECT_FALSE(world.Raycast({0.0f, 0.0f}, {0.0f, 0.0f}, 10.0f).hit);
    world.ApplyImpulse(Body2DId::kInvalid, {1.0f, 0.0f});
    world.Step(-1.0f);
}
