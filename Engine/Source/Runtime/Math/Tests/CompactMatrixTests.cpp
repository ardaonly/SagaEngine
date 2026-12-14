// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/Math/Mat3x4.h"

#include <gtest/gtest.h>

#include <cmath>
#include <limits>
#include <type_traits>

namespace SagaEngine::Math
{
namespace
{
static_assert(sizeof(Mat3) == 36 && sizeof(Mat3x4) == 48);
static_assert(sizeof(Transform) == 40 && sizeof(Mat4) == 64 && sizeof(AffineTransform) == 64);
static_assert(std::is_trivially_copyable_v<Mat3x4> && std::is_standard_layout_v<Mat3x4>);
static_assert(Mat3x4{}.TransformPoint({1,2,3}) == Vec3(1,2,3));

TEST(CompactMatrix, ColumnsAndOrderMatchMat4)
{
    const Mat3 a{{1,2,3},{4,5,6},{7,8,10}};
    EXPECT_EQ(a.TransformVector({1,0,0}), a.xAxis);
    EXPECT_EQ(a.Transposed().xAxis, Vec3(1,4,7));
    EXPECT_EQ(a.Transposed().Transposed(), a);
    EXPECT_DOUBLE_EQ(a.Determinant(), -3.);
    const Mat3x4 map{a, {11,12,13}};
    const auto m = map.ToMat4();
    EXPECT_EQ(m.At(0,2), 7.f);
    EXPECT_EQ(m.At(2,3), 13.f);
    EXPECT_EQ(m.At(3,3), 1.f);
    EXPECT_EQ(map.TransformVector({1,0,0}), Vec3(1,2,3));
    EXPECT_EQ(map.TransformPoint({1,0,0}), Vec3(12,14,16));
    EXPECT_EQ(Mat3x4::TryFromMat4(m), map);
    EXPECT_EQ(Mat3x4::Identity() * map, map);
    EXPECT_EQ(map * Mat3x4::Identity(), map);
}

TEST(CompactMatrix, SignedScaleAndShearSurviveComposition)
{
    const Transform a{{3,2,1}, Quat::FromAxisAngle(Vec3::Up(), .55f), {-2,1,4}};
    const Transform b{{-1,4,2}, Quat::FromAxisAngle(Vec3::Right(), .78f), {.5f,2,3}};
    const auto compact = Mat3x4::FromTransform(a) * Mat3x4::FromTransform(b);
    const auto world = a.CombineWith(b);
    EXPECT_FALSE(world.TryToTransform());
    EXPECT_EQ(compact, Mat3x4::FromAffine(world));
    EXPECT_NEAR(compact.linear.Determinant(), -24., 1.e-5);
    const auto inverse = compact.TryInverse();
    ASSERT_TRUE(inverse);
    for (auto p : {Vec3{}, Vec3{2,-3,1}, Vec3{1,2,3}})
    {
        const auto expected = a.TransformPoint(b.TransformPoint(p));
        EXPECT_LT(compact.TransformPoint(p).DistanceTo(expected), 1.e-5f);
        EXPECT_LT(inverse->TransformPoint(expected).DistanceTo(p), 1.e-5f);
    }
}

TEST(CompactMatrix, MirroredNormalsRemainPerpendicularAndKeepTheirSign)
{
    const Mat3x4 xf{{{-2,0,0},{1,3,0},{0,1,.5f}}, {100,200,300}};
    const auto normal = xf.TryTransformNormal({1,0,0});
    ASSERT_TRUE(normal);
    EXPECT_LT(normal->x, 0);
    EXPECT_NEAR(normal->Length(), 1.f, 1.e-6f);
    EXPECT_NEAR(normal->Dot(xf.linear.yAxis), 0.f, 1.e-6f);
    EXPECT_NEAR(normal->Dot(xf.linear.zAxis), 0.f, 1.e-6f);
    const auto matrix = xf.linear.TryNormalMatrix();
    const auto inverse = xf.linear.TryInverse();
    ASSERT_TRUE(matrix && inverse);
    EXPECT_EQ(*matrix, inverse->Transposed());
    EXPECT_LT(matrix->xAxis.NormalizedOrZero(0.f).DistanceTo(*normal), 1.e-6f);
    EXPECT_FALSE(xf.TryTransformNormal({}));
    EXPECT_FALSE(xf.TryTransformNormal({0,NAN,1}));
}

TEST(CompactMatrix, RejectsInvalidMatricesWithoutDroppingPerspective)
{
    EXPECT_FALSE(Mat3x4::TryFromMat4(Mat4::PerspectiveRH_ZO(1.f,1.5f,.1f,100.f)));
    auto m = Mat4::Identity();
    m.At(3,0) = 1.e-20f;
    EXPECT_FALSE(Mat3x4::TryFromMat4(m));
    m.At(3,0) = 0;
    m.At(0,3) = std::numeric_limits<float>::infinity();
    EXPECT_FALSE(Mat3x4::TryFromMat4(m));
    for (const auto& bad : {Mat3::FromScale({0,1,1}), Mat3::FromScale({NAN,1,1}),
                            Mat3{{1,0,0},{1,1.e-8f,0},{0,0,1}}})
    {
        EXPECT_FALSE(bad.TryInverse());
        EXPECT_FALSE(bad.TryNormalMatrix());
        EXPECT_FALSE(bad.TryTransformNormal(Vec3::Up()));
    }
}

TEST(CompactMatrix, InversionIsRelativeToScaleAndChecksTranslation)
{
    for (float scale : {1.e-30f, 1.e30f})
    {
        const auto basis = Mat3::FromScale({scale,-scale,scale});
        const auto inverse = basis.TryInverse();
        ASSERT_TRUE(inverse);
        EXPECT_NEAR((basis * *inverse).xAxis.x, 1.f, 1.e-6f);
        const auto normal = basis.TryTransformNormal({0,1.e30f,0});
        ASSERT_TRUE(normal);
        EXPECT_EQ(*normal, Vec3::Down());
    }
    const Mat3x4 tooFar{Mat3::FromScale({1.e-30f,1,1}), {1.e30f,0,0}};
    EXPECT_TRUE(tooFar.linear.TryInverse());
    EXPECT_FALSE(tooFar.TryInverse());
}

TEST(CompactMatrix, RotatedNormalsAgreeWithTransformedTangents)
{
    for (int i = 0; i < 360; ++i)
    {
        const Transform parent{{1,2,3}, Quat::FromAxisAngle(Vec3::Up(), .27f), {3,1,2}};
        const Transform child{{}, Quat::FromAxisAngle(Vec3::Right(), float(i)*.017453293f), {2,3,.5f}};
        const auto world = parent.CombineWith(child);
        const auto normal = world.TryTransformNormal(Vec3::Up());
        ASSERT_TRUE(normal);
        const auto p = parent.TransformPoint(child.TransformPoint({}));
        const auto x = parent.TransformPoint(child.TransformPoint(Vec3::Right())) - p;
        const auto z = parent.TransformPoint(child.TransformPoint(Vec3::Back())) - p;
        EXPECT_LT(normal->DistanceTo(z.Cross(x).NormalizedOrZero(0.f)), 2.e-5f) << i;
    }
}
} // namespace
} // namespace SagaEngine::Math
