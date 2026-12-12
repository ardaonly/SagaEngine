// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/Math/ConvexQuery.h"

#include <gtest/gtest.h>
#include <array>
#include <cmath>
#include <limits>
#include <random>

namespace
{
using namespace SagaEngine::Math;

constexpr Obb3 unit{{}, {1, 1, 1}};
constexpr Vec3 tetra[] = {{0, 0, 0}, {2, 0, 0}, {0, 2, 0}, {0, 0, 2}};

void CheckWitnesses(const ConvexContact& hit)
{
    EXPECT_NEAR(hit.normal.Length(), 1, 1.e-5);
    EXPECT_LT((hit.pointB - hit.pointA).DistanceTo(hit.normal * float(hit.signedDistance)), 2.e-5f);
}

TEST(ConvexQuery, TetrahedronUsesItsSlantedFaceNotItsBounds)
{
    const ConvexHull3 hull{tetra};
    const Vec3 diagonal = Vec3::One().NormalizedOrZero(0);
    const auto gap = QueryConvex(hull, Sphere3{{1, 1, 1}, 0.25f});
    ASSERT_EQ(gap.status, ConvexStatus::Separated);
    EXPECT_NEAR(gap.signedDistance, 1 / std::sqrt(3.) - 0.25, 1.e-6);
    EXPECT_LT(gap.normal.DistanceTo(diagonal), 1.e-6f);
    EXPECT_LT(gap.pointA.DistanceTo(Vec3(2.f / 3)), 1.e-6f);
    CheckWitnesses(gap);
    const auto inside = QueryConvex(hull, Sphere3{{0.6f, 0.6f, 0.6f}, 0.25f});
    ASSERT_EQ(inside.status, ConvexStatus::Penetrating);
    EXPECT_NEAR(inside.signedDistance, -0.2 / std::sqrt(3.) - 0.25, 1.e-6);
    EXPECT_GT(inside.normal.Dot(diagonal), 0.99999f);
    CheckWitnesses(inside);
}

TEST(ConvexQuery, HullPairContactsAreReversible)
{
    const Vec3 other[] = {{1, 0.25f, 0.25f}, {3, 0.25f, 0.25f}, {1, 2, 0.25f},
                          {1, 0.25f, 2}, {1, 0.25f, 2}, {1.25f, 0.5f, 0.5f}};
    const ConvexHull3 a{tetra}, b{other};
    const auto ab = QueryConvex(a, b), ba = QueryConvex(b, a);
    ASSERT_EQ(ab.status, ConvexStatus::Penetrating);
    EXPECT_NEAR(ab.signedDistance, -0.5 / std::sqrt(3.), 1.e-6);
    EXPECT_NEAR(ab.signedDistance, ba.signedDistance, 1.e-6);
    EXPECT_LT(ab.normal.Dot(ba.normal), -0.99999f);
    EXPECT_LT(ab.pointA.DistanceTo(ba.pointB), 1.e-5f);
    CheckWitnesses(ab);
    CheckWitnesses(ba);
}

TEST(ConvexQuery, CoreContactAndRoundMargins)
{
    const Sphere3 ball{{}, 1};
    const Capsule3 capsule{{{2, -2, 0}, {2, 2, 0}}, 0.5f};
    const auto gap = QueryConvex(ball, capsule);
    EXPECT_DOUBLE_EQ(gap.signedDistance, 0.5);
    EXPECT_EQ(gap.pointB, Vec3(1.5f, 0, 0));
    CheckWitnesses(gap);
    const auto centred = QueryConvex(ball, ball);
    EXPECT_DOUBLE_EQ(centred.signedDistance, -2);
    CheckWitnesses(centred);
    const auto crossing = QueryConvex(capsule, Capsule3{{{1, 0, 0}, {3, 0, 0}}, 0.25f});
    EXPECT_DOUBLE_EQ(crossing.signedDistance, -0.75);
    EXPECT_FLOAT_EQ(std::abs(crossing.normal.z), 1.f);
    CheckWitnesses(crossing);
    const auto through = QueryConvex(unit, Capsule3{{{0, -2, 0}, {0, 2, 0}}, 0.25f});
    EXPECT_NEAR(through.signedDistance, -1.25, 1.e-6);
    CheckWitnesses(through);
}

TEST(ConvexQuery, FaceEdgeAndCornerTouchCountAsHits)
{
    for (Vec3 offset : {Vec3{2, 0, 0}, Vec3{2, 2, 0}, Vec3{2, 2, 2}})
    {
        const Obb3 b{offset, Vec3::One()};
        const auto hit = QueryConvex(unit, b);
        EXPECT_EQ(hit.status, ConvexStatus::Touching);
        EXPECT_EQ(IntersectsConvex(unit, b), true);
        EXPECT_GT(hit.normal.Dot(offset), 0);
        CheckWitnesses(hit);
    }
    EXPECT_NEAR(QueryConvex(unit, unit).signedDistance, -2, 1.e-6);
}

TEST(ConvexQuery, LowerDimensionalInputsCanTouch)
{
    const Vec3 flat[] = {{-1, -1, 0}, {-1, 1, 0}, {1, 1, 0}, {1, -1, 0}};
    const Vec3 line[] = {{-2, 0, 0}, {2, 0, 0}, {2, 0, 0}};
    const Vec3 point[] = {{0, 0, 0}};
    const auto touch = QueryConvex(ConvexHull3{line}, ConvexHull3{flat});
    EXPECT_EQ(touch.status, ConvexStatus::Touching);
    CheckWitnesses(touch);
    EXPECT_DOUBLE_EQ(QueryConvex(ConvexHull3{point}, unit).signedDistance, -1);
    EXPECT_EQ(QueryConvex(ConvexHull3{line}, ConvexHull3{line}).status, ConvexStatus::Touching);
}

TEST(ConvexQuery, InvalidShapesAreNotReportedAsSeparation)
{
    const Vec3 bad[] = {{0, 0, std::numeric_limits<float>::infinity()}};
    EXPECT_FALSE(ConvexHull3{bad}.Bounds());
    EXPECT_EQ(QueryConvex(ConvexHull3{}, unit).status, ConvexStatus::InvalidInput);
    EXPECT_FALSE(IntersectsConvex(unit, ConvexHull3{bad}).has_value());
    EXPECT_FALSE(IntersectsConvex(Sphere3{{}, -1}, unit).has_value());
    EXPECT_FALSE(IntersectsConvex(Capsule3{{}, 0}, unit).has_value());
    auto invalid = unit;
    invalid.axes[0] = invalid.axes[2];
    EXPECT_EQ(QueryConvex(invalid, unit).status, ConvexStatus::InvalidInput);
}

TEST(ConvexQuery, SinglePointHullsGiveFiniteDistances)
{
    const Vec3 origin[] = {{}};
    EXPECT_EQ(QueryConvex(ConvexHull3{origin}, ConvexHull3{origin}).status, ConvexStatus::Touching);
    for (int i = 1; i <= 32; ++i)
    {
        const Vec3 p[] = {{float(i), 2, 3}};
        const auto hit = QueryConvex(ConvexHull3{origin}, ConvexHull3{p});
        EXPECT_EQ(hit.status, ConvexStatus::Separated);
        EXPECT_NEAR(hit.signedDistance, p[0].Length(), 3.e-6);
        CheckWitnesses(hit);
    }
}

TEST(ConvexQuery, PreservesSmallGapsAndScale)
{
    for (const float scale : {1.e-7f, 1.f, 1.e7f})
    {
        const Obb3 a{{}, Vec3(scale)}, b{{scale, 0, 0}, Vec3(scale)};
        EXPECT_NEAR(QueryConvex(a, b).signedDistance / scale, -1, 1.e-6);
    }
    const Obb3 slightlyApart{{std::nextafter(2.f, 3.f), 0, 0}, Vec3::One()};
    EXPECT_EQ(QueryConvex(unit, slightlyApart).status, ConvexStatus::Separated);
    EXPECT_EQ(IntersectsConvex(unit, slightlyApart), false);
}

TEST(ConvexQuery, RandomHullsHaveSupportingWitnessesAndCorrectSeparation)
{
    std::mt19937 rng{8128};
    std::uniform_real_distribution<float> coord(-1.f, 1.f);
    const auto randomPoint = [&]() { return Vec3{coord(rng), coord(rng), coord(rng)}; };
    for (int i = 0; i < 256; ++i)
    {
        SCOPED_TRACE(i);
        std::array<Vec3, 13> a, b;
        const Vec3 offset = randomPoint() * 1.5f;
        for (auto& p : a) p = randomPoint();
        for (auto& p : b) p = offset + randomPoint();
        const auto hit = QueryConvex(ConvexHull3{a}, ConvexHull3{b});
        ASSERT_NE(hit.status, ConvexStatus::NoConvergence);
        ASSERT_NE(hit.status, ConvexStatus::InvalidInput);
        CheckWitnesses(hit);
        for (Vec3 p : a) EXPECT_LE((p - hit.pointA).Dot(hit.normal), 1.e-5f);
        for (Vec3 p : b) EXPECT_GE((p - hit.pointB).Dot(hit.normal), -1.e-5f);
        EXPECT_EQ(IntersectsConvex(ConvexHull3{a}, ConvexHull3{b}), hit.Intersects());
        if (hit.status != ConvexStatus::Penetrating) continue;
        // Move B just past the reported penetration, then back inside.
        for (Vec3& p : b) p += hit.normal * (float(-hit.signedDistance) + 1.e-4f);
        EXPECT_EQ(IntersectsConvex(ConvexHull3{a}, ConvexHull3{b}), false);
        for (Vec3& p : b) p -= hit.normal * 2.e-4f;
        EXPECT_EQ(IntersectsConvex(ConvexHull3{a}, ConvexHull3{b}), true);
    }
}

TEST(ConvexQuery, RandomBoxesAndSpheresMatchIndependentGeometryQueries)
{
    std::mt19937 rng{12848};
    std::uniform_real_distribution<float> value(-2.f, 2.f);
    const auto randomBox = [&]() {
        const Vec3 axis = Vec3{value(rng), value(rng), value(rng)}.NormalizedOrZero(0);
        const Transform t{{value(rng), value(rng), value(rng)}, Quat::FromAxisAngle(axis, value(rng)),
                          {1.2f, 0.4f, 0.9f}};
        return Obb3::FromTransform(unit.Bounds(), t);
    };
    for (int i = 0; i < 512; ++i)
    {
        SCOPED_TRACE(i);
        const auto a = randomBox(), b = randomBox();
        const auto sat = IntersectBoxes(a, b);
        const auto hit = QueryConvex(a, b);
        ASSERT_NE(hit.status, ConvexStatus::NoConvergence);
        EXPECT_EQ(hit.Intersects(), bool(sat));
        EXPECT_EQ(IntersectsConvex(a, b), bool(sat));
        if (sat) EXPECT_NEAR(hit.signedDistance, -sat->Minimum().depth, 1.e-5);
        CheckWitnesses(hit);
        const Sphere3 sphere{b.centre, 0.75f};
        const auto round = QueryConvex(a, sphere);
        ASSERT_NE(round.status, ConvexStatus::NoConvergence);
        EXPECT_NEAR(round.signedDistance, a.SignedDistance(sphere.centre) - sphere.radius, 1.e-5);
        EXPECT_EQ(round.Intersects(), bool(IntersectBoxSphere(a, sphere)));
        CheckWitnesses(round);
    }
}
} // namespace
