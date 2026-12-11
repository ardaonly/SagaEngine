// SPDX-License-Identifier: MPL-2.0
#include <SagaEngine/Math/Quat.h>
#include <gtest/gtest.h>
#include <limits>

using namespace SagaEngine::Math;

TEST(FromToRotation, MapsScaledAndOppositeDirections)
{
    const Vec3 from{2, -3, 1};
    for (Vec3 to : {from, from * -1.f, Vec3{-2.f, 3.0001f, -1.f}, Vec3{4, 1, -3}})
    {
        const auto q = Quat::FromToRotation(from, to);
        EXPECT_NEAR(q.NormSq(), 1.f, 1e-6f);
        EXPECT_LT((q.Rotate(from.Normalized()) - to.Normalized()).Length(), 1e-5f);
    }
}

TEST(FromToRotation, HandlesZeroAndExtremeFiniteMagnitudes)
{
    EXPECT_EQ(Quat::FromToRotation({}, Vec3::Up()), Quat::Identity());
    const float small = std::numeric_limits<float>::min();
    const float large = std::numeric_limits<float>::max();
    const auto q = Quat::FromToRotation({small, 0, 0}, {0, large, 0});
    EXPECT_LT((q.Rotate(Vec3::Right()) - Vec3::Up()).Length(), 1e-6f);
}
