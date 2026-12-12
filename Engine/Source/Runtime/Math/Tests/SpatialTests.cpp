// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/Math/ShapeProjection3.h"
#include "SagaEngine/Math/SpatialGrid3.h"
#include <gtest/gtest.h>
#include <array>
#include <limits>

using namespace SagaEngine::Math;

TEST(ShapeProjection3, SolidsRespectOrientationAndContainment)
{
    const std::array<SpatialShape3, 4> shapes{
        Sphere3{{}, 2}, Aabb3{{-2,-1,-1},{2,1,1}},
        Obb3{{}, {1,1,2}, {Vec3{0,0,-1},Vec3{0,1,0},Vec3{1,0,0}}},
        Capsule3{{{-1,0,0},{1,0,0}}, 1}
    };
    for (const auto& shape : shapes)
    {
        auto inside = ProjectToShape(shape, {1,0,0});
        ASSERT_TRUE(inside);
        EXPECT_FLOAT_EQ(inside->distance, 0);
        auto outside = ProjectToShape(shape, {5,0,0});
        ASSERT_TRUE(outside);
        EXPECT_FLOAT_EQ(outside->position.x, 2);
        EXPECT_FLOAT_EQ(outside->distance, 3);
    }
    ProjectionFrame3 pose;
    pose.position = {10,0,0};
    pose.forward = {1,0,0};
    auto rotated = ProjectToShape(shapes[1], {10,0,4}, pose);
    ASSERT_TRUE(rotated);
    EXPECT_NEAR(rotated->position.z, 2, 1.e-5f);
    EXPECT_FALSE(ProjectToShape(Aabb3{{1,0,0},{}}, {}));
    EXPECT_FALSE(ProjectToShape(SplineTube3{}, {}));
    pose.forward = pose.up;
    EXPECT_FALSE(ProjectToShape(shapes[0], {}, pose));
}

TEST(ShapeProjection3, PathStationIsIndependentOfPointGap)
{
    std::array<Vec3, 2> knots{{{-100,0,0},{100,0,0}}};
    auto path = Spline3::FromCatmullRom(knots);
    ASSERT_TRUE(path);
    SplineTube3 river{std::make_shared<const Spline3>(*path), 2};
    const auto sample = ProjectToShape(river, {50,0,5});
    ASSERT_TRUE(sample);
    EXPECT_NEAR(sample->distance, 3, 1.e-4f);
    EXPECT_NEAR(sample->pathDistance, 150, 1.e-3);
    const auto endpoint = ProjectToShape(river, {106,0,0});
    ASSERT_TRUE(endpoint);
    EXPECT_NEAR(endpoint->distance, 4, 1.e-4f);
    std::array<Vec3, 4> square{{{-5,0,-5},{5,0,-5},{5,0,5},{-5,0,5}}};
    auto closed = Spline3::FromCatmullRom(square, true);
    ASSERT_TRUE(closed);
    river.path = std::make_shared<const Spline3>(*closed);
    auto seam = ProjectToShape(river, {-5,1,-5});
    ASSERT_TRUE(seam);
    EXPECT_FLOAT_EQ(seam->distance, 0);
}

TEST(ShapeProjection3, HairpinRetainsBranchWithinToleranceAndSwitchesOnApproach)
{
    const std::array<CubicCurve3, 3> arms{{
        {{-9,0,-2},{-3,0,-2},{3,0,-2},{9,0,-2}},
        {{9,0,-2},{12,0,-2},{12,0,2},{9,0,2}},
        {{9,0,2},{3,0,2},{-3,0,2},{-9,0,2}}
    }};
    auto curve = Spline3::FromCurves(arms);
    ASSERT_TRUE(curve);
    SplineTube3 channel{std::make_shared<const Spline3>(*curve), 0.5f, 0.15f};
    const auto initial = ProjectToShape(channel, {0,0,-0.01f});
    ASSERT_TRUE(initial);
    const auto jitter = ProjectToShape(channel, {0,0,0.02f}, {}, &*initial);
    const auto crossing = ProjectToShape(channel, {0,0,0.5f}, {}, &*initial);
    ASSERT_TRUE(jitter);
    ASSERT_TRUE(crossing);
    EXPECT_EQ(jitter->segment, 0u);
    EXPECT_EQ(crossing->segment, 2u);
    channel.branchTolerance = 0;
    const auto exact = ProjectToShape(channel, {0,0,0.02f}, {}, &*initial);
    ASSERT_TRUE(exact);
    EXPECT_EQ(exact->segment, 2u);
}

TEST(SpatialGrid3, SignedCellsAndWeightedCentres)
{
    EXPECT_EQ(CellAt({-0.1f, -10, 10}, 10), (GridCell3{-1, -1, 1}));
    EXPECT_FALSE(CellAt({}, 0));
    EXPECT_FALSE(CellAt({std::numeric_limits<float>::max(), 0, 0}, 1));
    WeightedCentroid3 centre;
    EXPECT_FALSE(centre.Centre());
    EXPECT_TRUE(centre.Add({0, 4, 0}));
    EXPECT_TRUE(centre.Add({4, 0, 0}, 3));
    EXPECT_FALSE(centre.Add({}, std::numeric_limits<float>::infinity()));
    EXPECT_EQ(centre.Centre(), (Vec3{3, 1, 0}));
    EXPECT_EQ(centre.Weight(), 4);
}
