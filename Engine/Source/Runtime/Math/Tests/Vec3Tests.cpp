// SPDX-License-Identifier: MPL-2.0
#include <SagaEngine/Math/MathConstants.h>
#include <SagaEngine/Math/Mat4.h>
#include <gtest/gtest.h>
#include <limits>

namespace
{
using namespace SagaEngine::Math;
constexpr float kLarge = std::numeric_limits<float>::max();
constexpr float kSmall = std::numeric_limits<float>::min();
constexpr float kInf = std::numeric_limits<float>::infinity();
constexpr float kNaN = std::numeric_limits<float>::quiet_NaN();

TEST(Vec3Tests, NormalizationRejectsInvalidInputsAndHonorsMinimum)
{
    const Vec3 v{3, 4, 0};
    EXPECT_TRUE(v.IsFinite());
    ASSERT_TRUE(v.TryNormalize(5));
    EXPECT_EQ(*v.TryNormalize(5), Vec3(0.6f, 0.8f, 0));
    EXPECT_FALSE(v.TryNormalize(5.01f));
    EXPECT_FALSE(Vec3{}.TryNormalize());
    for (Vec3 bad : {Vec3{kNaN, 1, 0}, Vec3{0, -kInf, 1}, Vec3{0, 1, kInf}})
    {
        EXPECT_FALSE(bad.IsFinite());
        EXPECT_FALSE(bad.TryNormalize());
        EXPECT_EQ(bad.NormalizedOrZero(0), Vec3{});
        EXPECT_FALSE(OrthonormalBasis(bad));
    }
}

TEST(Vec3Tests, DirectionsSurviveExtremeMagnitudes)
{
    for (float size : {kSmall, kLarge})
    {
        const Vec3 axis{size, size, 0};
        ASSERT_TRUE(axis.TryNormalize());
        EXPECT_NEAR(axis.TryNormalize()->Length(), 1, 1e-6f);
        EXPECT_EQ(Vec3::Right().Project(axis), Vec3(0.5f, 0.5f, 0));
        EXPECT_NEAR(Vec3(size, 0, 0).SignedAngle({0, size, 0}, {0, 0, size}), kHalfPi, 1e-6f);
    }
    EXPECT_EQ(Vec3(kLarge, 1, 0).Reflect(Vec3::Right()), Vec3(-kLarge, 1, 0));
}

TEST(Vec3Tests, ProjectionAndSlideSplitNormalAndTangent)
{
    const Vec3 v{3, -2, 4};
    for (Vec3 n : {Vec3{1, 2, -1}, Vec3{-3, -6, 3}, Vec3{0, 7, 0}})
    {
        const Vec3 normal = v.Project(n);
        const Vec3 slide = v.Slide(n);
        EXPECT_EQ(slide, v.ProjectOnPlane(n));
        EXPECT_LT((normal + slide).DistanceTo(v), 1e-6f);
        EXPECT_NEAR(slide.Dot(n), 0, 2e-6f);
        EXPECT_LT(normal.Cross(n).Length(), 1e-6f);
        EXPECT_LT(v.Reflect(n).DistanceTo(slide - normal), 1e-6f);
        EXPECT_LT(v.Reflect(n).Reflect(n).DistanceTo(v), 1e-6f);
    }
}

TEST(Vec3Tests, InvalidAxesDoNotChangeMotion)
{
    const Vec3 v{1, -2, 3};
    for (Vec3 n : {Vec3{}, Vec3{0, kNaN, 0}, Vec3{kInf, 1, 0}})
    {
        EXPECT_EQ(v.Project(n), Vec3{});
        EXPECT_EQ(v.Slide(n), v);
        EXPECT_EQ(v.Reflect(n), v);
        EXPECT_EQ(v.SignedAngle(Vec3::Up(), n), 0);
    }
}

TEST(Vec3Tests, SignedAngleUsesProjectedDirectionsAndAxisSign)
{
    const Vec3 a{4, 0, 10}, b{0, 2, -3}, axis{0, 0, 9};
    EXPECT_FLOAT_EQ(a.SignedAngle(b, axis), kHalfPi);
    EXPECT_FLOAT_EQ(b.SignedAngle(a, axis), -kHalfPi);
    EXPECT_FLOAT_EQ(a.SignedAngle(b, -axis), -kHalfPi);
    EXPECT_FLOAT_EQ(a.SignedAngle(-a, axis), kPi);
    EXPECT_EQ(a.SignedAngle(axis, axis), 0);
    EXPECT_EQ(Vec3{}.SignedAngle(a, axis), 0);
    EXPECT_EQ(a.SignedAngle({kInf, 0, 0}, axis), 0);
}

TEST(Vec3Tests, MoveTowardsStopsAtTargetAndHandlesWideDeltas)
{
    const Vec3 start{1, 2, 3}, target{4, 6, 3};
    EXPECT_EQ(start.MoveTowards(target, 2.5f), Vec3(2.5f, 4, 3));
    EXPECT_EQ(start.MoveTowards(target, 6), target);
    EXPECT_EQ(start.MoveTowards(target, -1), start);
    EXPECT_EQ(start.MoveTowards(start, 1), start);
    EXPECT_EQ(Vec3(-kLarge, 0, 0).MoveTowards({kLarge, 0, 0}, kLarge), Vec3{});
}

TEST(Vec3Tests, ClampMagnitudeOnlyShortens)
{
    const Vec3 v{0, -3, 4};
    EXPECT_EQ(v.ClampMagnitude(10), v);
    EXPECT_EQ(v.ClampMagnitude(2.5f), Vec3(0, -1.5f, 2));
    EXPECT_EQ(v.ClampMagnitude(-1), Vec3{});
    EXPECT_EQ(Vec3{}.ClampMagnitude(1), Vec3{});
    EXPECT_EQ(Vec3(0, kLarge, 0).ClampMagnitude(3), Vec3(0, 3, 0));
}

TEST(Vec3Tests, BasisIsOrthonormalAndRightHanded)
{
    EXPECT_FALSE(OrthonormalBasis({}));
    for (Vec3 n : {Vec3::Up(), Vec3::Left(), Vec3{3, -4, 7}, Vec3{kSmall, 0, kSmall}})
    {
        const auto basis = OrthonormalBasis(n);
        ASSERT_TRUE(basis);
        const auto [t, b, normal] = *basis;
        EXPECT_NEAR(t.Length(), 1, 1e-6f);
        EXPECT_NEAR(b.Length(), 1, 1e-6f);
        EXPECT_NEAR(normal.Length(), 1, 1e-6f);
        EXPECT_NEAR(t.Dot(b), 0, 1e-6f);
        EXPECT_LT(t.Cross(b).DistanceTo(normal), 1e-6f);
        EXPECT_GT(n.Dot(normal), 0);
    }
}

TEST(Vec3Tests, NearlyParallelUpDoesNotSkewView)
{
    const Vec3 forward{0.719891787f, 0.720474958f, -0.771690726f};
    const Vec3 up{0.719893694f, 0.720475972f, -0.771690905f};
    const auto view = Mat4::LookAtRH({}, forward, up);
    EXPECT_LT(view.TransformDirection(forward.Normalized()).DistanceTo(Vec3::Forward()), 1e-5f);
}

TEST(Vec3Tests, LookAtPreservesEyeAndForwardWhenUpIsParallel)
{
    const Vec3 eye{3, -4, 1}, target{5, 2, 9};
    for (Vec3 up : {Vec3{}, target - eye, eye - target, Vec3::Up()})
    {
        const auto view = Mat4::LookAtRH(eye, target, up);
        EXPECT_LT(view.TransformPoint(eye).Length(), 1e-5f);
        EXPECT_LT(view.TransformDirection((target - eye).Normalized()).DistanceTo(Vec3::Forward()), 1e-5f);
        const auto right = view.TransformDirection(Vec3::Right());
        const auto top = view.TransformDirection(Vec3::Up());
        EXPECT_LT(right.Cross(top).DistanceTo(view.TransformDirection(Vec3::Back())), 1e-5f);
        EXPECT_NEAR(right.Length(), 1, 1e-5f);
    }
    const auto view = Mat4::LookAtRH(eye, eye, Vec3::Up());
    EXPECT_EQ(view.TransformPoint(eye), Vec3{});
    EXPECT_EQ(view.TransformDirection(Vec3::Forward()), Vec3::Forward());
}
} // namespace
