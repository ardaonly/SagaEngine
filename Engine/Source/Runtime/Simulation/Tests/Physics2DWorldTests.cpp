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

namespace
{
float DistanceBetween(Vec2f a, Vec2f b) { return std::hypot(a.x - b.x, a.y - b.y); }

Joint2DDesc Pinned(Joint2DType type, Body2DId body, Vec2f anchor)
{
    Joint2DDesc joint;
    joint.type = type;
    joint.bodyA = body;
    joint.anchor = anchor;
    return joint;
}
} // namespace

TEST(Physics2DWorldTests, AHingePinnedToTheWorldSwingsLikeAPendulum)
{
    Physics2DWorld world;
    const auto bob = Crate(world, {2.0f, 0.0f}, 0.2f);
    const auto hinge = world.AddJoint(Pinned(Joint2DType::Hinge, bob, {0.0f, 0.0f}));
    ASSERT_NE(hinge, Joint2DId::kInvalid);
    EXPECT_TRUE(world.ContainsJoint(hinge));
    EXPECT_EQ(world.JointCount(), 1u);
    EXPECT_NEAR(world.JointState(hinge)->angle, 0.0f, 1e-5f);
    Simulate(world, 0.6f);
    const auto swung = world.State(bob)->position;
    EXPECT_NEAR(DistanceBetween(swung, {0.0f, 0.0f}), 2.0f, 0.02f) << "it stays on its circle";
    EXPECT_LT(swung.y, -1.0f);
    EXPECT_LT(world.JointState(hinge)->angle, -0.5f) << "it turned clockwise as it fell";
    EXPECT_GT(std::hypot(world.JointState(hinge)->force.x, world.JointState(hinge)->force.y), 1.0f);
}

TEST(Physics2DWorldTests, AHingeKeepsToItsLimitsAndItsMotorTurnsIt)
{
    Physics2DWorld world;
    // A door hinged at its left edge: gravity would swing it down.
    const auto door = Crate(world, {1.0f, 0.0f}, 0.5f);
    auto desc = Pinned(Joint2DType::Hinge, door, {0.0f, 0.0f});
    desc.limit = true;
    desc.lower = -0.5f;
    desc.upper = 0.5f;
    const auto hinge = world.AddJoint(desc);
    ASSERT_NE(hinge, Joint2DId::kInvalid);
    Simulate(world, 2.0f);
    EXPECT_NEAR(world.JointState(hinge)->angle, -0.5f, 0.03f);

    Physics2DWorld still(Physics2DConfig{{0.0f, 0.0f}});
    const auto wheel = Crate(still, {0.0f, 0.0f}, 0.5f);
    auto turning = Pinned(Joint2DType::Hinge, wheel, {0.0f, 0.0f});
    turning.motor = true;
    turning.motorSpeed = 2.0f;
    turning.maxMotorForce = 100.0f;
    const auto motor = still.AddJoint(turning);
    ASSERT_NE(motor, Joint2DId::kInvalid);
    Simulate(still, 1.0f);
    EXPECT_NEAR(still.State(wheel)->angularVelocity, 2.0f, 0.05f);
    EXPECT_NEAR(still.State(wheel)->position.x, 0.0f, 0.01f);
    still.SetJointMotor(motor, true, -1.0f, 100.0f);
    Simulate(still, 0.5f);
    EXPECT_NEAR(still.State(wheel)->angularVelocity, -1.0f, 0.05f);
    still.SetJointMotor(motor, false, 0.0f, 0.0f);
    Simulate(still, 0.2f);
    EXPECT_NEAR(still.State(wheel)->angularVelocity, -1.0f, 0.05f) << "with the motor off it spins on freely";
}

TEST(Physics2DWorldTests, ADistanceJointIsARodASpringOrARope)
{
    Physics2DWorld world;
    // A rod: the ball keeps 1.5 m from the anchor.
    const auto rodBall = Crate(world, {0.0f, -1.5f}, 0.2f);
    auto rod = Pinned(Joint2DType::Distance, rodBall, {0.0f, -1.5f});
    rod.anchorB = {0.0f, 0.0f};
    world.ApplyImpulse(rodBall, {2.0f, 0.0f});
    ASSERT_NE(world.AddJoint(rod), Joint2DId::kInvalid);

    // A rope 3 m long, from a ball hanging 1 m below its anchor.
    const auto ropeBall = Crate(world, {5.0f, -1.0f}, 0.2f);
    auto rope = Pinned(Joint2DType::Distance, ropeBall, {5.0f, -1.0f});
    rope.anchorB = {5.0f, 0.0f};
    rope.limit = true;
    rope.lower = 0.0f;
    rope.upper = 3.0f;
    const auto ropeJoint = world.AddJoint(rope);
    ASSERT_NE(ropeJoint, Joint2DId::kInvalid);

    // A spring stretched 1 m past its rest length of 1 m.
    const auto springBall = Crate(world, {10.0f, -2.0f}, 0.2f);
    auto spring = Pinned(Joint2DType::Distance, springBall, {10.0f, -2.0f});
    spring.anchorB = {10.0f, -1.0f};
    world.SetGravityScale(springBall, 0.0f);
    world.SetTransform(springBall, {10.0f, -2.0f}, 0.0f);
    spring.anchor = {10.0f, -2.0f};
    spring.springHertz = 2.0f;
    spring.springDamping = 0.1f;
    const auto springJoint = world.AddJoint(spring);
    ASSERT_NE(springJoint, Joint2DId::kInvalid);
    // Made at 1 m, then pulled to 2 m.
    world.SetTransform(springBall, {10.0f, -3.0f}, 0.0f);

    Simulate(world, 0.3f);
    EXPECT_GT(DistanceBetween(world.State(ropeBall)->position, {5.0f, 0.0f}), 1.3f) << "slack rope: it falls freely";
    EXPECT_LT(DistanceBetween(world.State(springBall)->position, {10.0f, -1.0f}), 1.8f) << "the spring pulls it back";
    Simulate(world, 2.0f);
    EXPECT_NEAR(DistanceBetween(world.State(rodBall)->position, {0.0f, 0.0f}), 1.5f, 0.02f);
    EXPECT_NEAR(DistanceBetween(world.State(ropeBall)->position, {5.0f, 0.0f}), 3.0f, 0.05f);
    EXPECT_NEAR(world.JointState(ropeJoint)->translation, 3.0f, 0.05f);
}

TEST(Physics2DWorldTests, ASliderMovesOnlyAlongItsLineAndAWheelSpinsOnIt)
{
    Physics2DWorld world;
    // A lift: it may only move up, between 0 and 2 m, driven by its motor.
    const auto lift = Crate(world, {0.0f, 0.0f}, 0.5f);
    auto slider = Pinned(Joint2DType::Slider, lift, {0.0f, 0.0f});
    slider.axis = {0.0f, 3.0f};
    slider.limit = true;
    slider.lower = 0.0f;
    slider.upper = 2.0f;
    slider.motor = true;
    slider.motorSpeed = 1.0f;
    slider.maxMotorForce = 200.0f;
    const auto sliding = world.AddJoint(slider);
    ASSERT_NE(sliding, Joint2DId::kInvalid);
    world.ApplyImpulse(lift, {5.0f, 0.0f});
    world.ApplyTorque(lift, 50.0f);
    Simulate(world, 1.0f);
    EXPECT_NEAR(world.State(lift)->position.y, 1.0f, 0.05f);
    EXPECT_NEAR(world.State(lift)->position.x, 0.0f, 0.01f) << "nothing moves it sideways";
    EXPECT_NEAR(world.State(lift)->angle, 0.0f, 0.01f) << "and it doesn't turn";
    EXPECT_NEAR(world.JointState(sliding)->translation, 1.0f, 0.05f);
    Simulate(world, 2.0f);
    EXPECT_NEAR(world.State(lift)->position.y, 2.0f, 0.03f) << "it stops at its upper limit";

    // A car's wheel on a sprung line below a fixed frame.
    const auto frame = Crate(world, {10.0f, 2.0f}, 0.5f);
    world.SetGravityScale(frame, 0.0f);
    Body2DDesc round;
    round.shape.type = Shape2DType::Circle;
    round.shape.radius = 0.4f;
    round.position = {10.0f, 1.0f};
    const auto tyre = world.AddBody(round);
    Joint2DDesc axle;
    axle.type = Joint2DType::Wheel;
    axle.bodyA = tyre;
    axle.bodyB = frame;
    axle.anchor = {10.0f, 1.0f};
    axle.axis = {0.0f, 1.0f};
    axle.springHertz = 4.0f;
    axle.springDamping = 0.7f;
    axle.motor = true;
    axle.motorSpeed = -5.0f;
    axle.maxMotorForce = 50.0f;
    const auto wheel = world.AddJoint(axle);
    ASSERT_NE(wheel, Joint2DId::kInvalid);
    const auto pinFrame = world.AddJoint(Pinned(Joint2DType::Weld, frame, {10.0f, 2.0f}));
    ASSERT_NE(pinFrame, Joint2DId::kInvalid);
    Simulate(world, 1.5f);
    EXPECT_NEAR(world.State(tyre)->angularVelocity, -5.0f, 0.1f);
    EXPECT_NEAR(world.State(tyre)->position.x, 10.0f, 0.02f);
    const auto sag = world.JointState(wheel)->translation;
    EXPECT_LT(sag, -0.005f) << "the spring gives a little under the wheel's weight";
    EXPECT_GT(sag, -0.2f);
    EXPECT_NEAR(world.State(frame)->position.y, 2.0f, 0.02f) << "the weld holds the frame in place";
}

TEST(Physics2DWorldTests, AJointBreaksWhenPulledTooHard)
{
    Physics2DWorld world;
    Body2DDesc heavy;
    heavy.shape.halfSize = {0.5f, 0.5f};
    heavy.mass = 50.0f;
    heavy.position = {0.0f, -1.0f};
    const auto weight = world.AddBody(heavy);
    auto chain = Pinned(Joint2DType::Hinge, weight, {0.0f, 0.0f});
    chain.breakForce = 100.0f;  // the weight pulls with about 490 N
    const auto link = world.AddJoint(chain);
    const auto light = Crate(world, {5.0f, -1.0f}, 0.2f);
    auto strong = Pinned(Joint2DType::Hinge, light, {5.0f, 0.0f});
    strong.breakForce = 1000.0f;
    const auto holds = world.AddJoint(strong);
    ASSERT_NE(link, Joint2DId::kInvalid);
    ASSERT_NE(holds, Joint2DId::kInvalid);
    Simulate(world, 0.2f);
    const auto broken = world.TakeBrokenJoints();
    ASSERT_EQ(broken.size(), 1u);
    EXPECT_EQ(broken.front(), link);
    EXPECT_FALSE(world.ContainsJoint(link));
    EXPECT_FALSE(world.JointState(link).has_value());
    EXPECT_TRUE(world.TakeBrokenJoints().empty()) << "each break is reported once";
    Simulate(world, 0.5f);
    EXPECT_LT(world.State(weight)->position.y, -2.0f) << "it fell once the joint broke";
    EXPECT_TRUE(world.ContainsJoint(holds));
    EXPECT_NEAR(DistanceBetween(world.State(light)->position, {5.0f, 0.0f}), 1.0f, 0.02f);
}

TEST(Physics2DWorldTests, JointsGoWithTheirBodiesAndBadJointsAreRefused)
{
    Physics2DWorld world;
    const auto a = Crate(world, {0.0f, 0.0f});
    const auto b = Crate(world, {1.0f, 0.0f});
    Joint2DDesc pair;
    pair.bodyA = a;
    pair.bodyB = b;
    pair.anchor = {0.5f, 0.0f};
    const auto joined = world.AddJoint(pair);
    ASSERT_NE(joined, Joint2DId::kInvalid);
    EXPECT_EQ(world.JointState(joined)->bodyB, b);
    world.RemoveBody(b);
    EXPECT_FALSE(world.ContainsJoint(joined));
    EXPECT_EQ(world.JointCount(), 0u);
    world.SetJointMotor(joined, true, 1.0f, 1.0f);

    pair.bodyB = b;  // gone
    EXPECT_EQ(world.AddJoint(pair), Joint2DId::kInvalid);
    pair.bodyB = a;  // the same body
    EXPECT_EQ(world.AddJoint(pair), Joint2DId::kInvalid);
    pair.bodyB = Body2DId::kInvalid;
    pair.anchor = {std::nanf(""), 0.0f};
    EXPECT_EQ(world.AddJoint(pair), Joint2DId::kInvalid);
    pair.anchor = {};
    pair.limit = true;
    pair.lower = 1.0f;
    pair.upper = -1.0f;
    EXPECT_EQ(world.AddJoint(pair), Joint2DId::kInvalid);
    pair.limit = false;
    pair.type = Joint2DType::Slider;
    pair.axis = {0.0f, 0.0f};
    EXPECT_EQ(world.AddJoint(pair), Joint2DId::kInvalid);
    pair.axis = {1.0f, 0.0f};
    pair.springHertz = -1.0f;
    EXPECT_EQ(world.AddJoint(pair), Joint2DId::kInvalid);
    pair.springHertz = 0.0f;
    const auto next = world.AddJoint(pair);
    EXPECT_NE(next, Joint2DId::kInvalid);
    EXPECT_NE(next, joined) << "removed joint handles are never reused";
    world.RemoveJoint(next);
    EXPECT_FALSE(world.ContainsJoint(next));
    EXPECT_TRUE(world.Contains(a));
}
