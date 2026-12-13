// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/Math/DeterministicVectors.h"
#include <gtest/gtest.h>
#include <type_traits>

namespace
{
using namespace SagaEngine::Math::Deterministic;
constexpr Fixed16 one = kFixed16Scale;
constexpr auto min16 = std::numeric_limits<Fixed16>::min();
constexpr auto max16 = std::numeric_limits<Fixed16>::max();
constexpr Fixed32 lo{Fixed32::low}, hi{Fixed32::high}, rawUnit{1};

static_assert(sizeof(Fixed16) == 4 && sizeof(FixedVec3) == 12 && sizeof(FixedQuat) == 16);
static_assert(sizeof(Fixed32) == 8 && std::is_trivially_copyable_v<Fixed32>);
static_assert(sizeof(FixedPosition3) == 24);
static_assert(Fixed32::FromInt(min16) == lo);
static_assert(Fixed32::FromRatio(-1, 3)->raw == -1431655765);
static_assert(Fixed32::FromInt(4).Sqrt() == Fixed32::FromInt(2));
static_assert(SqrtFixed16(one) == one);
static_assert(FixedVec3{3,4,0}.Length() == 5);

TEST(FixedPoint, RotateDividesByOriginalSquaredNormBeforeRounding)
{
    for (auto q : {FixedQuat{0,46341,0,46341}, FixedQuat{0,1,0,1},
                   FixedQuat{0,min16,0,min16}})
    {
        EXPECT_EQ(q.Rotate({max16,0,0}), (FixedVec3{0,0,-max16}));
        EXPECT_EQ(q.Rotate({min16,1,0}), (FixedVec3{0,1,max16}));
    }
    // cos = 3/5 and sin = 4/5. Negative fractional components round down.
    EXPECT_EQ((FixedQuat{0,0,1,2}.Rotate({-1,0,0})), (FixedVec3{-1,-1,0}));
}

TEST(FixedPoint, NetworkAndSimulationRoundingRemainDistinct)
{
    for (float sign : {-1.f, 1.f})
    {
        const float half = sign * 0.5f / one;
        EXPECT_EQ(ToFixed16(half), int(sign));
        EXPECT_EQ(Quantize16(half, FixedRounding::TowardZero), 0);
    }
    EXPECT_EQ(Fixed32::FromFixed16(min16).ToFixed16(), min16);
    EXPECT_EQ(Fixed32::FromFixed16(max16).ToFixed16(), max16);
    EXPECT_EQ(Fixed32{-65535}.ToFixed16(), 0);
    EXPECT_EQ(lo.ToFixed16(), min16);
    EXPECT_EQ(hi.ToFixed16(), max16);
}

TEST(FixedPoint, OverflowReportsFailureOrSaturates)
{
    EXPECT_FALSE(hi.TryAdd(rawUnit));
    EXPECT_FALSE(lo.TrySubtract(rawUnit));
    EXPECT_FALSE(lo.TryAdd(lo));
    EXPECT_FALSE(hi.TrySubtract(lo));
    EXPECT_EQ(hi + rawUnit, hi);
    EXPECT_EQ(lo - rawUnit, lo);
    EXPECT_EQ(lo - lo, Fixed32{});
    EXPECT_EQ(lo + hi, Fixed32{-1});
    EXPECT_FALSE(lo.TryMultiply(Fixed32::FromInt(-1)));
    EXPECT_EQ(lo * Fixed32::FromInt(-1), hi);
    EXPECT_EQ(lo * hi, lo);
    EXPECT_EQ(lo * lo, hi);
    EXPECT_EQ(lo.TryMultiply(Fixed32::FromInt(1)), lo);
}

TEST(FixedPoint, MultiplyFloorsAndDivideTruncates)
{
    EXPECT_EQ((Fixed32{-1} * rawUnit).raw, -1);
    EXPECT_EQ((rawUnit * rawUnit).raw, 0);
    EXPECT_EQ((Fixed32::FromInt(-7) * Fixed32::FromFixed16(one/2)).ToDouble(), -3.5);
    EXPECT_EQ((hi * rawUnit).raw, 2147483647);
    EXPECT_EQ(lo.TryDivide(lo), Fixed32::FromInt(1));
    EXPECT_EQ(hi.TryDivide(lo), Fixed32{1-Fixed32::scale});
    EXPECT_EQ(lo.TryDivide(Fixed32::FromInt(1)), lo);
    EXPECT_FALSE(lo.TryDivide(Fixed32::FromInt(-1)));
    EXPECT_FALSE(hi.TryDivide(rawUnit));
    EXPECT_FALSE(rawUnit.TryDivide({}));
    EXPECT_FALSE(Fixed32::FromRatio(0,0));
}

TEST(FixedPoint, IntegerRootsAtBoundaries)
{
    EXPECT_FALSE(SqrtFixed16(-1));
    EXPECT_FALSE(lo.Sqrt());
    EXPECT_EQ(rawUnit.Sqrt()->raw, 65536);
    EXPECT_EQ(Fixed32::FromInt(2).Sqrt()->raw, 6074000999LL);
    EXPECT_EQ(hi.Sqrt()->raw, 199032864766430LL);
    EXPECT_EQ(SqrtFixed16(2*one), 92681);
    EXPECT_EQ(SqrtFixed16(max16), 11863283);
    EXPECT_EQ(Fixed32{}.Sqrt(), Fixed32{});
}

TEST(FixedPoint, NormalizationUsesUnsaturatedLength)
{
    EXPECT_FALSE(FixedVec3{}.Normalized());
    EXPECT_EQ((FixedVec3{1,0,0}.Normalized()), (FixedVec3{one,0,0}));
    const FixedVec3 v{min16,min16,min16};
    EXPECT_EQ(v.SquaredRaw(), 3ULL << 62);
    EXPECT_EQ(v.Length(), max16);
    EXPECT_EQ(v.Normalized(), (FixedVec3{-37837,-37837,-37837}));
    EXPECT_EQ((FixedVec3{3*one,4*one,0}.Normalized()), (FixedVec3{39322,52429,0}));
    EXPECT_EQ((FixedVec3{-one/2,0,0}.ClampToUnit()), (FixedVec3{-one/2,0,0}));
    const auto diagonal = FixedVec3{one,0,one}.ClampToUnit();
    EXPECT_EQ(diagonal, (FixedVec3{46340,0,46340}));
    EXPECT_LE(diagonal.SquaredRaw(), std::uint64_t(one)*one);
}

TEST(FixedPoint, QuaternionUsesAllFourSquaresAndRotatesWithoutIntermediateClipping)
{
    const FixedQuat worst{min16,min16,min16,min16};
    const auto unit = worst.Normalized();
    ASSERT_TRUE(unit);
    EXPECT_EQ(unit->x, -one/2);
    EXPECT_EQ(unit->w, -one/2);
    EXPECT_EQ(worst.Rotate({one,0,0}), (FixedVec3{0,one,0}));
    EXPECT_FALSE((FixedQuat{0,0,0,0}.Rotate({one,0,0})));
    EXPECT_EQ((FixedQuat{0,1,0,0}.Rotate({min16,4,max16})), (FixedVec3{max16,4,-max16}));
    EXPECT_EQ(FixedQuat::Identity().Rotate({min16,max16,1}), (FixedVec3{min16,max16,1}));
}
} // namespace
