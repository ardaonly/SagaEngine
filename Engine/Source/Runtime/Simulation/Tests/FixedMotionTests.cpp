// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/Simulation/FixedMotion.h"
#include "SagaEngine/Simulation/SimulationTick.h"
#include "SagaEngine/Simulation/WorldPartitionSystem.h"
#include "SagaEngine/Math/WorldCoordinates.h"
#include "SagaEngine/Simulation/Deterministic.h"
#include "SagaEngine/ECS/ComponentRegistry.h"
#include <gtest/gtest.h>

namespace
{
using namespace SagaEngine::Math::Deterministic;
using SagaEngine::Simulation::FixedMotion;
constexpr Fixed16 one = kFixed16Scale;

TEST(FixedMotion, PartitionedTicksPublishMovementBeforeZoneCallbacks)
{
    SagaEngine::Simulation::WorldPartitionSystem grid;
    ASSERT_TRUE(grid.TryConfigure({32,4,1}));
    FixedMotion state{};
    state.position.x = Fixed32::FromInt(1024000000);
    ASSERT_TRUE(grid.RegisterFixedEntity(7,state.position));
    int crossings = 0;
    grid.OnZoneEnter([&](auto id, const auto& zone) {
        ++crossings;
        EXPECT_EQ(id, 7u);
        EXPECT_EQ(zone.worldX, 31999999);
        EXPECT_EQ(grid.GetEntityCell(id), grid.TryFixedToGlobalCell(state.position));
    });
    FixedMotion replay = state;
    for (int i = 0; i < 60; ++i)
    {
        ASSERT_TRUE(grid.StepFixedMotion(7,state,{-one,0,0},9*one,60));
        ASSERT_TRUE(replay.Step({-one,0,0},9*one,60));
        EXPECT_EQ(state,replay);
    }
    EXPECT_EQ(crossings,1);
    EXPECT_EQ(state.position.x, Fixed32::FromInt(1023999991));
}

TEST(FixedMotion, RejectedPartitionedTickPreservesStateAndMembership)
{
    SagaEngine::Simulation::WorldPartitionSystem grid;
    ASSERT_TRUE(grid.TryConfigure({.5f,1,1}));
    FixedMotion state{};
    state.position.x = Fixed32::FromInt(1073741823);
    const auto before = state;
    EXPECT_FALSE(grid.StepFixedMotion(3,state,{one,0,0},one,60));
    ASSERT_TRUE(grid.RegisterFixedEntity(3,state.position));
    const auto cell = grid.GetEntityCell(3);
    EXPECT_FALSE(grid.StepFixedMotion(3,state,{one,0,0},one,1));
    EXPECT_FALSE(grid.StepFixedMotion(3,state,{one,0,0},one,0));
    EXPECT_EQ(before,state);
    EXPECT_EQ(cell,grid.GetEntityCell(3));
    state.position.x = {};
    EXPECT_FALSE(grid.StepFixedMotion(3,state,{one,0,0},one,60));
    EXPECT_EQ(cell,grid.GetEntityCell(3));
}

TEST(FixedMotion, CompleteSecondsAreExactAtDifferentTickRates)
{
    for (unsigned hz : {30u, 60u, 64u, 120u, 144u})
    {
        SagaEngine::Simulation::SimulationTick clock(hz);
        FixedMotion motion{};
        for (unsigned tick = 0; tick < hz*10; ++tick)
            ASSERT_TRUE(motion.Step({one/2, 0, -one/4}, 7*one, clock.TickRate()));
        EXPECT_EQ(motion.position.x, Fixed32::FromInt(35));
        EXPECT_EQ(motion.position.z, Fixed32::FromFixed16(-35*one/2));
        EXPECT_EQ(motion.remainder, (std::array<std::uint32_t,3>{}));
    }
}

TEST(FixedMotion, ReverseAndReplayPreserveFractionalState)
{
    FixedMotion motion{};
    ASSERT_TRUE(motion.Step({-one,0,0}, one, 60));
    const auto checkpoint = motion;
    ASSERT_NE(checkpoint.remainder[0], 0u);
    for (int i = 0; i < 79; ++i) ASSERT_TRUE(motion.Step({one,0,one}, one, 60));
    const auto finish = motion;
    for (int i = 0; i < 79; ++i) ASSERT_TRUE(motion.Step({-one,0,-one}, one, 60));
    EXPECT_EQ(motion, checkpoint);
    auto restored = checkpoint;
    for (int i = 0; i < 79; ++i) ASSERT_TRUE(restored.Step({one,0,one}, one, 60));
    EXPECT_EQ(restored, finish);
}

TEST(FixedMotion, InvalidStepNeverPartiallyUpdatesAxes)
{
    FixedMotion motion{};
    motion.position.z.raw = Fixed32::high;
    const auto original = motion;
    EXPECT_FALSE(motion.Step({one,0,0}, one, 0));
    EXPECT_FALSE(motion.Step({one,0,0}, -one, 60));
    EXPECT_FALSE(motion.Step({one,0,one}, one, 60));
    EXPECT_EQ(motion, original);
    ASSERT_TRUE(motion.Step({0,0,-one}, one, 60));
    const auto valid = motion;
    EXPECT_FALSE(motion.Step({}, one, 64));
    EXPECT_EQ(motion, valid);
    motion.remainder[1] = 60;
    EXPECT_FALSE(motion.Step({}, one, 60));
}

TEST(FixedMotion, RestoredWorldKeepsRemainderAndTickHashes)
{
    using SagaEngine::Simulation::WorldState;
    auto& registry = SagaEngine::ECS::ComponentRegistry::Instance();
    if (!registry.IsRegistered<FixedMotion>())
        registry.Register<FixedMotion>(12120, "TestFixedMotion");

    WorldState original;
    const auto handle = original.CreateEntity();
    FixedMotion start{};
    ASSERT_TRUE(start.Step({one,0,-one/2}, one, 60));
    ASSERT_NE(start.remainder[0], 0u);
    original.AddComponent<FixedMotion>(handle, start);
    auto restored = WorldState::Deserialize(original.Serialize());
    const auto local = restored.Resolve(handle.id);
    ASSERT_TRUE(restored.IsValid(local));
    auto* a = original.GetComponent<FixedMotion>(handle);
    auto* b = restored.GetComponent<FixedMotion>(local);
    ASSERT_NE(a, nullptr);
    ASSERT_NE(b, nullptr);
    EXPECT_EQ(*a, *b);
    SagaEngine::Simulation::Deterministic history;
    for (unsigned tick = 2; tick <= 600; ++tick)
    {
        const FixedVec3 axes{one/3,0,tick%2 ? one : -one};
        ASSERT_TRUE(a->Step(axes, one, 60));
        ASSERT_TRUE(b->Step(axes, one, 60));
        const auto hash = history.Record(tick, original);
        ASSERT_EQ(hash, restored.Hash());
        ASSERT_TRUE(history.Verify(tick, restored.Hash()));
    }
    ++b->remainder[0];
    EXPECT_NE(original.Hash(), restored.Hash());
}

TEST(FixedMotion, WorldPartitionAndCameraOriginKeepSubMetreMovement)
{
    using namespace SagaEngine::Simulation;
    constexpr int boundary = 1024000000;
    FixedMotion motion{};
    motion.position.x = Fixed32::FromInt(boundary) - Fixed32::FromFixed16(one/8);
    WorldPartitionSystem grid;
    ASSERT_TRUE(grid.RegisterWorldEntity(5, motion.position.ToWorld()));
    ASSERT_TRUE(motion.Step({one,0,0}, 15*one, 60));
    ASSERT_TRUE(grid.UpdateWorldPosition(5, motion.position.ToWorld()));
    EXPECT_EQ(grid.GetEntityZone(5), (ZoneId{1000000,0}));
    const SagaEngine::Math::WorldOrigin origin{{boundary,0,0}};
    const auto local = origin.ToLocal(motion.position.ToWorld());
    ASSERT_TRUE(local);
    EXPECT_EQ(local->x, 0.125f);
}
} // namespace
