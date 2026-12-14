// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/Math/Math.h"
#include "SagaEngine/Math/DeterministicVectors.h"
#include "SagaEngine/Math/GeometryBatch.h"
#include "SagaEngine/Math/MathGLMBridge.h"
#include <gtest/gtest.h>
#include <limits>

namespace SagaEngine::Math
{
TEST(Geometry, AffineCompositionMatchesNestedPointsAndModelMatrix)
{
    static_assert(sizeof(Transform) == 40);
    const Vec3 p{1, -2, 3};
    for (const auto scale : {Vec3{2,1,1}, Vec3{-2,3,1}, Vec3{0,1,4}})
    for (const float angle : {0.f, .78539816f, 1.57079633f})
    {
        const Transform parent{{1,2,3}, Quat::FromAxisAngle(Vec3::Up(), .3f), scale};
        const Transform child{{3,0,1}, Quat::FromAxisAngle({0,0,1}, angle), {1,-2,1}};
        const auto world = parent.CombineWith(child);
        const auto expected = parent.TransformPoint(child.TransformPoint(p));
        EXPECT_LT((world.TransformPoint(p) - expected).Length(), 1.e-5f);
        EXPECT_LT((Mat4::FromAffine(world).TransformPoint(p) - expected).Length(), 1.e-5f);
        const auto inverse = world.TryInverse();
        if (scale.x == 0) { EXPECT_FALSE(inverse); continue; }
        ASSERT_TRUE(inverse);
        EXPECT_LT((inverse->TransformPoint(expected) - p).Length(), 1.e-5f);
        EXPECT_LT((parent.Inverse().TransformPoint(parent.TransformPoint(p)) - p).Length(), 1.e-5f);
    }
}

TEST(Geometry, AffineCompositionSupportsBothGroupingOrders)
{
    const Transform parent{{3,2,-1}, Quat::Identity(), {2,1,1}};
    const Transform leaf = Transform::FromPosition({1,-1,2});
    for (int i = 0; i < 360; ++i)
    {
        const Transform joint{{}, Quat::FromAxisAngle({0,0,1}, DegreesToRadians(float(i))), {1,-1,2}};
        const auto a = parent.CombineWith(joint).CombineWith(leaf);
        const auto b = parent.CombineWith(joint.CombineWith(leaf));
        EXPECT_LT((a.position - b.position).Length(), 1.e-5f);
        const auto local = a.TryToTransform();
        if (i % 90 == 0)
        {
            ASSERT_TRUE(local);
            EXPECT_LT((local->TransformPoint(Vec3::One()) - a.TransformPoint(Vec3::One())).Length(), 1.e-5f);
        }
        else { EXPECT_FALSE(local); }
    }
}

TEST(Geometry, CheckedInversesHandleTinyScaleAndLeaveOutputIntactOnFailure)
{
    Mat4 inverse;
    ASSERT_TRUE(Mat4::FromScale({.001f, .001f, -.001f}).InverseChecked(inverse));
    EXPECT_NEAR(inverse.At(2,2), -1000.f, .001f);
    const auto before = inverse;
    for (const float bad : {0.f, std::numeric_limits<float>::infinity(),
                            std::numeric_limits<float>::quiet_NaN()})
    {
        Transform local;
        local.scale.y = bad;
        EXPECT_FALSE(local.InverseTransformVector(Vec3::One()));
        EXPECT_FALSE(Mat4::FromTransform(local).InverseChecked(inverse));
        for (int i = 0; i < 16; ++i) EXPECT_EQ(inverse.data[i], before.data[i]);
    }
}

TEST(Geometry, ProjectiveInverseAndCornersIgnoreHomogeneousScale)
{
    const auto camera = Mat4::PerspectiveRH_ZO(1.f, 1.5f, .25f, 32.f);
    std::array<Vec3, 8> reference{};
    ASSERT_TRUE(FrustumCornersZO(camera, reference));
    for (float factor : {.001f, 1.e12f, -1.e-15f})
    {
        auto scaled = camera;
        for (auto& x : scaled.data) x *= factor;
        Mat4 inverse = scaled;
        ASSERT_TRUE(inverse.InverseChecked(inverse)) << factor;
        const auto identity = inverse * scaled;
        for (int i = 0; i < 16; ++i)
            EXPECT_NEAR(identity.data[i], Mat4{}.data[i], 2.e-5f);
        std::array<Vec3, 8> corners{};
        ASSERT_TRUE(FrustumCornersZO(scaled, corners)) << factor;
        for (int i = 0; i < 8; ++i)
            EXPECT_LT(corners[i].DistanceTo(reference[i]), .001f);
    }
    auto singular = camera;
    for (int c = 0; c < 4; ++c) singular.At(1,c) = singular.At(0,c);
    const auto before = reference;
    EXPECT_FALSE(FrustumCornersZO(singular, reference));
    EXPECT_EQ(reference, before);
}

TEST(Geometry, DependentRowsCannotProduceASpuriousProjectiveInverse)
{
    // Identical rows can leave a rounding residual inside a single cofactor.
    Mat4 m{1,0,0,0, 0,.84442186f,.25891674f,.84442186f,
                   0,.75795442f,.5112747f,.75795442f,
                   0,.4205716f,.40493414f,.4205716f};
    auto out = Mat4::FromTranslation({1,2,3});
    const auto before = out;
    EXPECT_FALSE(m.InverseChecked(out));
    for (int i = 0; i < 16; ++i) EXPECT_EQ(out.data[i], before.data[i]);
}

TEST(Geometry, ViewportQueriesRejectNonFiniteAndOverflowingParameters)
{
    const float inf = std::numeric_limits<float>::infinity();
    const Ray3 line{{},Vec3::Right()};
    EXPECT_FALSE(LinePlaneParameter(line, {inf,0,0}, Vec3::Right()));
    EXPECT_FALSE(LinePlaneParameter(line, {}, Vec3::Right(), -1));
    EXPECT_FALSE(ClosestLineSegment(line, {{0,inf,0},{1,1,0}}));
    EXPECT_FALSE(ClosestLineSegment(line, {{0,0,0},{0,1,0}}, NAN));
    const Aabb3 box{{1,0,0},{2,1,1}};
    EXPECT_FALSE(IntersectRay({{}, {1.e-39f,0,0}}, box));
    const Ray3 fast{{}, {1.e20f,0,0}};
    const auto hit = ClosestLineSegment(fast, {{2,-1,0},{2,1,0}});
    ASSERT_TRUE(hit);
    EXPECT_FLOAT_EQ(hit->s, .5f);
    EXPECT_FLOAT_EQ(hit->t, 2.e-20f);
    EXPECT_FLOAT_EQ(hit->distSq, 0.f);
    const auto t = LinePlaneParameter(fast, {2,0,0}, {1.e20f,0,0});
    ASSERT_TRUE(t);
    EXPECT_FLOAT_EQ(*t, 2.e-20f);
}

TEST(Motion, SpringPreservesSmallStepsAndRejectsInvalidUpdatesAtomically)
{
    Vec3 p{}, velocity{};
    StepSpring(p, velocity, {1.e8f,0,0}, 1.f, 1.e-4f);
    EXPECT_NEAR(p.x, .49996667f, 1.e-5f);
    const auto before = p, speed = velocity;
    StepSpring(p, velocity, {NAN,1,1}, 1.f, .5f);
    EXPECT_EQ(p, before);
    EXPECT_EQ(velocity, speed);
    const float large = std::numeric_limits<float>::max();
    p = {-large,0,0};
    velocity = {};
    StepSpring(p, velocity, {large,0,0}, 1.f, 1000.f);
    EXPECT_EQ(p, Vec3(large,0,0));
    EXPECT_EQ(velocity, Vec3{});
}

TEST(Geometry, GlmTransformUsesTheEngineMatrixConvention)
{
    const Transform t{{1,2,3}, Quat::FromAxisAngle(Vec3::Up(), .7f), {-1,2,3}};
    const auto matrix = Mat4::FromTransform(t);
    const auto glmMatrix = GlmBridge::ToGlm(t);
    for (int row = 0; row < 4; ++row)
        for (int col = 0; col < 4; ++col)
            EXPECT_EQ(glmMatrix[col][row], matrix.At(row,col));
}

TEST(Geometry, ScalarBoundaryContracts)
{
    const float inf = std::numeric_limits<float>::infinity();
    EXPECT_FALSE(ApproxEqualRelative(inf, 0));
    EXPECT_FALSE(ApproxEqualRelative(inf, -inf));
    EXPECT_TRUE(ApproxEqualRelative(inf, inf));
    EXPECT_FALSE(ApproxEqualRelative(NAN, NAN));
    EXPECT_TRUE(ApproxEqualRelative(1.f, 1.000001f, 0.00001f));
    EXPECT_LT(Repeat(-1e-8f, 1.f), 1.f);
    EXPECT_EQ(Repeat(-5.f, 3.f), 1.f);
    EXPECT_EQ(Repeat(-3.f, 3.f), 0.f);
    EXPECT_TRUE(std::isnan(Repeat(1.f, 0.f)));
    EXPECT_TRUE(std::isnan(WrapAnglePi(inf)));
    EXPECT_EQ(WrapAnglePi(1e-8f), 1e-8f);
    for (float x : {1e9f, -1e12f, 1e35f, std::numeric_limits<float>::max()})
    {
        const float angle = WrapAnglePi(x);
        EXPECT_LE(std::abs(angle), kPi);
        EXPECT_NEAR(angle, std::atan2(std::sin(double(x)), std::cos(double(x))), 2.e-7);
    }
}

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

namespace SagaEngine::Math
{
TEST(SurfaceQueries, SharedEdgeHasNoGapAndWeightsReconstructThePoint)
{
    const Triangle3 lower{{}, {1,0,0}, {1,1,0}};
    const Triangle3 upper{{}, {1,1,0}, {0,1,0}};
    for (const float x : {.4999f, .5f, .5001f})
    {
        const Ray3 ray{{x,.5f,2}, {0,0,-2}};
        const auto a = IntersectTriangle(ray, lower);
        const auto b = IntersectTriangle(ray, upper);
        EXPECT_EQ(a.has_value(), x >= .5f);
        EXPECT_EQ(b.has_value(), x <= .5f);
        ASSERT_TRUE(a || b);
        const auto& tri = a ? lower : upper;
        const auto hit = a ? *a : *b;
        const auto w = hit.weights;
        EXPECT_NEAR(w.x + w.y + w.z, 1, 1e-6f);
        EXPECT_FLOAT_EQ(hit.t, 1);
        const auto point = tri.a * w.x + tri.b * w.y + tri.c * w.z;
        EXPECT_LT(point.DistanceTo(ray.origin + ray.direction * hit.t), 1e-6f);
    }
}

TEST(SurfaceQueries, TwoSidedCornerParallelBehindAndDegenerate)
{
    const Triangle3 triangle{{}, Vec3::Up(), Vec3::Right()};
    EXPECT_TRUE(IntersectTriangle({{0,0,-1},{0,0,1}}, triangle));
    EXPECT_TRUE(IntersectTriangle({{1,0,1},{0,0,-1}}, triangle));
    EXPECT_FALSE(IntersectTriangle({{1,1,1},{0,0,-1}}, triangle));
    EXPECT_FALSE(IntersectTriangle({{0,0,1},{0,0,1}}, triangle));
    EXPECT_FALSE(IntersectTriangle({{0,0,1},Vec3::Up()}, triangle));
    EXPECT_FALSE(IntersectTriangle({{},{}}, triangle));
    EXPECT_FALSE(IntersectTriangle({{0,0,1},{0,0,-1}}, {{},{1,1,0},{2,2,0}}));
}

TEST(SurfaceQueries, SignedLineKeepsNegativeParameterAndClampsSegment)
{
    const Ray3 line{{}, {2,0,0}};
    EXPECT_EQ(LinePlaneParameter(line, {-4,0,0}, Vec3::Right()), -2.f);
    EXPECT_FALSE(LinePlaneParameter(line, {}, Vec3::Up()));
    const auto hit = ClosestLineSegment(line, {{-3,2,0},{-4,1,0}});
    ASSERT_TRUE(hit);
    EXPECT_FLOAT_EQ(hit->t, -2);
    EXPECT_FLOAT_EQ(hit->s, 1);
    EXPECT_FLOAT_EQ(hit->distSq, 1);
    EXPECT_FALSE(ClosestLineSegment(line, {{},Vec3::Right()}));
}

TEST(Motion, SpringMatchesSingleStepAtThirtySixtyAnd144Hz)
{
    const Vec3 target{3,-2,8};
    Vec3 reference{}, referenceVelocity{1,2,3};
    StepSpring(reference, referenceVelocity, target, 4, 1);
    for (int fps : {30,60,144})
    {
        Vec3 p{}, velocity{1,2,3};
        for (int i = 0; i < fps; ++i)
            StepSpring(p, velocity, target, 4, 1.f / float(fps));
        EXPECT_LT(p.DistanceTo(reference), 1e-5f);
        EXPECT_LT(velocity.DistanceTo(referenceVelocity), 2e-5f);
        StepSpring(p, velocity, target, 4, 100);
        EXPECT_EQ(p, target);
        EXPECT_EQ(velocity, Vec3{});
    }
}

TEST(Motion, TwistIsSignedAndInvariantToQuaternionSign)
{
    const auto q = Quat::FromAxisAngle(Vec3::Right(), .7f) * Quat::FromAxisAngle(Vec3::Up(), -.9f);
    for (auto rotation : {q, Quat{-q.x,-q.y,-q.z,-q.w}})
    {
        const auto parts = DecomposeSwingTwist(rotation, Vec3::Up());
        EXPECT_NEAR(parts.twistAngle, -.9f, 1e-6f);
        const auto restored = parts.swing * Quat::FromAxisAngle(Vec3::Up(), parts.twistAngle);
        EXPECT_NEAR(std::abs(restored.Dot(q)), 1, 1e-6f);
    }
    EXPECT_EQ(DecomposeSwingTwist({1,0,0,0}, Vec3::Up()).twistAngle, 0);
}
}
