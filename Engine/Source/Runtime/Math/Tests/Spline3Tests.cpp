// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/Math/Spline3.h"
#include <gtest/gtest.h>

#include <array>
#include <cmath>
#include <limits>
#include <random>

namespace
{
using namespace SagaEngine::Math;

CubicCurve3 Line(Vec3 a, Vec3 b)
{
    return CubicCurve3::FromHermite(a, b-a, b, b-a);
}

void CheckFrame(const SplineSample3& s)
{
    EXPECT_NEAR(s.tangent.Length(), 1, 2.e-5f);
    EXPECT_NEAR(s.up.Length(), 1, 2.e-5f);
    EXPECT_NEAR(s.right.Length(), 1, 2.e-5f);
    EXPECT_NEAR(s.up.Dot(s.tangent), 0, 2.e-5f);
    EXPECT_LT(s.tangent.Cross(s.up).DistanceTo(s.right), 2.e-5f);
    const auto rotation = s.Rotation();
    EXPECT_LT(rotation.Rotate(Vec3::Forward()).DistanceTo(s.tangent), 2.e-5f);
    EXPECT_LT(rotation.Rotate(Vec3::Up()).DistanceTo(s.up), 2.e-5f);
}

TEST(Spline3, EvenTravelOnNonuniformBezier)
{
    // x = 8t^3. A chord-only table with a single cell would give t = d/8.
    const CubicCurve3 curve{{}, {}, {}, {8,0,0}};
    const CurveDistanceTable<1> table(curve);
    EXPECT_NEAR(table.Length(), 8, 1.e-6);
    EXPECT_NEAR(table.ParameterAtDistance(1), 0.5f, 1.e-6f);
    EXPECT_NEAR(table.DistanceAtParameter(0.5f), 1, 1.e-6);
    const CubicCurve3 curves[]{curve, Line({8,0,0}, {8,2,0})};
    const auto path = Spline3::FromCurves(curves);
    ASSERT_TRUE(path);
    EXPECT_NEAR(path->Length(), 10, 1.e-6);
    for (int i = 0; i <= 80; ++i)
    {
        const auto s = path->SampleAtDistance(i/10.);
        ASSERT_TRUE(s);
        EXPECT_NEAR(s->position.x, i/10., 2.e-6);
        CheckFrame(*s);
    }
    EXPECT_EQ(path->SampleAtDistance(-3)->position, Vec3{});
    EXPECT_EQ(path->SampleAtDistance(50)->position, Vec3(8,2,0));
    EXPECT_EQ(path->SampleAtDistance(9)->segment, 1u);
}

TEST(Spline3, ParabolaMatchesAnalyticArcLengthAndCurvature)
{
    const CubicCurve3 c = CubicCurve3::FromHermite({}, {1,0,0}, {1,1,0}, {1,2,0});
    const auto length = [](double t) { return 0.5*t*std::sqrt(1+4*t*t) + 0.25*std::asinh(2*t); };
    EXPECT_NEAR(c.ArcLength(), length(1), 1.e-6);
    EXPECT_NEAR(c.ArcLength(0.9, 0.2), length(0.9)-length(0.2), 1.e-6);
    EXPECT_LT(c.SecondDerivative(0.5f).DistanceTo({0,2,0}), 1.e-6f);
    EXPECT_NEAR(c.Curvature(0), 2, 1.e-6);
    EXPECT_NEAR(c.Curvature(0.5f), 1/std::sqrt(2.), 1.e-6);
    EXPECT_EQ(CubicCurve3{}.Curvature(0), 0);
    const auto path = Spline3::FromCurves(std::span(&c, 1));
    ASSERT_TRUE(path);
    for (int i = 1; i < 100; ++i)
    {
        const double d = path->Length()*i/100;
        const auto s = path->SampleAtDistance(d);
        ASSERT_TRUE(s);
        EXPECT_NEAR(length(s->t), d, 3.e-7);
        EXPECT_NEAR(s->curvature, 2/std::pow(1+4*s->t*s->t, 1.5), 2.e-6);
    }
}

TEST(Spline3, NearEndpointReversalCountsBothLegs)
{
    // x(t) = 3t^2 - 0.24t turns around at t=0.04, before the first
    // interior quadrature sample over [0,1].
    const CubicCurve3 c{{}, {-0.08f,0,0}, {0.84f,0,0}, {2.76f,0,0}};
    EXPECT_NEAR(c.ArcLength(), 2.7696, 1.e-6);
    EXPECT_NEAR(c.ArcLength(0,0.04) + c.ArcLength(0.04,1), c.ArcLength(), 1.e-6);
}

TEST(Spline3, CentripetalKnotsAndRepeatedPoints)
{
    const Vec3 knots[]{{}, {}, {0.1f,0,0}, {12,4,1}, {12,4,1}, {12,6,2}};
    const auto path = Spline3::FromCatmullRom(knots);
    ASSERT_TRUE(path);
    EXPECT_FALSE(path->Closed());
    EXPECT_EQ(path->SegmentCount(), 3u);
    for (Vec3 knot : knots)
    {
        const auto s = path->ClosestPoint(knot);
        ASSERT_TRUE(s);
        EXPECT_EQ(s->position, knot);
        EXPECT_LT(path->SampleAtDistance(s->distance)->position.DistanceTo(knot), 1.e-5f);
        CheckFrame(*s);
    }
    const auto joint = path->ClosestPoint(knots[3]);
    ASSERT_TRUE(joint);
    EXPECT_EQ(joint->segment, 2u);
    EXPECT_EQ(joint->t, 0);
    const auto before = path->SampleAtDistance(joint->distance - 1.e-4);
    const auto after = path->SampleAtDistance(joint->distance + 1.e-4);
    EXPECT_GT(before->tangent.Dot(after->tangent), 0.9999f);
}

TEST(Spline3, ClosedLoopWrapsBothWaysAndHasNoResidualRoll)
{
    const Vec3 knots[]{{0,0,0}, {2,1,-1}, {2,6,2}, {-3,2,1}, {-2,-1,3}, {0,0,0}};
    const auto loop = Spline3::FromCatmullRom(knots, true);
    ASSERT_TRUE(loop);
    EXPECT_TRUE(loop->Closed());
    EXPECT_EQ(loop->SegmentCount(), 5u);
    const double len = loop->Length();
    const auto first = loop->SampleAtDistance(0);
    const auto end = loop->SampleAtDistance(len-1.e-5);
    EXPECT_EQ(loop->SampleAtDistance(len)->position, first->position);
    EXPECT_LT(loop->SampleAtDistance(-0.5)->position.DistanceTo(
              loop->SampleAtDistance(3*len-0.5)->position), 1.e-5f);
    EXPECT_LT(first->position.DistanceTo(end->position), 2.e-5f);
    EXPECT_LT(first->up.DistanceTo(end->up), 1.e-4f);
    EXPECT_LT(first->tangent.DistanceTo(end->tangent), 1.e-4f);
    auto previous = *first;
    for (int i = 1; i <= 512; ++i)
    {
        const auto s = loop->SampleAtDistance(i*len/512);
        ASSERT_TRUE(s);
        CheckFrame(*s);
        EXPECT_GT(s->up.Dot(previous.up), 0.95f);
        previous = *s;
    }
}

TEST(Spline3, ParallelUpAndVerticalPathsGiveUsableFrames)
{
    const Vec3 points[]{{0,1,0}, {0,3,0}, {0,8,0}};
    for (Vec3 hint : {Vec3::Up(), Vec3{}, Vec3::Down()})
    {
        const auto path = Spline3::FromCatmullRom(points, false, hint);
        ASSERT_TRUE(path);
        const auto s = path->SampleAtDistance(3);
        EXPECT_LT(s->position.DistanceTo({0,4,0}), 1.e-5f);
        EXPECT_EQ(s->tangent, Vec3::Up());
        CheckFrame(*s);
    }
}

TEST(Spline3, ReversingCurveAndStationaryTangent)
{
    const CubicCurve3 curves[]{{{}, {1,0,0}, {1,0,0}, {}}};
    const auto path = Spline3::FromCurves(curves);
    ASSERT_TRUE(path);
    EXPECT_NEAR(path->Length(), 1.5, 1.e-6);
    const auto middle = path->SampleAtDistance(0.75);
    EXPECT_NEAR(middle->position.x, 0.75, 1.e-6);
    CheckFrame(*middle);
    const auto nearest = path->ClosestPoint({0.5625f, 1, 0});
    ASSERT_TRUE(nearest);
    EXPECT_NEAR(nearest->t, 0.25, 1.e-6);
    EXPECT_NEAR(nearest->distance, 0.5625, 1.e-6);
}

TEST(Spline3, ClosestPointChecksAllSegmentsIncludingTheLastEndpoint)
{
    const CubicCurve3 curves[]{Line({}, {4,0,0}), Line({4,0,0},{4,0,3}),
                               Line({4,0,3},{0,0,3})};
    const auto path = Spline3::FromCurves(curves);
    ASSERT_TRUE(path);
    const auto s = path->ClosestPoint({1,2,2.9f});
    ASSERT_TRUE(s);
    EXPECT_EQ(s->segment, 2u);
    EXPECT_NEAR(s->distance, 10, 1.e-5);
    EXPECT_LT(s->position.DistanceTo({1,0,3}), 1.e-5f);
    EXPECT_EQ(path->ClosestPoint({-2,0,3})->position, Vec3(0,0,3));
    EXPECT_EQ(path->ClosestPoint({-2,0,0})->distance, 0);
}

TEST(Spline3, ProjectionIsAtLeastAsGoodAsDenseSampling)
{
    std::mt19937 rng{912};
    std::uniform_real_distribution<float> d(-10,10);
    const auto random = [&] { return Vec3{d(rng),d(rng),d(rng)}; };
    for (int i = 0; i < 128; ++i)
    {
        SCOPED_TRACE(i);
        const CubicCurve3 c{random(),random(),random(),random()};
        const auto path = Spline3::FromCurves(std::span(&c, 1));
        ASSERT_TRUE(path);
        const auto p = random();
        const auto s = path->ClosestPoint(p);
        ASSERT_TRUE(s);
        float best = std::numeric_limits<float>::infinity();
        for (int j = 0; j <= 2048; ++j)
            best = std::min(best, c.Position(float(j)/2048).DistanceTo(p));
        EXPECT_LE(s->position.DistanceTo(p), best + 1.e-5f);
        EXPECT_LT(path->SampleAtDistance(s->distance)->position.DistanceTo(s->position), 1.e-5f);
        CheckFrame(*s);
    }
}

TEST(Spline3, ProjectionOnSelfCrossingPathChoosesFirstVisit)
{
    const CubicCurve3 segments[]{Line({-1,0,-1}, {1,0,1}), Line({1,0,1}, {-1,0,1}),
                                 Line({-1,0,1}, {1,0,-1})};
    const auto path = Spline3::FromCurves(segments);
    ASSERT_TRUE(path);
    const auto s = path->ClosestPoint({0,1,0});
    ASSERT_TRUE(s);
    EXPECT_EQ(s->segment, 0u);
    EXPECT_NEAR(s->distance, std::sqrt(2.), 1.e-6);
    EXPECT_LT(s->position.Length(), 1.e-6f);
}

TEST(Spline3, RejectsInvalidInputAndSkipsConstantCurves)
{
    const float inf = std::numeric_limits<float>::infinity();
    const Vec3 same[]{{1,0,0}, {1,0,0}};
    const Vec3 pair[]{{}, {1,0,0}};
    const Vec3 bad[]{{}, {0,inf,0}};
    EXPECT_FALSE(Spline3::FromCatmullRom({}));
    EXPECT_FALSE(Spline3::FromCatmullRom(same));
    EXPECT_FALSE(Spline3::FromCatmullRom(pair, true));
    EXPECT_FALSE(Spline3::FromCatmullRom(bad));
    EXPECT_FALSE(Spline3::FromCurves({}));
    const CubicCurve3 disconnected[]{Line({}, {1,0,0}), Line({2,0,0}, {3,0,0})};
    EXPECT_FALSE(Spline3::FromCurves(disconnected));
    const CubicCurve3 valid[]{CubicCurve3{}, Line({}, {0,0,1})};
    EXPECT_FALSE(Spline3::FromCurves(valid, true));
    const auto path = Spline3::FromCurves(valid);
    ASSERT_TRUE(path);
    EXPECT_EQ(path->SegmentCount(), 1u);
    EXPECT_FALSE(path->SampleAtDistance(inf));
    EXPECT_FALSE(path->ClosestPoint({0,inf,0}));
    CheckFrame(*path->SampleAtDistance(0));
}
} // namespace
