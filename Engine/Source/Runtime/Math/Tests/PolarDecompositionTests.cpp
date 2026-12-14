// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/Math/PolarDecomposition.h"

#include <gtest/gtest.h>

#include <cmath>
#include <limits>

namespace SagaEngine::Math
{
namespace
{
void ExpectClose(const Mat3& actual, const Mat3& expected, float tolerance = 2.e-6f)
{
    EXPECT_LT(actual.xAxis.DistanceTo(expected.xAxis), tolerance);
    EXPECT_LT(actual.yAxis.DistanceTo(expected.yAxis), tolerance);
    EXPECT_LT(actual.zAxis.DistanceTo(expected.zAxis), tolerance);
}

TEST(PolarDecompositionTests, IdentityAndHalfTurnsRecoverAProperRotation)
{
    for (const auto& axis : {Vec3::Right(), Vec3::Up(), Vec3::Back()})
    {
        for (const float angle : {0.f, .7f, 3.14159265f, -2.8f})
        {
            const auto r = Mat3::FromQuat(Quat::FromAxisAngle(axis, angle));
            const auto parts = TryPolarDecompose(r);
            ASSERT_TRUE(parts);
            EXPECT_FALSE(parts->IsMirrored());
            ExpectClose(parts->stretch, Mat3::Identity());
            ExpectClose(Mat3::FromQuat(parts->ClosestRotation()), r);
            EXPECT_NEAR(parts->ClosestRotation().NormSq(), 1.f, 1.e-6f);
        }
    }
}

TEST(PolarDecompositionTests, ShearHasAKnownClosedForm)
{
    // A = [[1,2],[0,1]]. Q rotates by -45 degrees.
    const Mat3 a{{1,0,0},{2,1,0},{0,0,1}};
    const auto parts = TryPolarDecompose(a);
    ASSERT_TRUE(parts);
    const float h = std::sqrt(.5f);
    ExpectClose(parts->orthogonal, {{h,-h,0},{h,h,0},{0,0,1}});
    ExpectClose(parts->stretch, {{h,h,0},{h,3*h,0},{0,0,1}});
    EXPECT_EQ(parts->stretch, parts->stretch.Transposed());
    EXPECT_NEAR(parts->principalStretches.x, std::sqrt(2.f)+1, 1.e-6f);
    EXPECT_NEAR(parts->principalStretches.y, 1, 1.e-6f);
    EXPECT_NEAR(parts->principalStretches.z, std::sqrt(2.f)-1, 1.e-6f);
    ExpectClose(parts->Recompose(), a);
}

TEST(PolarDecompositionTests, MirrorIsRemovedAlongLeastStretchOnlyForRotation)
{
    const auto a = Mat3::FromScale({-4,1,2});
    const auto parts = TryPolarDecompose(a);
    ASSERT_TRUE(parts);
    EXPECT_TRUE(parts->IsMirrored());
    EXPECT_EQ(parts->principalStretches, Vec3(4,2,1));
    EXPECT_EQ(parts->stretch, Mat3::FromScale({4,1,2}));
    EXPECT_EQ(parts->Recompose(), a);
    ExpectClose(Mat3::FromQuat(parts->ClosestRotation()), Mat3::FromScale({-1,-1,1}));

    const auto tied = TryPolarDecompose(Mat3::FromScale({-1,1,1}));
    ASSERT_TRUE(tied);
    EXPECT_TRUE(tied->IsMirrored());
    EXPECT_NEAR(Mat3::FromQuat(tied->ClosestRotation()).Determinant(), 1., 1.e-6);
}

TEST(PolarDecompositionTests, AffineChainPreservesTranslationAndAuthoredOrientation)
{
    const Transform parent{{1,2,3}, Quat::FromAxisAngle(Vec3::Up(), .6f), {3,1,2}};
    const Transform child{{4,1,0}, Quat::FromAxisAngle(Vec3::Back(), .7f), {2,1,1}};
    const auto world = parent.CombineWith(child);
    const auto original = world.rotation;
    ASSERT_FALSE(world.TryToTransform());
    const auto compact = Mat3x4::FromAffine(world);
    for (const auto& parts : {TryPolarDecompose(world), TryPolarDecompose(compact),
                              TryPolarDecompose(compact.ToMat4())})
    {
        ASSERT_TRUE(parts);
        EXPECT_EQ(parts->Recompose().position, world.position);
        ExpectClose(parts->Recompose().linear, world.Linear());
        EXPECT_GT(std::abs(parts->linear.stretch.xAxis.y), .1f);
    }
    EXPECT_EQ(world.rotation, original);
    EXPECT_FALSE(world.TryToTransform());
}

TEST(PolarDecompositionTests, RelativeThresholdWorksAcrossWorldScales)
{
    for (const float scale : {1.e-30f, 1.f, 1.e30f})
    {
        const auto a = Mat3::FromScale({scale,2*scale,-3*scale});
        const auto parts = TryPolarDecompose(a);
        ASSERT_TRUE(parts);
        EXPECT_TRUE(parts->IsMirrored());
        EXPECT_EQ(parts->Recompose(), a);
        EXPECT_FALSE(TryPolarDecompose(Mat3::FromScale({scale,scale,scale*1.e-7f})));
        EXPECT_TRUE(TryPolarDecompose(Mat3::FromScale({scale,scale,scale*1.e-5f})));
    }
}

TEST(PolarDecompositionTests, SubnormalShearMustNotRoundAwayTheStretch)
{
    const float tiny = std::numeric_limits<float>::denorm_min();
    // The singular values are proportional to the golden ratio and its
    // reciprocal. Neither can be represented accurately in units of tiny.
    EXPECT_FALSE(TryPolarDecompose(Mat3{{tiny,0,0},{tiny,tiny,0},{0,0,tiny}}));
}

TEST(PolarDecompositionTests, InvalidAndAmbiguousInputsFailWithoutFallback)
{
    EXPECT_FALSE(TryPolarDecompose(Mat3::FromScale({1,1,0})));
    EXPECT_FALSE(TryPolarDecompose(Mat3{{1,2,3},{2,4,6},{-1,2,3}}));
    EXPECT_FALSE(TryPolarDecompose(Mat3::FromScale({NAN,1,1})));
    EXPECT_FALSE(TryPolarDecompose(Mat3x4{{},{0,INFINITY,0}}));
    EXPECT_FALSE(TryPolarDecompose(Mat4::PerspectiveRH_ZO(1,1,.1f,10)));
    const float large = std::numeric_limits<float>::max();
    EXPECT_FALSE(TryPolarDecompose(Mat3{{large,large,0},{0,large,0},{0,0,large}}));
}

TEST(PolarDecompositionTests, KnownPrincipalFramesRecoverRotatedShearAndReflection)
{
    for (int i = 0; i < 360; ++i)
    {
        const float angle = float(i)*.017453293f;
        const auto u = Mat3::FromQuat(Quat::FromEuler(angle,.3f,-.2f));
        const auto v = Mat3::FromQuat(Quat::FromEuler(.4f,-angle,.7f));
        const bool mirror = (i % 2) == 0;
        const auto a = u * Mat3::FromScale({4,2,mirror ? -1.f : 1.f}) * v.Transposed();
        const auto parts = TryPolarDecompose(a);
        ASSERT_TRUE(parts) << i;
        EXPECT_EQ(parts->IsMirrored(), mirror);
        ExpectClose(parts->orthogonal.Transposed()*parts->orthogonal, Mat3{});
        ExpectClose(parts->stretch, v*Mat3::FromScale({4,2,1})*v.Transposed(), 4.e-6f);
        ExpectClose(Mat3::FromQuat(parts->ClosestRotation()), u*v.Transposed(), 4.e-6f);
        ExpectClose(parts->Recompose(), a);
    }
}
} // namespace
} // namespace SagaEngine::Math
