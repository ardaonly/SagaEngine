// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/Math/ClosestPoints.h"

#include <gtest/gtest.h>
#include <limits>

namespace
{
using namespace SagaEngine::Math;

TEST(ClosestPoints, SkewSegmentsAreSymmetricAtSmallScales)
{
    const Segment3 a{{-0.0001f, 0, 0}, {0.0001f, 0, 0}};
    const Segment3 b{{0, -0.0001f, 3}, {0, 0.0001f, 3}};
    const auto ab = ClosestPoints(a, b);
    const auto ba = ClosestPoints(b, a);
    ASSERT_TRUE(ab && ba);
    EXPECT_EQ(ab->pointA, Vec3{});
    EXPECT_EQ(ab->pointB, Vec3(0, 0, 3));
    EXPECT_EQ(ab->pointA, ba->pointB);
    EXPECT_EQ(ab->pointB, ba->pointA);
    EXPECT_DOUBLE_EQ(ab->distanceSquared, 9.);
}

TEST(ClosestPoints, LongSegmentKeepsTheSmallEndpointInBothDirections)
{
    const Vec3 a{1.e20f,0,0}, b{.0001f,0,0};
    const Segment3 point{b,b};
    for (const auto& segment : {Segment3{a,b}, Segment3{b,a}})
    {
        const auto pair = ClosestPoints(segment, point);
        ASSERT_TRUE(pair);
        EXPECT_EQ(pair->pointA, b);
        EXPECT_EQ(pair->pointB, b);
        EXPECT_EQ(pair->distanceSquared, 0.);
        const Segment3 crossing{{b.x,-1,0}, {b.x,1,0}};
        const auto contact = ClosestPoints(segment,crossing);
        ASSERT_TRUE(contact);
        EXPECT_EQ(contact->pointA, b);
        EXPECT_EQ(contact->pointB, b);
        EXPECT_EQ(contact->distanceSquared, 0.);
    }
}

TEST(ClosestPoints, ProjectsOntoClosedSegmentsIncludingPoints)
{
    const Segment3 span{{-1, 0, 0}, {1, 0, 0}};
    const Segment3 point{{0, 2, 0}, {0, 2, 0}};
    const Segment3 end{{2, 2, 0}, {2, 2, 0}};
    const auto a = ClosestPoints(point, span);
    const auto b = ClosestPoints(span, end);
    const auto c = ClosestPoints(point, end);
    ASSERT_TRUE(a && b && c);
    EXPECT_DOUBLE_EQ(a->distanceSquared, 4.);
    EXPECT_DOUBLE_EQ(b->distanceSquared, 5.);
    EXPECT_DOUBLE_EQ(c->distanceSquared, 4.);
}

TEST(ClosestPoints, HandlesOverlappingAndNearlyParallelSpines)
{
    const Segment3 a{{-10, 0, 0}, {10, 0, 0}};
    for (const Segment3 b : {Segment3{{2, 0, 0}, {-3, 0, 0}},
                             Segment3{{-10, -1.e-6f, 0}, {10, 1.e-6f, 0}}})
    {
        const auto pair = ClosestPoints(a, b);
        ASSERT_TRUE(pair);
        EXPECT_NEAR(pair->distanceSquared, 0., 1.e-22);
    }
}

TEST(ClosestPoints, GrazesEdgeAwayFromCentreProjection)
{
    const Obb3 box{{}, {2, 0.5f, 1}};
    const Segment3 spine{{4.12f, -0.84f, 0}, {0.12f, 2.16f, 0}};
    const auto pair = ClosestPoints(spine, box);
    ASSERT_TRUE(pair);
    EXPECT_NEAR(pair->distanceSquared, 0.04, 1.e-6);
    EXPECT_LT(pair->pointB.DistanceTo({2, 0.5f, 0}), 1.e-6f);
    EXPECT_GT(box.SignedDistance(spine.ClosestPoint(box.centre)), 0.25f);
}

TEST(ClosestPoints, CentresFlatMinimumAndHandlesCrossings)
{
    const Obb3 box{{}, {1, 1, 1}};
    for (float y : {0.f, 1.f, 2.f})
    {
        const Segment3 line{{-3, y, 0}, {5, y, 0}};
        const auto pair = ClosestPoints(line, box);
        ASSERT_TRUE(pair);
        EXPECT_EQ(pair->pointA, Vec3(0, y, 0));
        EXPECT_DOUBLE_EQ(pair->distanceSquared, y > 1 ? 1. : 0.);
    }
}

TEST(ClosestPoints, RotatedBoxAndPointSegment)
{
    const Obb3 box{{2, 3, 4}, {1, 2, 0}, {Vec3::Up(), -Vec3::Right(), Vec3::Back()}};
    const Vec3 point{5, 5, 6};
    const auto pair = ClosestPoints(Segment3{point, point}, box);
    ASSERT_TRUE(pair);
    EXPECT_EQ(pair->pointB, Vec3(4, 4, 4));
    EXPECT_DOUBLE_EQ(pair->distanceSquared, 6.);
}

TEST(ClosestPoints, RejectsInvalidInput)
{
    const Segment3 invalid{{std::numeric_limits<float>::infinity(), 0, 0}, {}};
    EXPECT_FALSE(ClosestPoints(invalid, Segment3{}));
    EXPECT_FALSE(ClosestPoints(invalid, Obb3{}));
    EXPECT_FALSE(ClosestPoints(Segment3{}, Obb3{{}, {1, -1, 1}}));
}
} // namespace
