// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/Simulation/WorldPartitionSystem.h"
#include "SagaEngine/Math/DeterministicVectors.h"
#include <gtest/gtest.h>
#include <algorithm>
#include <cmath>
#include <limits>
#include <random>

namespace
{
using namespace SagaEngine::Simulation;
using SagaEngine::Math::Vec3d;
using Ids = std::vector<SagaEngine::ECS::EntityId>;

TEST(WorldPartitionPrecision, FixedPositionsPreserveTheLastBitAcrossZoneTransitions)
{
    using namespace SagaEngine::Math::Deterministic;
    WorldPartitionSystem p;
    ASSERT_TRUE(p.TryConfigure({1024,3,1}));
    const auto edge = Fixed32::FromInt(1024000000);
    FixedPosition3 point{{edge.raw-1},{},{-edge.raw-1}};
    const GlobalCellId before{{999999,-1000001},{2,2}};
    const GlobalCellId after{{1000000,-1000000},{0,0}};
    EXPECT_EQ(p.TryFixedToGlobalCell(point), before);
    ASSERT_TRUE(p.RegisterFixedEntity(1,point));
    EXPECT_EQ(p.GetEntityCell(1), before);
    point.x = edge;
    point.z.raw = -edge.raw;
    ASSERT_TRUE(p.UpdateFixedPosition(1,point));
    EXPECT_EQ(p.GetEntityCell(1), after);
    EXPECT_TRUE(p.GetEntitiesInCell(before).empty());
    EXPECT_EQ(p.GetEntitiesInCell(after), (Ids{1}));
    EXPECT_EQ(FixedSubcellAt(Fixed32{-1}, 1.f, 32768), -1);
    EXPECT_EQ(FixedSubcellAt(Fixed32{Fixed32::low}, 1.f, 1), -2147483648LL);
    EXPECT_FALSE(FixedSubcellAt(edge, 0.f, 1));
}

TEST(WorldPartitionPrecision, NeighboursAcrossAllFourZones)
{
    WorldPartitionSystem p;
    ASSERT_TRUE(p.TryConfigure({40,4,1}));
    p.RegisterEntity(4, {-0.25f,0,-0.25f});
    p.RegisterEntity(3, {0.25f,0,-0.25f});
    p.RegisterEntity(2, {-0.25f,0,0.25f});
    p.RegisterEntity(1, {0.25f,0,0.25f});
    p.RegisterEntity(5, {22,0,4});
    const Ids neighbours{1,2,3,4};
    for (auto id : neighbours) EXPECT_EQ(p.GetEntitiesInInterestRange(id), neighbours);
    EXPECT_EQ(p.GetEntitiesInRadius({0,0,0}, 1), neighbours);
    EXPECT_EQ(p.GetEntitiesInRadius({0,0,0}, 0), (Ids{1}));
    EXPECT_EQ(p.LoadedZoneCount(), 4u);
    EXPECT_EQ(p.WorldToGlobalCell({-0.25f,0,-0.25f}), (GlobalCellId{{-1,-1},{3,3}}));
}

TEST(WorldPartitionPrecision, WorldMovementWithoutFloatRoundTrip)
{
    WorldPartitionSystem p;
    constexpr double boundary = 1024.0 * 1'000'000'000;
    const Vec3d before{boundary-0.125,0,-boundary-0.125};
    const Vec3d after{boundary+0.125,0,-boundary+0.125};
    ASSERT_EQ(float(before.x), float(after.x));
    ASSERT_TRUE(p.RegisterWorldEntity(1, before));
    ASSERT_TRUE(p.RegisterWorldEntity(2, after));
    EXPECT_EQ(p.GetEntityCell(1), (GlobalCellId{{999999999,-1000000001},{15,15}}));
    EXPECT_EQ(p.GetEntityCell(2), (GlobalCellId{{1000000000,-1000000000},{0,0}}));
    EXPECT_EQ(p.GetEntitiesInWorldRadius(before, 1), (Ids{1,2}));
    int enters = 0, exits = 0;
    p.OnZoneEnter([&](auto id, ZoneId zone) { ++enters; EXPECT_EQ(p.GetEntityZone(id), zone); });
    p.OnZoneExit([&](auto id, ZoneId old) {
        ++exits;
        EXPECT_NE(p.GetEntityZone(id), old);
        EXPECT_EQ(p.LoadedZoneCount(), 1u);
        EXPECT_EQ(p.GetEntitiesInWorldRadius(after, 0), (Ids{1,2}));
    });
    EXPECT_TRUE(p.UpdateWorldPosition(1, after));
    EXPECT_EQ(p.GetEntityCell(1), p.GetEntityCell(2));
    EXPECT_EQ(p.LoadedZoneCount(), 1u);
    EXPECT_EQ(p.LoadedCellCount(), 1u);
    EXPECT_EQ(enters, 1);
    EXPECT_EQ(exits, 1);
}

TEST(WorldPartitionPrecision, ExactBoundariesAndNonPowerOfTwoZones)
{
    WorldPartitionSystem p;
    ASSERT_TRUE(p.TryConfigure({10,3,1}));
    const double edge = 10.0 * 123456789;
    EXPECT_EQ(p.TryWorldToGlobalCell({edge,0,-edge}),
              (GlobalCellId{{123456789,-123456789},{0,0}}));
    EXPECT_EQ(p.TryWorldToGlobalCell({std::nextafter(edge,0.),0,std::nextafter(-edge,-2*edge)}),
              (GlobalCellId{{123456788,-123456790},{2,2}}));
    EXPECT_EQ(p.TryWorldToGlobalCell({-1e-25,0,0}), (GlobalCellId{{-1,0},{2,0}}));
    ASSERT_TRUE(p.TryConfigure({1024,16,1}));
    EXPECT_EQ(p.TryWorldToGlobalCell({std::nextafter(-64.,-65.),0,-64.}),
              (GlobalCellId{{-1,-1},{14,15}}));
}

TEST(WorldPartitionPrecision, ZoneLimitsAndLargeSparseRanges)
{
    WorldPartitionSystem p;
    ASSERT_TRUE(p.TryConfigure({32768,32768,std::numeric_limits<std::uint32_t>::max()}));
    constexpr double edge = 0x1p46;
    ASSERT_TRUE(p.RegisterWorldEntity(7, {edge-1,0,0}));
    ASSERT_TRUE(p.RegisterWorldEntity(1, {edge-2,0,0}));
    ASSERT_TRUE(p.RegisterWorldEntity(3, {-edge,0,0}));
    ASSERT_TRUE(p.RegisterWorldEntity(2, {0,0,0}));
    EXPECT_FALSE(p.RegisterWorldEntity(5, {edge,0,0}));
    EXPECT_EQ(p.GetEntityCell(7)->local.localX, 32767);
    EXPECT_EQ(p.GetEntitiesInWorldRadius({edge-1,0,0}, 1), (Ids{1,7}));
    EXPECT_EQ(p.GetEntitiesInInterestRange(7), (Ids{1,7}));
    EXPECT_EQ(p.GetEntitiesInWorldRadius({}, std::numeric_limits<double>::max()), (Ids{1,2,3,7}));
    EXPECT_EQ(p.GetEntitiesInWorldRadius({}, 1e13), (Ids{2}));
}

TEST(WorldPartitionPrecision, RadiusJustAboveAnEdgeIncludesTheNextCell)
{
    WorldPartitionSystem p;
    ASSERT_TRUE(p.TryConfigure({10,3,1}));
    ASSERT_TRUE(p.RegisterWorldEntity(1, {0,0,0}));
    ASSERT_TRUE(p.RegisterWorldEntity(2, {7,0,0}));
    // The nearest double to 10/3 is slightly larger than the actual width.
    EXPECT_EQ(p.GetEntitiesInWorldRadius({}, 10.0/3), (Ids{1,2}));
    EXPECT_EQ(p.GetEntitiesInWorldRadius({}, std::nextafter(10.0/3,0.)), (Ids{1}));
}

TEST(WorldPartitionPrecision, RejectionLeavesIndexIntact)
{
    WorldPartitionSystem p;
    EXPECT_FALSE(p.TryConfigure({0,16}));
    EXPECT_FALSE(p.TryConfigure({100,0}));
    EXPECT_FALSE(p.TryConfigure({100,32769}));
    EXPECT_FALSE(p.TryConfigure({INFINITY,16}));
    ASSERT_TRUE(p.RegisterWorldEntity(2, {100,0,-50}));
    const auto original = p.GetEntityCell(2);
    EXPECT_FALSE(p.RegisterWorldEntity(2, {}));
    EXPECT_FALSE(p.TryConfigure({32,4}));
    EXPECT_FALSE(p.UpdateWorldPosition(2, {1e30,0,0}));
    EXPECT_FALSE(p.UpdateWorldPosition(2, {0,NAN,0}));
    EXPECT_FALSE(p.UpdateWorldPosition(4, {}));
    EXPECT_FALSE(p.RegisterWorldEntity(4, {0,0,INFINITY}));
    EXPECT_EQ(p.GetEntityCell(2), original);
    EXPECT_EQ(p.RegisteredEntityCount(), 1u);
    EXPECT_EQ(p.GetConfig().zoneSize, 1024);
    EXPECT_TRUE(p.GetEntitiesInWorldRadius({}, -0.1).empty());
    EXPECT_TRUE(p.GetEntitiesInWorldRadius({}, INFINITY).empty());
    EXPECT_TRUE(p.GetEntitiesInWorldRadius({NAN,0,0}, 1).empty());
    p.UnregisterEntity(2);
    EXPECT_TRUE(p.TryConfigure({32,4}));
}

TEST(WorldPartitionPrecision, MovesAndRemovalPreserveOtherOccupants)
{
    WorldPartitionSystem p;
    ASSERT_TRUE(p.TryConfigure({10, 5, 1}));
    ASSERT_TRUE(p.RegisterWorldEntity(1, {0,0,0}));
    ASSERT_TRUE(p.RegisterWorldEntity(2, {0,0,0}));
    int exits = 0;
    p.OnZoneExit([&](auto, ZoneId) { ++exits; });
    for (int i = 0; i < 32; ++i)
    {
        ASSERT_TRUE(p.UpdateWorldPosition(1, {-1,0,0}));
        EXPECT_EQ(p.GetEntitiesInSameCell(2), (Ids{2}));
        EXPECT_EQ(p.GetEntitiesInInterestRange(2), (Ids{1,2}));
        ASSERT_TRUE(p.UpdateWorldPosition(1, {3,0,0}));
        EXPECT_EQ(p.LoadedCellCount(), 2u);
        ASSERT_TRUE(p.UpdateWorldPosition(1, {0,0,0}));
        EXPECT_EQ(p.LoadedCellCount(), 1u);
    }
    EXPECT_EQ(exits, 32);
    p.UnregisterEntity(1);
    EXPECT_EQ(p.GetEntitiesInSameCell(2), (Ids{2}));
    p.UnregisterEntity(2);
    EXPECT_EQ(p.LoadedZoneCount(), 0u);
    EXPECT_EQ(p.LoadedCellCount(), 0u);
    EXPECT_TRUE(p.TryConfigure({64,8}));
}

TEST(WorldPartitionPrecision, BothRangeStrategiesMatchGlobalCellReference)
{
    WorldPartitionSystem p;
    ASSERT_TRUE(p.TryConfigure({21,7,1}));
    std::mt19937 random{782};
    std::uniform_int_distribution<int> coord(-100,100);
    std::vector<std::pair<int,int>> occupied;
    for (unsigned id = 0; id < 500; ++id)
    {
        const int x = coord(random), z = coord(random);
        occupied.emplace_back(x,z);
        ASSERT_TRUE(p.RegisterWorldEntity(id+1, {3.0*x+1,0,3.0*z+1}));
    }
    for (int n = 0; n < 100; ++n)
    {
        const int x = coord(random), z = coord(random), radius = n%39;
        Ids expected;
        for (unsigned i = 0; i < occupied.size(); ++i)
            if (std::abs(occupied[i].first-x) <= radius && std::abs(occupied[i].second-z) <= radius)
                expected.push_back(i+1);
        EXPECT_EQ(p.GetEntitiesInWorldRadius({3.0*x,0,3.0*z}, 3.0*radius), expected);
    }
}
} // namespace
