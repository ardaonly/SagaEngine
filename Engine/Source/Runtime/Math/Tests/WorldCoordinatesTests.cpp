// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/Math/Math.h"
#include <gtest/gtest.h>
#include <limits>

namespace
{
using namespace SagaEngine::Math;
constexpr double farX = 1'000'000'000'000.0;

TEST(WorldCoordinates, SubtractBeforeNarrowing)
{
    const WorldOrigin origin{{farX, 100, -farX}};
    const Vec3d absolute{farX+0.125, 99.5, -farX-0.25};
    ASSERT_EQ(float(absolute.x), float(origin.position.x));
    const auto p = origin.ToLocal(absolute);
    ASSERT_TRUE(p);
    EXPECT_EQ(*p, (Vec3{0.125f, -0.5f, -0.25f}));
    EXPECT_EQ(origin.ToWorld(*p), absolute);
    EXPECT_DOUBLE_EQ(absolute.DistanceTo(origin.position), std::sqrt(0.328125));
    EXPECT_FALSE(origin.ToLocal({1.e100, 0, 0}));
    EXPECT_FALSE(origin.ToWorld({std::numeric_limits<float>::infinity(), 0, 0}));
}

TEST(WorldCoordinates, OriginShiftPreservesHistoryAndHasHysteresis)
{
    WorldOrigin origin{{farX,0,-farX}, 7};
    const Vec3d object{farX+100.125, 1, -farX-30.75};
    const auto cached = origin.ToLocal(object);
    ASSERT_TRUE(cached);
    EXPECT_FALSE(RebaseNear(origin, origin.position + Vec3d{63.99,0,0}, 64));
    const auto shift = RebaseNear(origin, object, 64);
    ASSERT_TRUE(shift);
    EXPECT_EQ(shift->previous.generation, 7u);
    EXPECT_EQ(origin.generation, 8u);
    EXPECT_EQ(origin.position, (Vec3d{farX+128, 0, -farX}));
    EXPECT_EQ(shift->Rebase(*cached), origin.ToLocal(object));
    EXPECT_FALSE(RebaseNear(origin, {farX+95.9,0,-farX}, 64));
    EXPECT_FALSE(RebaseNear(origin, {}, 0));
    EXPECT_FALSE(RebaseNear(origin, {NAN,0,0}, 1));
    EXPECT_EQ(origin.generation, 8u);
    origin.generation = std::numeric_limits<std::uint64_t>::max();
    EXPECT_FALSE(RebaseNear(origin, {}, 64));
}

TEST(WorldCoordinates, LocalTransformPreservesOrientationAndSignedScale)
{
    const WorldOrigin origin{{-farX, 0, farX}};
    const Transform t{{1.25f, -10, 3}, Quat::FromAxisAngle(Vec3::Up(), 0.7f), {-1,2,3}};
    const auto world = WorldTransform::FromLocal(origin, t);
    ASSERT_TRUE(world);
    EXPECT_EQ(world->ToLocal(origin), t);
    auto bad = *world;
    bad.rotation = {0,0,0,0};
    EXPECT_FALSE(bad.ToLocal(origin));
    bad = *world;
    bad.scale.y = std::numeric_limits<float>::infinity();
    EXPECT_FALSE(bad.ToLocal(origin));
}

TEST(WorldCoordinates, BoundsRoundOutwards)
{
    const WorldOrigin origin{{farX, 0, 0}};
    const WorldAabb box{{farX+0.25, 1.00000009, -1.00000001},
                        {farX+0.5, 1.00000013, -1.0}};
    const auto local = box.ToLocal(origin);
    ASSERT_TRUE(local);
    EXPECT_EQ(local->min.x, 0.25f);
    EXPECT_LE(local->min.y, box.min.y);
    EXPECT_GE(local->max.y, box.max.y);
    EXPECT_LE(local->min.z, box.min.z);
    EXPECT_GE(local->max.z, box.max.z);
    EXPECT_FALSE((WorldAabb{box.max, box.min}.ToLocal(origin)));
}

TEST(WorldCoordinates, HalfOpenGridAndExtremeValues)
{
    EXPECT_EQ(GridAxisAt(-1e-30, 1024), -1);
    EXPECT_EQ(GridAxisAt(-64, 64), -1);
    EXPECT_EQ(GridAxisAt(std::nextafter(-64., -65.), 64), -2);
    EXPECT_EQ(GridAxisAt(std::nextafter(farX, 0.), 1), 999999999999LL);
    EXPECT_EQ(GridAxisAt(-0x1p63, 1), std::numeric_limits<std::int64_t>::min());
    EXPECT_FALSE(GridAxisAt(0x1p63, 1));
    EXPECT_FALSE(GridAxisAt(1, 0));
    EXPECT_FALSE(GridAxisAt(NAN, 1));
    EXPECT_FALSE(GridAxisAt(1, std::numeric_limits<double>::infinity()));
    EXPECT_EQ(WorldCellAt({farX+0.125,-0.125,3}, 0.125), (GridCell3{8000000000001LL,-1,24}));
}
} // namespace

TEST(WorldCoordinates, LegacyGridClipsWithoutWrappingOrRepeatingNeighbours)
{
    using namespace SagaEngine::Math;
    const auto low = std::numeric_limits<std::int32_t>::min();
    const auto high = std::numeric_limits<std::int32_t>::max();
    EXPECT_EQ(GridAxisAt32(1.e30f, .1f), high);
    EXPECT_EQ(GridAxisAt32(-1.e30f, .1f), low);
    EXPECT_EQ(GridAxisAt32(NAN, 1.f), 0);
    int count = 0;
    VisitGridSquare32(low, high, 1, [&](std::int32_t x, std::int32_t z) {
        EXPECT_LE(x, low+1);
        EXPECT_GE(z, high-1);
        ++count;
    });
    EXPECT_EQ(count, 4);
}
