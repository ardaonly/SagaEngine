// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/Math/Math.h"
#include "SagaEngine/Math/DeterministicVectors.h"
#include "SagaEngine/Math/GeometryBatch.h"
#include <gtest/gtest.h>

namespace SagaEngine::Math
{
TEST(Geometry, RayBoxBoundaryAndParameterUnits)
{
    const Aabb3 box{{-1,-1,-1},{1,1,1}};
    const auto outside = IntersectRay({{-3,1,1},{2,0,0}}, box);
    ASSERT_TRUE(outside);
    EXPECT_FLOAT_EQ(outside->enter, 1);
    EXPECT_FLOAT_EQ(outside->exit, 2);
    const auto inside = IntersectRay({{},Vec3::Right()}, box);
    ASSERT_TRUE(inside);
    EXPECT_FLOAT_EQ(inside->enter, 0);
    EXPECT_FLOAT_EQ(inside->exit, 1);
    EXPECT_FALSE(IntersectRay({{-3,2,0},Vec3::Right()}, box));
    EXPECT_FALSE(IntersectRay({{-3,0,0},Vec3::Right()}, box, 1));
    const auto stationary = IntersectRay({{},{}}, box);
    ASSERT_TRUE(stationary);
    EXPECT_FLOAT_EQ(stationary->exit, 0);
    EXPECT_FALSE(IntersectRay({{3,0,0},{}}, box));
    EXPECT_FALSE(IntersectRay({{-2,0,0},{1e-9f,0,0}}, box, 1e30f, 1e-8f));
    EXPECT_TRUE(IntersectRay({{-2,0,0},{1e-9f,0,0}}, box));
    EXPECT_EQ(box.ClosestPoint({3,-2,0}), Vec3(1,-1,0));
}

TEST(Geometry, SphereBoundaryFromBothSides)
{
    EXPECT_EQ(IntersectUnitRaySphere({{},Vec3::Right()}, {}, 2), 2.f);
    EXPECT_EQ(IntersectUnitRaySphere({{-3,0,0},Vec3::Right()}, {}, 2), 1.f);
    EXPECT_FALSE(IntersectUnitRaySphere({{3,0,0},Vec3::Right()}, {}, 2));
}

TEST(Geometry, DragSelectionAndSegmentProjection)
{
    const auto drag = Rect2::FromCorners({3,4},{-1,-2});
    EXPECT_TRUE(drag.Contains({3,-2}));
    EXPECT_TRUE(drag.Intersects({{3,4},{8,8}}));
    EXPECT_FALSE(drag.Intersects({{4,5},{8,8}}));
    const Segment2 edge{{0,0},{2,0}};
    EXPECT_EQ(edge.ClosestPoint({1,2}).x, 1);
    EXPECT_EQ(edge.ClosestPoint({4,2}).x, 2);
    const Segment3 point{{1,2,3},{1,2,3}};
    EXPECT_EQ(point.ClosestPoint({}),point.start);
}

TEST(Geometry, WorldLocalRoundTripWithRotatedMirroredScale)
{
    Transform t;
    t.position = {4,2,-1};
    t.rotation = Quat::FromEuler(.3f,1.2f,-.6f);
    t.scale = {-2,.5f,3};
    const Vec3 v{1,-3,5};
    const auto local = t.InverseTransformPoint(t.TransformPoint(v));
    ASSERT_TRUE(local);
    EXPECT_LT(local->DistanceTo(v), 1e-5f);
    EXPECT_LT(t.InverseTransformDirection(t.TransformDirection(v)).DistanceTo(v), 1e-5f);
    t.scale.x = 0;
    EXPECT_FALSE(t.InverseTransformPoint(v));
}

TEST(Geometry, CurveParameterAndTravelAreDifferent)
{
    const CubicCurve3 bezier{{},{},{},{8,0,0}};
    EXPECT_EQ(bezier.Position(.5f), Vec3(1,0,0));
    const CurveDistanceTable table(bezier);
    EXPECT_NEAR(table.Length(), 8, 1e-4f);
    EXPECT_NEAR(bezier.Position(table.ParameterAtDistance(4)).x, 4, .002f);
    EXPECT_FLOAT_EQ(table.ParameterAtDistance(-1),0);
    EXPECT_FLOAT_EQ(table.ParameterAtDistance(9),1);
    const auto curve = CubicCurve3::FromHermite({},Vec3::Up(),Vec3::Right(),Vec3::Up());
    EXPECT_LT(curve.Tangent(1).DistanceTo(Vec3::Up()),1e-5f);
    EXPECT_EQ(curve.Position(1), Vec3::Right());
    EXPECT_FLOAT_EQ(CurveDistanceTable(CubicCurve3{}).ParameterAtDistance(1),0);
}

TEST(Geometry, BatchMatchesScalarForUnalignedInputAndTail)
{
    const Aabb3 box{{-2,-1,0},{3,4,5}};
    std::array<float,11> axis{-4,-3,-2,-1,0,1,2,3,4,5,6}, output{};
    const auto values = std::span(axis).subspan(1);
    auto result = std::span(output).subspan(1);
    ASSERT_TRUE(DistanceSquaredBatch(box,values,values,values,result));
    for (std::size_t i = 0; i < values.size(); ++i)
        EXPECT_EQ(result[i],box.DistanceSquared({values[i],values[i],values[i]}));
    EXPECT_FALSE(DistanceSquaredBatch(box,values,values,values,result.first(1)));
    EXPECT_TRUE(DistanceSquaredBatch(box,{},{},{},{}));
}

TEST(DeterministicMathTests, FixedBoundsRoundingAndDivision)
{
    using namespace Deterministic;
    constexpr auto high = std::numeric_limits<Fixed16>::max();
    constexpr auto low = std::numeric_limits<Fixed16>::min();
    static_assert(ToFixed16(.5f/65536) == 1 && ToFixed16(-.5f/65536) == -1);
    static_assert(Add(high,1) == high && Subtract(0,low) == high);
    static_assert(Multiply(low,low) == high);
    static_assert(!Divide(1,0) && *Divide(ToFixed16(-3),ToFixed16(2)) == -98304);
    static_assert(FixedVec3{low,low,low}.MagnitudeSq() == high);
    static_assert(FixedVec3{low,low,1}.Dot({low,high,0}) == 32768);
    EXPECT_EQ(ToFixed16(std::numeric_limits<float>::infinity()),high);
    EXPECT_EQ(ToFixed16(std::numeric_limits<float>::quiet_NaN()),0);
}
} // namespace SagaEngine::Math
