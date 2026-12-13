// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/Math/OrientedBox.h"

#include "SagaEngine/Math/ConvexQuery.h"
#include <gtest/gtest.h>
#include <cmath>
#include <limits>
#include <random>

namespace
{
using namespace SagaEngine::Math;

constexpr Obb3 unit{{}, {1, 1, 1}};

TEST(OrientedBox, DecimalSharedFaceSurvivesConversionAndBroadphase)
{
    for (float scale : {1.f, -1.f})
    {
        const Transform t{{}, Quat::Identity(), {scale, 1, 1}};
        const auto a = Obb3::FromTransform({{0,0,0},{.1f,1,1}}, t);
        const auto b = Obb3::FromTransform({{.1f,0,0},{.2f,1,1}}, t);
        EXPECT_TRUE(b.Contains({scale*.1f,0,0}));
        EXPECT_TRUE(a.Bounds().Overlaps(b.Bounds()));
        EXPECT_TRUE(IntersectBoxes(a,b));
        EXPECT_EQ(IntersectsConvex(a,b), true);
        const auto separated = Obb3::FromTransform({{.10001f,0,0},{.2f,1,1}}, t);
        EXPECT_FALSE(IntersectBoxes(a,separated));
        EXPECT_EQ(IntersectsConvex(a,separated), false);
    }
}

TEST(OrientedBox, TransformPreservesOffsetAndMirroredScale)
{
    const Transform t{{4, 5, 6}, Quat::FromAxisAngle(Vec3::Back(), 1.57079633f), {-2, 3, 0.5f}};
    const auto box = Obb3::FromTransform({{1, -1, -2}, {3, 1, 2}}, t);
    ASSERT_TRUE(box.IsValid());
    EXPECT_LT(box.centre.DistanceTo({4, 1, 6}), 1.e-5f);
    EXPECT_EQ(box.halfExtents, Vec3(2, 3, 1));
    EXPECT_LT(box.Bounds().min.DistanceTo({1, -1, 5}), 1.e-5f);
    EXPECT_LT(box.Bounds().max.DistanceTo({7, 3, 7}), 1.e-5f);
    EXPECT_NEAR(box.ProjectionRadius({2, 0, 0}), 6, 1.e-5);
    EXPECT_LT(box.LocalVector(box.WorldVector({3, 2, 1})).DistanceTo({3, 2, 1}), 1.e-5f);
}

TEST(OrientedBox, SolidPointQueriesAndFlatBoxes)
{
    const Obb3 box{{1, 2, 3}, {2, 1, 3}, {Vec3::Up(), -Vec3::Right(), Vec3::Back()}};
    EXPECT_TRUE(box.Contains({2, 4, 6}));
    EXPECT_FALSE(box.Contains({3, 4, 6}));
    EXPECT_EQ(box.ClosestPoint(box.centre), box.centre);
    EXPECT_EQ(box.ClosestPoint({5, 8, 3}), Vec3(2, 4, 3));
    EXPECT_FLOAT_EQ(box.SignedDistance({5, 8, 3}), 5);
    EXPECT_FLOAT_EQ(box.SignedDistance(box.centre), -1);
    const Obb3 flat{{0, 1, 0}, {1, 0, 1}};
    EXPECT_TRUE(flat.Bounds().Overlaps(unit.Bounds()));
    ASSERT_TRUE(IntersectBoxes(unit, flat));
    EXPECT_FLOAT_EQ(IntersectBoxes(unit, flat)->Minimum().depth, 0);
}

TEST(OrientedBox, RayReportsTheActualEntryFaceAndHonoursLimit)
{
    const Obb3 box{{3, 2, 0}, {2, 1, 1}, {Vec3::Up(), -Vec3::Right(), Vec3::Back()}};
    const Ray3 ray{{8, 2, 0}, {-2, 0, 0}};
    EXPECT_FALSE(IntersectObb(ray, box, 1.99f));
    const auto hit = IntersectObb(ray, box, 2);
    ASSERT_TRUE(hit);
    EXPECT_FLOAT_EQ(hit->t, 2);
    EXPECT_EQ(hit->normal, Vec3::Right());
    EXPECT_EQ(hit->point, Vec3(4, 2, 0));
    const auto inside = IntersectObb({box.centre, {0, 0, 4}}, box);
    ASSERT_TRUE(inside);
    EXPECT_EQ(inside->t, 0);
    EXPECT_EQ(inside->normal, -Vec3::Back());
    EXPECT_FALSE(IntersectObb({{8, 2, 0}, Vec3::Up()}, box));
    EXPECT_FALSE(IntersectObb({box.centre, {}}, box));
}

TEST(OrientedBox, DistantRayStillReturnsPointOnSurface)
{
    const auto hit = IntersectObb({{1.e10f, 0.25f, 0}, -Vec3::Right()}, unit);
    ASSERT_TRUE(hit);
    EXPECT_EQ(hit->point, Vec3(1, 0.25f, 0));
    EXPECT_EQ(hit->normal, Vec3::Right());
}

TEST(OrientedBox, SphereInsideAndOutside)
{
    const auto inside = IntersectBoxSphere(unit, {{0, -0.75f, 0}, 0.5f});
    ASSERT_TRUE(inside);
    EXPECT_FLOAT_EQ(inside->depth, 0.75f);
    EXPECT_EQ(inside->normal, -Vec3::Up());
    EXPECT_EQ(inside->boxPoint, -Vec3::Up());
    const auto edge = IntersectBoxSphere(unit, {{4, 5, 0}, 5});
    ASSERT_TRUE(edge);
    EXPECT_EQ(edge->boxPoint, Vec3(1, 1, 0));
    EXPECT_FLOAT_EQ(edge->depth, 0);
    EXPECT_LT(edge->normal.DistanceTo({0.6f, 0.8f, 0}), 1.e-6f);
    EXPECT_FALSE(IntersectBoxSphere(unit, {{4, 5, 0}, 4.99f}));
}

TEST(OrientedBox, TouchingAndMinimumSeparationAreSymmetric)
{
    Obb3 b{{1.75f, 0, 0}, {1, 1, 1}};
    const auto ab = IntersectBoxes(unit, b), ba = IntersectBoxes(b, unit);
    ASSERT_TRUE(ab && ba);
    EXPECT_EQ(ab->Minimum().normal, Vec3::Right());
    EXPECT_EQ(ba->Minimum().normal, -Vec3::Right());
    EXPECT_FLOAT_EQ(ab->Minimum().depth, 0.25f);
    b.centre += ab->Minimum().normal * ab->Minimum().depth;
    ASSERT_TRUE(IntersectBoxes(unit, b));
    EXPECT_EQ(IntersectBoxes(unit, b)->Minimum().depth, 0);
    b.centre.x += 0.001f;
    EXPECT_FALSE(IntersectBoxes(unit, b));
}

TEST(OrientedBox, SkewRodsSeparateOnlyOnAnEdgeAxis)
{
    const Obb3 a{{}, {5, 0.1f, 0.1f}};
    const Vec3 axis = Vec3{0, -1, 1}.NormalizedOrZero(0);
    Obb3 b{axis * 0.4f, a.halfExtents, {Vec3{1, 1, 1}.NormalizedOrZero(0),
            Vec3{-1, 1, 0}.NormalizedOrZero(0), Vec3{-1, -1, 2}.NormalizedOrZero(0)}};
    for (const auto& box : {a, b})
        for (auto n : box.axes)
            EXPECT_LT(std::abs(n.Dot(b.centre)), a.ProjectionRadius(n) + b.ProjectionRadius(n));
    EXPECT_FALSE(IntersectBoxes(a, b));
    const auto sweep = SweepBoxes(a, {}, b, -axis * 0.4f);
    ASSERT_TRUE(sweep);
    EXPECT_NEAR(sweep->enter, 0.305f, 0.002f);
    EXPECT_GT(sweep->normal.Dot(axis), 0.999f);
    b.centre = axis * 0.25f;
    const auto hit = IntersectBoxes(a, b);
    ASSERT_TRUE(hit);
    EXPECT_EQ(hit->Minimum().axisA, 0);
    EXPECT_EQ(hit->Minimum().axisB, 0);
}

TEST(OrientedBox, AlmostParallelLongBoxesStillNeedTheirCrossAxis)
{
    const Obb3 a{{}, {10000, 0.1f, 0.1f}};
    const auto n = Vec3{0, -1, 1}.NormalizedOrZero(0);
    const auto q = Quat::FromAxisAngle(n, 0.0003f);
    const auto b = Obb3::FromTransform(a.Bounds(), {n * 0.4f, q, Vec3::One()});
    ASSERT_TRUE(a.Bounds().Overlaps(b.Bounds()));
    EXPECT_FALSE(IntersectBoxes(a, b));
    EXPECT_FALSE(SweepBoxes(a, {}, b));
    EXPECT_TRUE(SweepBoxes(a, n, b));
}

TEST(OrientedBox, ContinuousSweepCatchesPassThroughBetweenFrames)
{
    const Obb3 wall{{5, 0, 0}, {0.01f, 2, 2}};
    const auto hit = SweepBoxes(unit, {12, 0, 0}, wall, {2, 0, 0});
    ASSERT_TRUE(hit);
    EXPECT_FALSE(hit->startsOverlapping);
    EXPECT_NEAR(hit->enter, 0.399f, 1.e-6f);
    EXPECT_NEAR(hit->exit, 0.601f, 1.e-6f);
    EXPECT_EQ(hit->normal, Vec3::Right());
    EXPECT_FALSE(SweepBoxes(unit, {12, 0, 0}, wall, {12, 0, 0}));
    EXPECT_FALSE(SweepBoxes(unit, {-12, 0, 0}, wall));
    EXPECT_FALSE(SweepBoxes(unit, {10, 12, 0}, wall));
}

TEST(OrientedBox, InitialOverlapAndEndpointContact)
{
    const Obb3 b{{0, -1.5f, 0}, {1, 1, 1}};
    const auto hit = SweepBoxes(unit, {0, 1, 0}, b);
    ASSERT_TRUE(hit);
    EXPECT_TRUE(hit->startsOverlapping);
    EXPECT_EQ(hit->normal, -Vec3::Up());
    EXPECT_EQ(hit->enter, 0);
    EXPECT_EQ(hit->exit, 0.5f);
    const auto end = SweepBoxes(unit, Vec3::Up(), {{0, 3, 0}, {1, 1, 1}});
    ASSERT_TRUE(end);
    EXPECT_EQ(end->enter, 1);
    EXPECT_EQ(end->exit, 1);
}

TEST(OrientedBox, InvalidInputsMiss)
{
    const auto nan = std::numeric_limits<float>::quiet_NaN();
    auto bad = unit;
    bad.axes[1] = bad.axes[0];
    EXPECT_FALSE(IntersectBoxes(unit, bad));
    EXPECT_FALSE(IntersectObb({{}, Vec3::Up()}, bad));
    bad = unit;
    bad.halfExtents.y = -1;
    EXPECT_FALSE(IntersectBoxSphere(bad, {{}, 1}));
    EXPECT_FALSE(IntersectBoxSphere(unit, {{}, nan}));
    EXPECT_FALSE(SweepBoxes(unit, {nan, 0, 0}, unit));
    bad.centre.x = nan;
    EXPECT_FALSE(bad.IsValid());
}

TEST(OrientedBox, SweepsAgreeWithSampledRotatedOverlaps)
{
    std::mt19937 rng{1948};
    std::uniform_real_distribution<float> value(-3.f, 3.f);
    for (int i = 0; i < 300; ++i)
    {
        const auto make = [&](Vec3 axis) {
            const Transform t{{value(rng), value(rng), value(rng)},
                              Quat::FromAxisAngle(axis, value(rng)), Vec3::One()};
            return Obb3::FromTransform({{-1, -0.5f, -2}, {1, 0.5f, 2}}, t);
        };
        const auto a = make(Vec3::Up()), b = make(Vec3::Back());
        const Vec3 delta{value(rng), value(rng), value(rng)};
        const auto sweep = SweepBoxes(a, delta, b);
        for (int step = 0; step <= 16; ++step)
        {
            const float time = float(step) / 16.f;
            auto moved = a;
            moved.centre += delta * time;
            const auto contact = IntersectBoxes(moved, b);
            if (sweep && (std::abs(sweep->enter - time) < 1.e-5f ||
                          std::abs(sweep->exit - time) < 1.e-5f)) continue;
            EXPECT_EQ(bool(contact), sweep && time >= sweep->enter && time <= sweep->exit);
        }
    }
}
} // namespace
