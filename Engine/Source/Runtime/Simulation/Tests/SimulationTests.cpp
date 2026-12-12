// SPDX-License-Identifier: MPL-2.0
/// @file SimulationTests.cpp
/// @brief Unit tests for WorldState, SimulationTick, Deterministic, and Authority.

#include "SagaEngine/ECS/ComponentRegistry.h"
#include "SagaEngine/Physics/PhysicsWorld.h"
#include "SagaEngine/Simulation/WorldState.h"
#include "SagaEngine/Simulation/SimulationTick.h"
#include "SagaEngine/Simulation/Deterministic.h"
#include "SagaEngine/Simulation/Authority.h"
#include "SagaEngine/Simulation/WorldPartitionSystem.h"

#include <gtest/gtest.h>
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <limits>
#include <span>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

// ─── Test component types ─────────────────────────────────────────────────────

struct PositionComponent
{
    float x{0.f};
    float y{0.f};
    float z{0.f};
};
static_assert(std::is_trivially_copyable_v<PositionComponent>);

struct HealthComponent
{
    int32_t current{100};
    int32_t max{100};
};
static_assert(std::is_trivially_copyable_v<HealthComponent>);

struct VelocityComponent
{
    float vx{0.f};
    float vy{0.f};
};
static_assert(std::is_trivially_copyable_v<VelocityComponent>);

// ─── Test fixture: registers components once, resets registry after suite ────

// Test-only component ids start at 1000; 1-999 belong to engine components.
constexpr SagaEngine::ECS::ComponentTypeId kPositionId = 1001;
constexpr SagaEngine::ECS::ComponentTypeId kHealthId = 1002;
constexpr SagaEngine::ECS::ComponentTypeId kVelocityId = 1003;

class SimulationTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        auto& reg = SagaEngine::ECS::ComponentRegistry::Instance();
        if (!reg.IsRegistered<PositionComponent>())
            reg.Register<PositionComponent>(kPositionId, "PositionComponent");
        if (!reg.IsRegistered<HealthComponent>())
            reg.Register<HealthComponent>(kHealthId, "HealthComponent");
        if (!reg.IsRegistered<VelocityComponent>())
            reg.Register<VelocityComponent>(kVelocityId, "VelocityComponent");
    }
};

namespace {

SagaEngine::Simulation::ZoneConfig MakeTestPartitionConfig()
{
    SagaEngine::Simulation::ZoneConfig config;
    config.zoneSize = 40.f;
    config.cellsPerZoneAxis = 4;
    config.interestRadiusCells = 1;
    return config;
}

bool ContainsEntity(const std::vector<SagaEngine::ECS::EntityId>& entities,
                    SagaEngine::ECS::EntityId entityId)
{
    return std::find(entities.begin(), entities.end(), entityId) != entities.end();
}

} // namespace

// ─── ComponentRegistry ────────────────────────────────────────────────────────

TEST_F(SimulationTest, Registry_IdIsStableAcrossLookups)
{
    auto& reg = SagaEngine::ECS::ComponentRegistry::Instance();
    EXPECT_EQ(reg.GetId<PositionComponent>(), kPositionId);
    EXPECT_EQ(reg.GetId<PositionComponent>(), kPositionId);
    EXPECT_EQ(reg.GetId<HealthComponent>(),   kHealthId);
    EXPECT_EQ(reg.GetId<VelocityComponent>(), kVelocityId);
}

TEST_F(SimulationTest, Registry_CollisionThrows)
{
    auto& reg = SagaEngine::ECS::ComponentRegistry::Instance();
    struct AnotherType { int x; };
    EXPECT_THROW(reg.Register<AnotherType>(kPositionId, "AnotherType"), std::logic_error);
}

TEST_F(SimulationTest, Registry_UnregisteredTypeThrows)
{
    struct NeverRegistered { float q; };
    auto& reg = SagaEngine::ECS::ComponentRegistry::Instance();
    EXPECT_THROW(
        { (void)reg.GetId<NeverRegistered>(); },
        std::logic_error);
}

TEST_F(SimulationTest, Registry_IsRegisteredPredicate)
{
    struct AlsoNeverRegistered { double d; };
    auto& reg = SagaEngine::ECS::ComponentRegistry::Instance();
    EXPECT_TRUE(reg.IsRegistered<PositionComponent>());
    EXPECT_FALSE(reg.IsRegistered<AlsoNeverRegistered>());
}

TEST_F(SimulationTest, Registry_NamesAreReturned)
{
    auto& reg = SagaEngine::ECS::ComponentRegistry::Instance();
    EXPECT_EQ(reg.GetName(kPositionId), "PositionComponent");
    EXPECT_EQ(reg.GetName(kHealthId), "HealthComponent");
    EXPECT_EQ(reg.GetName(9999), "<unknown>");
}

// ─── WorldState – entity lifecycle ────────────────────────────────────────────

TEST_F(SimulationTest, WorldState_CreateAndIsAlive)
{
    SagaEngine::Simulation::WorldState world;
    const auto handle = world.CreateEntity();
    EXPECT_TRUE(handle.IsValid());
    EXPECT_TRUE(world.IsAlive(handle.id));
    EXPECT_EQ(world.EntityCount(), 1u);
}

TEST_F(SimulationTest, WorldState_DestroyEntityRemovesIt)
{
    SagaEngine::Simulation::WorldState world;
    const auto handle = world.CreateEntity();
    world.DestroyEntity(handle.id);
    EXPECT_FALSE(world.IsAlive(handle.id));
    EXPECT_FALSE(world.IsValid(handle));
    EXPECT_EQ(world.EntityCount(), 0u);
}

TEST_F(SimulationTest, WorldState_DestroyedIdGetsRecycledWithNewVersion)
{
    SagaEngine::Simulation::WorldState world;
    const auto h1 = world.CreateEntity();
    world.DestroyEntity(h1.id);

    const auto h2 = world.CreateEntity();
    EXPECT_EQ(h1.id, h2.id);
    EXPECT_NE(h1.version, h2.version);
    EXPECT_FALSE(world.IsValid(h1));
    EXPECT_TRUE(world.IsValid(h2));
}

TEST_F(SimulationTest, HandlesCannotCrossWorldsOrRecycledSlots)
{
    SagaEngine::Simulation::WorldState a, b;
    const auto first = a.CreateEntity();
    const auto foreign = b.CreateEntity();
    ASSERT_EQ(first.id, foreign.id);
    ASSERT_EQ(first.version, foreign.version);
    EXPECT_NE(first, foreign);
    EXPECT_FALSE(a.IsValid(foreign));
    ASSERT_TRUE(a.DestroyEntity(first));
    EXPECT_FALSE(a.Resolve(first.id).IsValid());
    const auto current = a.CreateEntity();
    ASSERT_EQ(first.id, current.id);
    const auto other = b.CreateEntity();
    ASSERT_TRUE(b.DestroyEntity(foreign));
    const auto sameSlot = b.CreateEntity();
    ASSERT_EQ(current.version, sameSlot.version);
    ASSERT_EQ(current.id, sameSlot.id);
    a.AddComponent<HealthComponent>(current, {75, 100});
    const auto& read = a;
    for (const auto invalid : {first, sameSlot, other, SagaEngine::ECS::EntityHandle{}})
    {
        EXPECT_FALSE(a.IsValid(invalid));
        EXPECT_FALSE(a.DestroyEntity(invalid));
        EXPECT_FALSE(a.HasComponent<HealthComponent>(invalid));
        EXPECT_EQ(a.GetComponent<HealthComponent>(invalid), nullptr);
        EXPECT_EQ(read.GetComponent<HealthComponent>(invalid), nullptr);
        EXPECT_THROW(a.AddComponent<HealthComponent>(invalid), std::logic_error);
        a.RemoveComponent<HealthComponent>(invalid);
    }
    ASSERT_TRUE(a.HasComponent<HealthComponent>(current));
    EXPECT_EQ(read.GetComponent<HealthComponent>(current)->current, 75);
    a.RemoveComponent<HealthComponent>(current);
    EXPECT_FALSE(a.HasComponent<HealthComponent>(current));
}

TEST_F(SimulationTest, CopiesAndSavedWorldsHaveLocalHandlesButIdenticalState)
{
    using SagaEngine::Simulation::WorldState;
    WorldState world;
    const auto entity = world.CreateEntity();
    world.AddComponent<HealthComponent>(entity, {13, 100});
    const auto bytes = world.Serialize();
    const auto copy = world;
    const auto restored = WorldState::Deserialize(bytes);
    WorldState assigned;
    const auto previous = assigned.CreateEntity();
    assigned = world;
    EXPECT_FALSE(assigned.IsValid(previous));
    for (const WorldState* other : {&copy, &restored, &std::as_const(assigned)})
    {
        EXPECT_FALSE(other->IsValid(entity));
        const auto local = other->Resolve(entity.id);
        ASSERT_TRUE(other->IsValid(local));
        EXPECT_FALSE(world.IsValid(local));
        EXPECT_EQ(other->Serialize(), bytes);
        EXPECT_EQ(other->Hash(), world.Hash());
    }
    EXPECT_NE(copy.Resolve(entity.id), restored.Resolve(entity.id));
}

TEST_F(SimulationTest, HandlesFollowMovesAndNeverReviveInMovedFromWorld)
{
    SagaEngine::Simulation::WorldState source, target;
    const auto original = source.CreateEntity();
    const auto previous = target.CreateEntity();
    auto moved = std::move(source);
    EXPECT_TRUE(moved.IsValid(original));
    EXPECT_EQ(source.EntityCount(), 0u);
    EXPECT_NE(source.CreateEntity(), original);
    target = std::move(moved);
    EXPECT_TRUE(target.IsValid(original));
    EXPECT_FALSE(target.IsValid(previous));
    EXPECT_EQ(moved.EntityCount(), 0u);
    EXPECT_NE(moved.CreateEntity(), original);
}

TEST_F(SimulationTest, DraftHandlesCannotEscapeOrReplaceTheOriginalWorld)
{
    SagaEngine::Simulation::WorldState world;
    const auto original = world.CreateEntity();
    SagaEngine::ECS::EntityHandle draftHandle;
    ASSERT_TRUE(world.TryUpdate([&](auto& draft) {
        draftHandle = draft.CreateEntity();
        return true;
    }));
    EXPECT_FALSE(world.IsValid(draftHandle));
    EXPECT_TRUE(world.IsAlive(draftHandle.id));
    EXPECT_TRUE(world.IsValid(original));
    EXPECT_FALSE(world.TryUpdate([](auto& draft) {
        draft = SagaEngine::Simulation::WorldState{};
        return true;
    }));
    EXPECT_TRUE(world.IsValid(original));
    EXPECT_EQ(world.EntityCount(), 2u);
}

TEST_F(SimulationTest, WorldState_DestroyNonAliveEntityIsNoop)
{
    SagaEngine::Simulation::WorldState world;
    EXPECT_NO_FATAL_FAILURE(world.DestroyEntity(9999u));
}

// ─── WorldState – component CRUD ──────────────────────────────────────────────

TEST_F(SimulationTest, WorldState_AddAndGetComponent)
{
    SagaEngine::Simulation::WorldState world;
    const auto handle = world.CreateEntity();

    PositionComponent pos{1.f, 2.f, 3.f};
    world.AddComponent<PositionComponent>(handle.id, pos);

    const auto* stored = world.GetComponent<PositionComponent>(handle.id);
    ASSERT_NE(stored, nullptr);
    EXPECT_FLOAT_EQ(stored->x, 1.f);
    EXPECT_FLOAT_EQ(stored->y, 2.f);
    EXPECT_FLOAT_EQ(stored->z, 3.f);
}

TEST_F(SimulationTest, WorldState_AddOverwritesExistingComponent)
{
    SagaEngine::Simulation::WorldState world;
    const auto handle = world.CreateEntity();

    world.AddComponent<PositionComponent>(handle.id, {1.f, 2.f, 3.f});
    world.AddComponent<PositionComponent>(handle.id, {9.f, 8.f, 7.f});

    const auto* stored = world.GetComponent<PositionComponent>(handle.id);
    ASSERT_NE(stored, nullptr);
    EXPECT_FLOAT_EQ(stored->x, 9.f);
}

TEST_F(SimulationTest, WorldState_GetComponentReturnsNullForMissing)
{
    SagaEngine::Simulation::WorldState world;
    const auto handle = world.CreateEntity();
    EXPECT_EQ(world.GetComponent<HealthComponent>(handle.id), nullptr);
}

TEST_F(SimulationTest, WorldState_HasComponent)
{
    SagaEngine::Simulation::WorldState world;
    const auto handle = world.CreateEntity();

    EXPECT_FALSE(world.HasComponent<HealthComponent>(handle.id));
    world.AddComponent<HealthComponent>(handle.id, {80, 100});
    EXPECT_TRUE(world.HasComponent<HealthComponent>(handle.id));
}

TEST_F(SimulationTest, WorldState_RemoveComponent)
{
    SagaEngine::Simulation::WorldState world;
    const auto handle = world.CreateEntity();

    world.AddComponent<HealthComponent>(handle.id, {80, 100});
    world.RemoveComponent<HealthComponent>(handle.id);
    EXPECT_FALSE(world.HasComponent<HealthComponent>(handle.id));
}

TEST_F(SimulationTest, WorldState_RemoveComponentSwapAndPopPreservesOthers)
{
    SagaEngine::Simulation::WorldState world;
    const auto h0 = world.CreateEntity();
    const auto h1 = world.CreateEntity();
    const auto h2 = world.CreateEntity();

    world.AddComponent<HealthComponent>(h0.id, {10, 10});
    world.AddComponent<HealthComponent>(h1.id, {20, 20});
    world.AddComponent<HealthComponent>(h2.id, {30, 30});

    world.RemoveComponent<HealthComponent>(h1.id);

    ASSERT_NE(world.GetComponent<HealthComponent>(h0.id), nullptr);
    EXPECT_EQ(world.GetComponent<HealthComponent>(h0.id)->current, 10);
    ASSERT_NE(world.GetComponent<HealthComponent>(h2.id), nullptr);
    EXPECT_EQ(world.GetComponent<HealthComponent>(h2.id)->current, 30);
    EXPECT_EQ(world.GetComponent<HealthComponent>(h1.id), nullptr);
}

TEST_F(SimulationTest, WorldState_DestroyEntityRemovesAllComponents)
{
    SagaEngine::Simulation::WorldState world;
    const auto handle = world.CreateEntity();

    world.AddComponent<PositionComponent>(handle.id, {});
    world.AddComponent<HealthComponent>(handle.id, {});
    world.DestroyEntity(handle.id);

    EXPECT_EQ(world.TotalComponents(), 0u);
}

TEST_F(SimulationTest, WorldState_AddComponentOnDeadEntityThrows)
{
    SagaEngine::Simulation::WorldState world;
    EXPECT_THROW(
        world.AddComponent<PositionComponent>(9999u, {}),
        std::logic_error);
}

// ─── WorldState – query ───────────────────────────────────────────────────────

TEST_F(SimulationTest, WorldState_QueryReturnsEntitiesWithAllComponents)
{
    SagaEngine::Simulation::WorldState world;

    const auto h0 = world.CreateEntity();
    const auto h1 = world.CreateEntity();
    const auto h2 = world.CreateEntity();

    world.AddComponent<PositionComponent>(h0.id, {});
    world.AddComponent<HealthComponent>(h0.id, {});

    world.AddComponent<PositionComponent>(h1.id, {});
    world.AddComponent<PositionComponent>(h2.id, {});
    world.AddComponent<HealthComponent>(h2.id, {});

    using SagaEngine::ECS::ComponentRegistry;
    const auto posId    = ComponentRegistry::Instance().GetId<PositionComponent>();
    const auto healthId = ComponentRegistry::Instance().GetId<HealthComponent>();

    const auto result = world.Query({posId, healthId});
    ASSERT_EQ(result.size(), 2u);
    EXPECT_LT(result[0], result[1]);
    EXPECT_TRUE(std::find(result.begin(), result.end(), h0.id) != result.end());
    EXPECT_TRUE(std::find(result.begin(), result.end(), h2.id) != result.end());
    EXPECT_TRUE(std::find(result.begin(), result.end(), h1.id) == result.end());
}

TEST_F(SimulationTest, WorldState_QueryWithMissingTypeReturnsEmpty)
{
    SagaEngine::Simulation::WorldState world;
    const auto handle = world.CreateEntity();
    world.AddComponent<PositionComponent>(handle.id, {});

    const auto velId = SagaEngine::ECS::ComponentRegistry::Instance().GetId<VelocityComponent>();
    EXPECT_TRUE(world.Query({velId}).empty());
}

// ─── WorldPartitionSystem ────────────────────────────────────────────────────

TEST(WorldPartitionSystemTest, RegisteringEntityRecordsCellZoneAndCounts)
{
    SagaEngine::Simulation::WorldPartitionSystem partition;
    partition.Configure(MakeTestPartitionConfig());

    partition.RegisterEntity(42u, {5.f, 0.f, 5.f});

    const auto cell = partition.GetEntityCell(42u);
    ASSERT_TRUE(cell.has_value());
    EXPECT_EQ(cell->zone, (SagaEngine::Simulation::ZoneId{0, 0}));
    EXPECT_EQ(cell->local, (SagaEngine::Simulation::CellCoord{0, 0}));

    const auto zone = partition.GetEntityZone(42u);
    ASSERT_TRUE(zone.has_value());
    EXPECT_EQ(*zone, (SagaEngine::Simulation::ZoneId{0, 0}));

    EXPECT_EQ(partition.RegisteredEntityCount(), 1u);
    EXPECT_EQ(partition.LoadedZoneCount(), 1u);
    EXPECT_EQ(partition.LoadedCellCount(), 1u);
}

TEST(WorldPartitionSystemTest, MovingWithinSameCellDoesNotFireZoneCallbacks)
{
    SagaEngine::Simulation::WorldPartitionSystem partition;
    partition.Configure(MakeTestPartitionConfig());
    int enterCount = 0;
    int exitCount = 0;

    partition.OnZoneEnter([&](SagaEngine::ECS::EntityId, const SagaEngine::Simulation::ZoneId&) {
        ++enterCount;
    });
    partition.OnZoneExit([&](SagaEngine::ECS::EntityId, const SagaEngine::Simulation::ZoneId&) {
        ++exitCount;
    });

    partition.RegisterEntity(7u, {2.f, 0.f, 2.f});
    partition.UpdateEntityPosition(7u, {8.f, 0.f, 8.f});

    EXPECT_EQ(enterCount, 0);
    EXPECT_EQ(exitCount, 0);
    EXPECT_EQ(partition.GetEntityCell(7u)->local, (SagaEngine::Simulation::CellCoord{0, 0}));
}

TEST(WorldPartitionSystemTest, MovingBetweenCellsInSameZoneDoesNotFireZoneCallbacks)
{
    SagaEngine::Simulation::WorldPartitionSystem partition;
    partition.Configure(MakeTestPartitionConfig());
    int enterCount = 0;
    int exitCount = 0;

    partition.OnZoneEnter([&](SagaEngine::ECS::EntityId, const SagaEngine::Simulation::ZoneId&) {
        ++enterCount;
    });
    partition.OnZoneExit([&](SagaEngine::ECS::EntityId, const SagaEngine::Simulation::ZoneId&) {
        ++exitCount;
    });

    partition.RegisterEntity(9u, {2.f, 0.f, 2.f});
    partition.UpdateEntityPosition(9u, {15.f, 0.f, 2.f});

    EXPECT_EQ(enterCount, 0);
    EXPECT_EQ(exitCount, 0);
    EXPECT_EQ(partition.GetEntityCell(9u)->local, (SagaEngine::Simulation::CellCoord{1, 0}));
    EXPECT_EQ(partition.LoadedZoneCount(), 1u);
}

TEST(WorldPartitionSystemTest, MovingIntoDifferentZoneFiresZoneEnter)
{
    SagaEngine::Simulation::WorldPartitionSystem partition;
    partition.Configure(MakeTestPartitionConfig());
    std::vector<std::pair<SagaEngine::ECS::EntityId, SagaEngine::Simulation::ZoneId>> entries;

    partition.OnZoneEnter([&](SagaEngine::ECS::EntityId entityId,
                              const SagaEngine::Simulation::ZoneId& zone) {
        entries.emplace_back(entityId, zone);
    });

    partition.RegisterEntity(11u, {5.f, 0.f, 5.f});
    partition.UpdateEntityPosition(11u, {45.f, 0.f, 5.f});

    ASSERT_EQ(entries.size(), 1u);
    EXPECT_EQ(entries[0].first, 11u);
    EXPECT_EQ(entries[0].second, (SagaEngine::Simulation::ZoneId{1, 0}));
}

TEST(WorldPartitionSystemTest, MovingOnlyEntityOutOfOldZoneFiresZoneExit)
{
    SagaEngine::Simulation::WorldPartitionSystem partition;
    partition.Configure(MakeTestPartitionConfig());
    std::vector<std::pair<SagaEngine::ECS::EntityId, SagaEngine::Simulation::ZoneId>> exits;

    partition.OnZoneExit([&](SagaEngine::ECS::EntityId entityId,
                             const SagaEngine::Simulation::ZoneId& zone) {
        exits.emplace_back(entityId, zone);
    });

    partition.RegisterEntity(13u, {5.f, 0.f, 5.f});
    partition.UpdateEntityPosition(13u, {45.f, 0.f, 5.f});

    ASSERT_EQ(exits.size(), 1u);
    EXPECT_EQ(exits[0].first, 13u);
    EXPECT_EQ(exits[0].second, (SagaEngine::Simulation::ZoneId{0, 0}));
    EXPECT_EQ(partition.LoadedZoneCount(), 1u);
}

TEST(WorldPartitionSystemTest, RadiusQueryReturnsEntitiesFromOverlappingCells)
{
    SagaEngine::Simulation::WorldPartitionSystem partition;
    partition.Configure(MakeTestPartitionConfig());

    partition.RegisterEntity(1u, {1.f, 0.f, 1.f});
    partition.RegisterEntity(2u, {19.f, 0.f, 1.f});
    partition.RegisterEntity(3u, {31.f, 0.f, 1.f});

    const auto entities = partition.GetEntitiesInRadius({1.f, 0.f, 1.f}, 10.f);

    EXPECT_TRUE(ContainsEntity(entities, 1u));
    EXPECT_TRUE(ContainsEntity(entities, 2u));
    EXPECT_FALSE(ContainsEntity(entities, 3u));
}

// ─── WorldState – serialization ───────────────────────────────────────────────

TEST_F(SimulationTest, WorldState_SerializeDeserializeRoundtrip)
{
    SagaEngine::Simulation::WorldState original;

    const auto h0 = original.CreateEntity();
    const auto h1 = original.CreateEntity();

    original.AddComponent<PositionComponent>(h0.id, {1.f, 2.f, 3.f});
    original.AddComponent<HealthComponent>(h0.id, {75, 100});
    original.AddComponent<PositionComponent>(h1.id, {4.f, 5.f, 6.f});

    const std::vector<uint8_t> bytes = original.Serialize();
    EXPECT_FALSE(bytes.empty());

    const SagaEngine::Simulation::WorldState restored =
        SagaEngine::Simulation::WorldState::Deserialize(bytes);

    EXPECT_EQ(restored.EntityCount(), 2u);
    EXPECT_TRUE(restored.IsAlive(h0.id));
    EXPECT_TRUE(restored.IsAlive(h1.id));

    const auto* pos0 = restored.GetComponent<PositionComponent>(h0.id);
    ASSERT_NE(pos0, nullptr);
    EXPECT_FLOAT_EQ(pos0->x, 1.f);
    EXPECT_FLOAT_EQ(pos0->y, 2.f);
    EXPECT_FLOAT_EQ(pos0->z, 3.f);

    const auto* hp0 = restored.GetComponent<HealthComponent>(h0.id);
    ASSERT_NE(hp0, nullptr);
    EXPECT_EQ(hp0->current, 75);
    EXPECT_EQ(hp0->max, 100);
}

TEST_F(SimulationTest, WorldState_SerializationIsDeterministic)
{
    SagaEngine::Simulation::WorldState world;
    for (int i = 0; i < 5; ++i)
    {
        const auto h = world.CreateEntity();
        world.AddComponent<PositionComponent>(h.id, {static_cast<float>(i), 0.f, 0.f});
    }

    const auto bytes1 = world.Serialize();
    const auto bytes2 = world.Serialize();
    EXPECT_EQ(bytes1, bytes2);
}

TEST_F(SimulationTest, WorldState_DeserializeMalformedInputThrows)
{
    const std::vector<uint8_t> garbage = {0x00, 0x11, 0x22};
    EXPECT_THROW(
        { (void)SagaEngine::Simulation::WorldState::Deserialize(garbage); },
        std::runtime_error);
}

// ─── WorldState – hashing ─────────────────────────────────────────────────────

TEST_F(SimulationTest, WorldState_EqualStatesProduceSameHash)
{
    SagaEngine::Simulation::WorldState a;
    SagaEngine::Simulation::WorldState b;

    for (int i = 0; i < 3; ++i)
    {
        const auto ha = a.CreateEntity();
        const auto hb = b.CreateEntity();
        a.AddComponent<PositionComponent>(ha.id, {static_cast<float>(i), 0.f, 0.f});
        b.AddComponent<PositionComponent>(hb.id, {static_cast<float>(i), 0.f, 0.f});
    }

    EXPECT_EQ(a.Hash(), b.Hash());
}

TEST_F(SimulationTest, WorldState_DifferentStatesProduceDifferentHashes)
{
    SagaEngine::Simulation::WorldState a;
    SagaEngine::Simulation::WorldState b;

    const auto ha = a.CreateEntity();
    const auto hb = b.CreateEntity();
    a.AddComponent<PositionComponent>(ha.id, {1.f, 0.f, 0.f});
    b.AddComponent<PositionComponent>(hb.id, {2.f, 0.f, 0.f});

    EXPECT_NE(a.Hash(), b.Hash());
}

// ─── SimulationTick ───────────────────────────────────────────────────────────

TEST(SimulationTickTest, TickRateAndDelta)
{
    SagaEngine::Simulation::SimulationTick tick(64u);
    EXPECT_EQ(tick.TickRate(), 64u);
    EXPECT_DOUBLE_EQ(tick.FixedDelta(), 1.0 / 64.0);
}

TEST(SimulationTickTest, AdvanceProducesCorrectTickCount)
{
    SagaEngine::Simulation::SimulationTick tick(64u);
    const uint32_t count = tick.Advance(1.0 / 64.0);
    EXPECT_EQ(count, 1u);
    EXPECT_EQ(tick.CurrentTick(), 1u);
}

TEST(SimulationTickTest, AdvanceAccumulatesSubTickTime)
{
    SagaEngine::Simulation::SimulationTick tick(64u);
    const double halfTick = 0.5 / 64.0;

    EXPECT_EQ(tick.Advance(halfTick), 0u);
    EXPECT_EQ(tick.Advance(halfTick), 1u);
    EXPECT_EQ(tick.CurrentTick(), 1u);
}

TEST(SimulationTickTest, AdvanceClampsSpiralOfDeath)
{
    SagaEngine::Simulation::SimulationTick tick(64u);
    const uint32_t ticks = tick.Advance(10.0);
    EXPECT_LE(ticks, 8u);
}

TEST(SimulationTickTest, AdvanceAccumulatesTicksCorrectly)
{
    SagaEngine::Simulation::SimulationTick tick(64u);
    uint32_t total = 0;
    for (int i = 0; i < 100; ++i)
        total += tick.Advance(1.0 / 60.0);

    EXPECT_GE(total, 105u);
    EXPECT_LE(total, 108u);
    EXPECT_EQ(tick.CurrentTick(), static_cast<uint64_t>(total));
}

TEST(SimulationTickTest, AlphaIsInUnitRange)
{
    SagaEngine::Simulation::SimulationTick tick(64u);
    const uint32_t ticks = tick.Advance(0.3 / 64.0);
    EXPECT_EQ(ticks, 0u);
    EXPECT_GE(tick.Alpha(), 0.f);
    EXPECT_LT(tick.Alpha(), 1.f);
}

TEST(SimulationTickTest, ResetClearsState)
{
    SagaEngine::Simulation::SimulationTick tick(64u);
    const uint32_t ticks = tick.Advance(1.0);
    EXPECT_GT(ticks, 0u);
    tick.Reset();
    EXPECT_EQ(tick.CurrentTick(), 0u);
    EXPECT_DOUBLE_EQ(tick.Accumulator(), 0.0);
}

// ─── Deterministic ────────────────────────────────────────────────────────────

class DeterministicTest : public SimulationTest {};

TEST_F(DeterministicTest, RecordAndLookupHash)
{
    SagaEngine::Simulation::Deterministic det;
    SagaEngine::Simulation::WorldState world;
    const auto handle = world.CreateEntity();
    world.AddComponent<PositionComponent>(handle.id, {1.f, 2.f, 3.f});

    const uint64_t hash = det.Record(42u, world);
    EXPECT_NE(hash, 0u);

    const auto stored = det.HashAt(42u);
    ASSERT_TRUE(stored.has_value());
    EXPECT_EQ(*stored, hash);

    EXPECT_EQ(det.LatestTick(), 42u);
}

TEST_F(DeterministicTest, VerifyReturnsTrueOnMatch)
{
    SagaEngine::Simulation::Deterministic det;
    SagaEngine::Simulation::WorldState world;
    const auto handle = world.CreateEntity();
    ASSERT_TRUE(handle.IsValid());
    const uint64_t hash = det.Record(10u, world);
    EXPECT_TRUE(det.Verify(10u, hash));
}

TEST_F(DeterministicTest, VerifyReturnsFalseOnMismatch)
{
    SagaEngine::Simulation::Deterministic det;
    SagaEngine::Simulation::WorldState world;
    const auto handle = world.CreateEntity();
    ASSERT_TRUE(handle.IsValid());
    det.Record(10u, world);
    EXPECT_FALSE(det.Verify(10u, 0xDEADBEEFDEADBEEFull));
}

TEST_F(DeterministicTest, VerifyReturnsTrueForOutOfWindowTick)
{
    SagaEngine::Simulation::Deterministic det;
    EXPECT_TRUE(det.Verify(9999u, 0u));
}

TEST_F(DeterministicTest, RingBufferOverwritesOldEntries)
{
    SagaEngine::Simulation::Deterministic det;
    SagaEngine::Simulation::WorldState world;

    det.Record(0u, world);
    const auto h0before = det.HashAt(0u);

    for (uint32_t t = 1; t <= SagaEngine::Simulation::Deterministic::kHistoryDepth; ++t)
        det.Record(t, world);

    const auto h0after = det.HashAt(0u);
    EXPECT_FALSE(h0after.has_value());
}

TEST_F(DeterministicTest, ResetClearsAllHistory)
{
    SagaEngine::Simulation::Deterministic det;
    SagaEngine::Simulation::WorldState world;
    det.Record(5u, world);
    det.Reset();
    EXPECT_FALSE(det.HashAt(5u).has_value());
    EXPECT_EQ(det.LatestTick(), 0u);
}

// ─── Authority ────────────────────────────────────────────────────────────────

class AuthorityTest : public SimulationTest {};

class SpawnPositionSystem final : public SagaEngine::Simulation::ISimulationSystem
{
public:
    const char* Name() const noexcept override { return "SpawnPositionSystem"; }

    void Update(
        SagaEngine::Simulation::WorldState& state,
        std::span<const SagaEngine::Input::ClientTickEntry>,
        uint64_t, double) override
    {
        using SagaEngine::ECS::ComponentRegistry;
        const auto healthId = ComponentRegistry::Instance().GetId<HealthComponent>();
        const auto posId    = ComponentRegistry::Instance().GetId<PositionComponent>();

        const auto needsPos = state.Query({healthId});
        for (SagaEngine::ECS::EntityId eid : needsPos)
        {
            if (!state.HasComponent<PositionComponent>(eid))
                state.AddComponent<PositionComponent>(eid, {0.f, 0.f, 0.f});
        }
        ++ticksRun;
        (void)posId;
    }

    int ticksRun{0};
};

class MoveSystem final : public SagaEngine::Simulation::ISimulationSystem
{
public:
    const char* Name() const noexcept override { return "MoveSystem"; }

    void Update(
        SagaEngine::Simulation::WorldState& state,
        std::span<const SagaEngine::Input::ClientTickEntry>,
        uint64_t, double) override
    {
        using SagaEngine::ECS::ComponentRegistry;
        const auto posId = ComponentRegistry::Instance().GetId<PositionComponent>();
        for (SagaEngine::ECS::EntityId eid : state.Query({posId}))
        {
            auto* pos = state.GetComponent<PositionComponent>(eid);
            if (pos)
                pos->x += 1.f;
        }
    }
};

TEST_F(AuthorityTest, RegisterSystem)
{
    SagaEngine::Simulation::Authority auth;
    auth.RegisterSystem(std::make_unique<MoveSystem>());
    EXPECT_EQ(auth.SystemCount(), 1u);
}

TEST_F(AuthorityTest, TickRunsSystemsInOrder)
{
    SagaEngine::Simulation::Authority auth;

    auto* spawn = new SpawnPositionSystem();
    auth.RegisterSystem(std::unique_ptr<SagaEngine::Simulation::ISimulationSystem>(spawn));
    auth.RegisterSystem(std::make_unique<MoveSystem>());

    const auto handle = auth.GetWorldState().CreateEntity();
    auth.GetWorldState().AddComponent<HealthComponent>(handle.id, {100, 100});

    const auto result = auth.Tick(
        1u,
        1.0 / 64.0,
        std::span<const SagaEngine::Input::ClientTickEntry>{});

    EXPECT_EQ(result.tick, 1u);
    EXPECT_NE(result.stateHash, 0u);
    EXPECT_EQ(spawn->ticksRun, 1);

    const auto* pos = auth.GetWorldState().GetComponent<PositionComponent>(handle.id);
    ASSERT_NE(pos, nullptr);
    EXPECT_FLOAT_EQ(pos->x, 1.f);
}

TEST_F(AuthorityTest, TickHashChangesAfterMutation)
{
    SagaEngine::Simulation::Authority auth;
    auth.RegisterSystem(std::make_unique<MoveSystem>());

    const auto handle = auth.GetWorldState().CreateEntity();
    auth.GetWorldState().AddComponent<PositionComponent>(handle.id, {0.f, 0.f, 0.f});

    const auto r1 = auth.Tick(
        1u,
        1.0 / 64.0,
        std::span<const SagaEngine::Input::ClientTickEntry>{});
    const auto r2 = auth.Tick(
        2u,
        1.0 / 64.0,
        std::span<const SagaEngine::Input::ClientTickEntry>{});

    EXPECT_NE(r1.stateHash, r2.stateHash);
}

TEST_F(AuthorityTest, DeterministicIntegration)
{
    SagaEngine::Simulation::Authority auth;
    auth.RegisterSystem(std::make_unique<MoveSystem>());

    const auto handle = auth.GetWorldState().CreateEntity();
    auth.GetWorldState().AddComponent<PositionComponent>(handle.id, {0.f, 0.f, 0.f});

    const auto r = auth.Tick(
        5u,
        1.0 / 64.0,
        std::span<const SagaEngine::Input::ClientTickEntry>{});

    const auto stored = auth.GetDeterministic().HashAt(5u);
    ASSERT_TRUE(stored.has_value());
    EXPECT_EQ(*stored, r.stateHash);
}

TEST(PhysicsWorldContacts, SphereSeparatesFromStaticShapeInEitherBodyOrder)
{
    using namespace SagaEngine::Physics;
    for (const auto shape : {CollisionShape::Box(1.0f, 1.0f, 1.0f),
                             CollisionShape::Capsule(1.0f, 1.0f)})
    {
        for (const float x : {0.8f, 1.3f})
        {
            for (const bool sphereFirst : {false, true})
            {
                PhysicsWorld world({.gravity = 0.0f});
                RigidBodyDesc obstacle;
                obstacle.type = BodyType::Static;
                obstacle.shape = shape;
                RigidBodyDesc sphere;
                sphere.shape = CollisionShape::Sphere(0.5f);
                sphere.position.x = x;

                if (!sphereFirst) (void)world.AddBody(obstacle);
                const auto id = world.AddBody(sphere);
                if (sphereFirst) (void)world.AddBody(obstacle);

                world.Step(1.0f / 60.0f);
                ASSERT_EQ(world.GetContacts().size(), 1u);
                EXPECT_FLOAT_EQ(world.GetContacts().front().normal.x, sphereFirst ? -1.0f : 1.0f);
                ASSERT_NE(world.GetBody(id), nullptr);
                EXPECT_GT(world.GetBody(id)->position.x, x);
            }
        }
    }
}

TEST(PhysicsWorldContacts, CapsuleLandsOnBoxAndTriggersDoNotPush)
{
    using namespace SagaEngine::Physics;
    for (const bool trigger : {false, true})
    {
        for (const bool floorFirst : {false, true})
        {
            PhysicsWorld world;
            RigidBodyDesc floor;
            floor.type = BodyType::Static;
            floor.shape = CollisionShape::Box(3.0f, 0.5f, 3.0f);
            floor.isTrigger = trigger;
            RigidBodyDesc player;
            player.shape = CollisionShape::Capsule(0.4f, 0.6f);
            player.position.y = 2.5f;
            player.restitution = 0.0f;
            if (floorFirst) (void)world.AddBody(floor);
            const auto id = world.AddBody(player);
            if (!floorFirst) (void)world.AddBody(floor);
            bool touched = false;
            for (int tick = 0; tick < 120; ++tick)
            {
                world.Step(1.0f / 60.0f);
                touched |= world.ContactCount() != 0;
            }
            EXPECT_TRUE(touched);
            if (trigger)
                EXPECT_LT(world.GetBody(id)->position.y, -1.0f);
            else
                EXPECT_NEAR(world.GetBody(id)->position.y, 1.5f, 0.03f);
        }
    }
}

TEST(PhysicsWorldContacts, CapsuleEndsAndSidesUseSegmentDistance)
{
    using namespace SagaEngine::Physics;
    for (const auto obstacle : {CollisionShape::Capsule(0.5f, 1.0f),
                                CollisionShape::Box(0.5f, 1.5f, 0.5f)})
    {
        PhysicsWorld world({.gravity = 0.0f});
        RigidBodyDesc first;
        first.type = BodyType::Static;
        first.shape = obstacle;
        (void)world.AddBody(first);
        RigidBodyDesc second;
        second.shape = CollisionShape::Capsule(0.5f, 1.0f);
        second.isTrigger = true;
        const auto id = world.AddBody(second);
        auto* body = world.GetBody(id);
        body->position = {0.8f, 0.0f, 0.0f};
        world.Step(0.01f);
        ASSERT_EQ(world.ContactCount(), 1u);
        EXPECT_FLOAT_EQ(world.GetContacts().front().normal.x, 1.0f);
        EXPECT_NEAR(world.GetContacts().front().depth, 0.2f, 1e-5f);
        body->position = {0.0f, 2.8f, 0.0f};
        world.Step(0.01f);
        ASSERT_EQ(world.ContactCount(), 1u);
        EXPECT_FLOAT_EQ(world.GetContacts().front().normal.y, 1.0f);
        EXPECT_NEAR(world.GetContacts().front().depth, 0.2f, 1e-5f);
        body->position = {0.99f, 2.99f, 0.0f};
        world.Step(0.01f);
        EXPECT_EQ(world.ContactCount(), 0u);
    }
}

TEST(PhysicsWorldContacts, ReusedSlotsRejectStaleHandlesAndPreservePairOrder)
{
    using namespace SagaEngine::Physics;
    PhysicsWorld world({.gravity = 0.0f});
    RigidBodyDesc desc;
    desc.isTrigger = true;
    const auto removed = world.AddBody(desc);
    const auto second = world.AddBody(desc);
    const auto third = world.AddBody(desc);
    // Remove in ascending order to exercise deterministic reuse of multiple slots.
    world.RemoveBody(removed);
    world.RemoveBody(third);
    const auto first = world.AddBody(desc);
    const auto last = world.AddBody(desc);
    world.RemoveBody(removed);
    EXPECT_EQ(world.GetBody(removed), nullptr);
    EXPECT_EQ(world.BodyCount(), 3u);
    world.Step(0.01f);
    const auto& contacts = world.GetContacts();
    ASSERT_EQ(contacts.size(), 3u);
    EXPECT_EQ(contacts[0].bodyA, first);
    EXPECT_EQ(contacts[0].bodyB, second);
    EXPECT_EQ(contacts[1].bodyA, first);
    EXPECT_EQ(contacts[1].bodyB, last);
    EXPECT_EQ(contacts[2].bodyA, second);
    EXPECT_EQ(contacts[2].bodyB, last);
}

TEST(PhysicsWorldQueries, BoxUsesEntryAndSphereUsesForwardBoundary)
{
    using namespace SagaEngine::Physics;
    PhysicsWorld world;
    RigidBodyDesc box;
    box.type = BodyType::Static;
    box.shape = CollisionShape::Box(1,1,1);
    const auto boxId = world.AddBody(box);
    const auto fromOutside = world.Raycast({-3,1,0}, {2,0,0}, 10);
    EXPECT_EQ(fromOutside.body, boxId);
    EXPECT_EQ(fromOutside.distance, 2);
    EXPECT_EQ(fromOutside.normal, SagaEngine::Math::Vec3::Left());
    EXPECT_EQ(world.Raycast({}, {1,0,0}, 10).distance, 0);
    EXPECT_EQ(world.Raycast({-3,2,0}, {1,0,0}, 10).body, BodyId::kInvalid);
    RigidBodyDesc sphere;
    sphere.type = BodyType::Static;
    sphere.position = {10,0,0};
    sphere.shape = CollisionShape::Sphere(2);
    const auto sphereId = world.AddBody(sphere);
    const auto fromCentre = world.Raycast(sphere.position, {0,1,0}, 10);
    EXPECT_EQ(fromCentre.body, sphereId);
    EXPECT_EQ(fromCentre.distance, 2);
}

TEST(PhysicsWorldQueries, RejectsInvalidDirectionsAndNormalizesLargeRays)
{
    using namespace SagaEngine::Physics;
    PhysicsWorld world;
    RigidBodyDesc sphere;
    sphere.type = BodyType::Static;
    sphere.shape = CollisionShape::Sphere(2);
    const auto id = world.AddBody(sphere);
    for (const float x : {0.f, 1e-9f, std::numeric_limits<float>::infinity(),
                          std::numeric_limits<float>::quiet_NaN()})
        EXPECT_FALSE(world.Raycast({}, {x, 0, 0}, 10).Hit());
    EXPECT_FALSE(world.Raycast({std::numeric_limits<float>::infinity(), 0, 0}, {1, 0, 0}).Hit());
    const auto hit = world.Raycast({-5, 0, 0}, {1e30f, 0, 0}, 10);
    EXPECT_EQ(hit.body, id);
    EXPECT_FLOAT_EQ(hit.distance, 3.f);
}

TEST(PhysicsWorldContacts, FrictionReducesTangentialSpeed)
{
    using namespace SagaEngine::Physics;
    PhysicsWorld world({.gravity = 0.f});
    RigidBodyDesc floor;
    floor.type = BodyType::Static;
    floor.shape = CollisionShape::Box(5, 0.5f, 5);
    floor.friction = 0.5f;
    (void)world.AddBody(floor);
    RigidBodyDesc ball;
    ball.shape = CollisionShape::Sphere(0.5f);
    ball.position.y = 0.99f;
    ball.velocity = {3, -2, 4};
    ball.linearDamping = ball.restitution = 0.f;
    ball.friction = 0.5f;
    const auto id = world.AddBody(ball);
    world.Step(1.f / 60.f);
    ASSERT_NE(world.GetBody(id), nullptr);
    const auto v = world.GetBody(id)->velocity;
    // Normal impulse cancels 2 m/s and friction removes 1 m/s along (3, 0, 4).
    EXPECT_NEAR(v.x, 2.4f, 1e-5f);
    EXPECT_NEAR(v.y, 0.f, 1e-5f);
    EXPECT_NEAR(v.z, 3.2f, 1e-5f);
}

TEST(PhysicsWorldQueries, CapsuleDoesNotBlockRaysBesideTheBody)
{
    using namespace SagaEngine::Physics;
    PhysicsWorld world;
    RigidBodyDesc body;
    body.type = BodyType::Static;
    body.shape = CollisionShape::Capsule(0.4f, 0.6f);
    (void)world.AddBody(body);
    const SagaEngine::Math::Vec3 origin{0.8f, 0, 3}, direction{0, 0, -1};
    EXPECT_FALSE(world.Raycast(origin, direction).Hit());

    body.position = {0.8f, 0, -2};
    body.shape = CollisionShape::Sphere(0.5f);
    const auto behind = world.AddBody(body);
    const auto hit = world.Raycast(origin, direction);
    EXPECT_EQ(hit.body, behind);
    EXPECT_FLOAT_EQ(hit.distance, 4.5f);
}

TEST(PhysicsWorldQueries, CapsuleSideUsesOffsetAndWorldDistance)
{
    using namespace SagaEngine::Physics;
    using SagaEngine::Math::Vec3;
    PhysicsWorld world;
    RigidBodyDesc body;
    body.type = BodyType::Static;
    body.position = {3, -1, 4};
    body.shape = CollisionShape::Capsule(0.5f, 1);
    body.shape.offset = {-1, 2, -1};
    const auto id = world.AddBody(body);
    const Vec3 origin{2, 1.75f, 6}, direction{0, 0, -7};
    EXPECT_FALSE(world.Raycast(origin, direction, 2.49f).Hit());
    EXPECT_FALSE(world.Raycast(origin, direction, 2.5f).Hit());
    const auto side = world.Raycast(origin, direction, 3);
    ASSERT_EQ(side.body, id);
    EXPECT_FLOAT_EQ(side.distance, 2.5f);
    EXPECT_EQ(side.point, Vec3(2, 1.75f, 3.5f));
    EXPECT_EQ(side.normal, Vec3::Back());
    const auto inside = world.Raycast({2, 1, 3}, Vec3::Right());
    ASSERT_EQ(inside.body, id);
    EXPECT_FLOAT_EQ(inside.distance, 0.5f);
    EXPECT_EQ(inside.normal, Vec3::Right());
}

TEST(PhysicsWorldQueries, CapsuleCapHasOutwardNormal)
{
    using namespace SagaEngine::Physics;
    using SagaEngine::Math::Vec3;
    PhysicsWorld world;
    RigidBodyDesc body;
    body.type = BodyType::Static;
    body.shape = CollisionShape::Capsule(0.5f, 1);
    const auto id = world.AddBody(body);
    const auto hit = world.Raycast({0.3f, 3, 0}, Vec3::Down());
    ASSERT_EQ(hit.body, id);
    EXPECT_NEAR(hit.distance, 1.6f, 1e-6f);
    EXPECT_LT(hit.normal.DistanceTo({0.6f, 0.8f, 0}), 1e-6f);
}

TEST(PhysicsWorldQueries, DistantSphereRejectsNearMisses)
{
    using namespace SagaEngine::Physics;
    PhysicsWorld world;
    RigidBodyDesc body;
    body.type = BodyType::Static;
    body.shape = CollisionShape::Sphere(1);
    (void)world.AddBody(body);
    EXPECT_FALSE(world.Raycast({1.1f, 0, 10000}, {0, 0, -1}, 20000).Hit());
}
