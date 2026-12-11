// SPDX-License-Identifier: MPL-2.0

#include "SagaEngine/Math/DeterministicMath.h"
#include "SagaEngine/Math/MathConstants.h"
#include "SagaEngine/Math/Quat.h"
#include "SagaEngine/Math/Vec3.h"

#include <gtest/gtest.h>

#include <cmath>
#include <limits>

namespace SagaEngine::Math {
namespace {

TEST(DeterministicMathTests, FixedPointArithmeticHasExactExpectedBits)
{
    constexpr auto oneAndHalf = Deterministic::ToFixed16(1.5f);
    constexpr auto minusTwo = Deterministic::ToFixed16(-2.0f);

    static_assert(oneAndHalf == 98304);
    static_assert(minusTwo == -131072);
    static_assert(Deterministic::Multiply(oneAndHalf, minusTwo) == -196608);

    EXPECT_FLOAT_EQ(Deterministic::FromFixed16(
        Deterministic::Add(oneAndHalf, minusTwo)), -0.5f);
}

TEST(DeterministicMathTests, ScalarPrimitivesRespectKnownBoundaryValues)
{
    ASSERT_TRUE(Deterministic::LockRoundingModeToNearest());
    EXPECT_TRUE(Deterministic::IsRoundingModeDeterministic());
    EXPECT_FLOAT_EQ(Deterministic::Sqrt(0.0f), 0.0f);
    EXPECT_FLOAT_EQ(Deterministic::Sqrt(4.0f), 2.0f);
    EXPECT_NEAR(Deterministic::Sin(0.0f), 0.0f, 1.0e-6f);
    EXPECT_NEAR(Deterministic::Cos(0.0f), 1.0f, 1.0e-5f);
    EXPECT_NEAR(Deterministic::Atan2(0.0f, -1.0f), kPi, 1.0e-4f);
}

TEST(DeterministicMathTests, TrigAcrossAllQuadrants)
{
    for (int step = -1024; step <= 1024; ++step)
    {
        const float x = step * (kPi / 1024.0f);
        const float sine = Deterministic::Sin(x);
        const float cosine = Deterministic::Cos(x);
        ASSERT_NEAR(sine, std::sin(double(x)), 1e-7) << x;
        ASSERT_NEAR(cosine, std::cos(double(x)), 1e-7) << x;
        ASSERT_NEAR(sine * sine + cosine * cosine, 1.f, 2e-7f) << x;
    }
}

TEST(DeterministicMathTests, TrigReducesLargeFiniteAngles)
{
    for (const float x : {1e9f, -1e9f, 1e20f, -1e20f, std::numeric_limits<float>::max(),
                          std::numeric_limits<float>::lowest()})
    {
        EXPECT_NEAR(Deterministic::Sin(x), std::sin(double(x)), 1e-7) << x;
        EXPECT_NEAR(Deterministic::Cos(x), std::cos(double(x)), 1e-7) << x;
    }
}

TEST(DeterministicMathTests, TrigHandlesZeroAndNonFiniteAngles)
{
    EXPECT_TRUE(std::signbit(Deterministic::Sin(-0.0f)));
    EXPECT_EQ(Deterministic::Cos(-0.0f), 1.f);
    constexpr float infinity = std::numeric_limits<float>::infinity();
    for (const float x : {infinity, -infinity, std::numeric_limits<float>::quiet_NaN()})
    {
        EXPECT_TRUE(std::isnan(Deterministic::Sin(x)));
        EXPECT_TRUE(std::isnan(Deterministic::Cos(x)));
    }
}

TEST(DeterministicMathTests, QuaternionRotationPreservesVectorLength)
{
    const auto rotation = Quat::FromAxisAngle(Vec3::Up(), kHalfPi);
    const Vec3 input{1.0f, 0.0f, 0.0f};
    const auto output = rotation.Rotate(input);

    EXPECT_NEAR(output.Length(), input.Length(), 1.0e-5f);
    EXPECT_NEAR(output.x, 0.0f, 1.0e-5f);
    EXPECT_NEAR(output.z, -1.0f, 1.0e-5f);
}

TEST(DeterministicMathTests, EulerAnglesRoundTripThroughQuaternion)
{
    const Vec3 cases[] = {{0.3f, -1.1f, 2.0f}, {-0.7f, 2.9f, -0.4f}, {0.0f, 0.0f, 1.2f}};
    for (const auto& angles : cases)
    {
        const auto rotation = Quat::FromEuler(angles.x, angles.y, angles.z);
        const auto back = rotation.ToEulerAngles();
        EXPECT_NEAR(back.x, angles.x, 1.0e-4f);
        EXPECT_NEAR(back.y, angles.y, 1.0e-4f);
        EXPECT_NEAR(back.z, angles.z, 1.0e-4f);
    }
    const auto locked = Quat::FromEuler(kHalfPi, 0.5f, 0.0f).ToEulerAngles();
    EXPECT_NEAR(locked.x, kHalfPi, 1.0e-3f);
    EXPECT_NEAR(locked.y, 0.5f, 1.0e-3f);
}

} // namespace
} // namespace SagaEngine::Math
