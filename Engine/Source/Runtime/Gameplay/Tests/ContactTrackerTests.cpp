// SPDX-License-Identifier: MPL-2.0
/// @file ContactTrackerTests.cpp
/// @brief Touches begin, last and end between any two shapes, whatever moves them.

#include "SagaEngine/Gameplay/ContactTracker.h"

#include <gtest/gtest.h>

#include <vector>

namespace
{

using SagaEngine::Gameplay::ContactBody;
using SagaEngine::Gameplay::ContactPair;
using SagaEngine::Gameplay::ContactTracker;
using SagaEngine::Math::Vec3;
using SagaEngine::Physics::CollisionShape;

ContactBody Sphere(std::uint32_t key, Vec3 position, float radius = 0.5F)
{
    ContactBody body;
    body.key = key;
    body.shape = CollisionShape::Sphere(radius);
    body.position = position;
    return body;
}

ContactBody Box(std::uint32_t key, Vec3 position, Vec3 half)
{
    ContactBody body;
    body.key = key;
    body.shape = CollisionShape::Box(half.x, half.y, half.z);
    body.position = position;
    return body;
}

TEST(ContactTrackerTests, ReportsATouchWhenItBeginsWhileItLastsAndWhenItEnds)
{
    ContactTracker tracker;
    std::vector<ContactBody> bodies{Sphere(4, {0, 0, 0}), Sphere(2, {3, 0, 0})};
    tracker.Update(bodies);
    EXPECT_TRUE(tracker.Began().empty());
    EXPECT_TRUE(tracker.Touching().empty());

    bodies[1].position = {0.8F, 0, 0};
    tracker.Update(bodies);
    ASSERT_EQ(tracker.Began().size(), 1U);
    EXPECT_EQ(tracker.Began()[0], (ContactPair{2, 4}));
    EXPECT_TRUE(tracker.AreTouching(4, 2));
    EXPECT_EQ(tracker.TouchingOf(4), (std::vector<std::uint32_t>{2}));

    tracker.Update(bodies);
    EXPECT_TRUE(tracker.Began().empty());
    EXPECT_TRUE(tracker.Ended().empty());
    EXPECT_TRUE(tracker.AreTouching(2, 4));

    bodies[1].position = {5, 0, 0};
    tracker.Update(bodies);
    ASSERT_EQ(tracker.Ended().size(), 1U);
    EXPECT_EQ(tracker.Ended()[0], (ContactPair{2, 4}));
    EXPECT_FALSE(tracker.AreTouching(2, 4));
}

TEST(ContactTrackerTests, ShapesThatOnlyMeetCountAsTouching)
{
    // A ball resting on a floor: the surfaces meet with no overlap, which
    // the skin still counts as a touch. Neither body is moved by physics.
    ContactTracker tracker;
    std::vector<ContactBody> bodies{Box(1, {0, -0.5F, 0}, {5, 0.5F, 5}), Sphere(2, {0, 0.5F, 0})};
    tracker.Update(bodies);
    EXPECT_TRUE(tracker.AreTouching(1, 2));

    bodies[1].position = {0, 0.6F, 0};
    tracker.Update(bodies);
    EXPECT_FALSE(tracker.AreTouching(1, 2));
}

TEST(ContactTrackerTests, ARemovedBodyEndsItsTouches)
{
    ContactTracker tracker;
    std::vector<ContactBody> bodies{Sphere(1, {0, 0, 0}), Sphere(2, {0.6F, 0, 0}),
                                    Sphere(3, {-0.6F, 0, 0})};
    tracker.Update(bodies);
    EXPECT_EQ(tracker.TouchingOf(1), (std::vector<std::uint32_t>{2, 3}));
    EXPECT_EQ(tracker.Touching().size(), 2U);

    bodies.erase(bodies.begin());
    tracker.Update(bodies);
    EXPECT_EQ(tracker.Ended(), (std::vector<ContactPair>{{1, 2}, {1, 3}}));
    EXPECT_TRUE(tracker.TouchingOf(1).empty());
    EXPECT_FALSE(tracker.AreTouching(2, 3));
}

TEST(ContactTrackerTests, AShapeChangeIsSeenAndResetForgetsEverything)
{
    ContactTracker tracker;
    std::vector<ContactBody> bodies{Sphere(1, {0, 0, 0}), Sphere(2, {2, 0, 0})};
    tracker.Update(bodies);
    EXPECT_FALSE(tracker.AreTouching(1, 2));

    bodies[0].shape = CollisionShape::Sphere(1.6F);
    tracker.Update(bodies);
    EXPECT_TRUE(tracker.AreTouching(1, 2));

    tracker.Reset();
    EXPECT_TRUE(tracker.Touching().empty());
    tracker.Update(bodies);
    EXPECT_EQ(tracker.Began(), (std::vector<ContactPair>{{1, 2}}));
}

TEST(ContactTrackerTests, ADuplicateKeyKeepsTheFirstBody)
{
    ContactTracker tracker;
    const std::vector<ContactBody> bodies{Sphere(1, {0, 0, 0}), Sphere(1, {0.5F, 0, 0}),
                                          Sphere(2, {5, 0, 0})};
    tracker.Update(bodies);
    EXPECT_TRUE(tracker.Touching().empty());
}

} // namespace
