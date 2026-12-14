// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/Client/Replication/EcsSnapshotApply.h"
#include "SagaEngine/ECS/WorldState.h"
#include "SagaEngine/Simulation/WorldState.h"
#include "SagaEngine/ECS/Components/TransformComponent.h"
#include "SagaEngine/ECS/StandardComponents.h"

#include "SagaEngine/Client/Replication/DeltaSnapshotWire.h"
#include "SagaEngine/Replication/DeltaSnapshot.h"

#include <cstring>
#include <gtest/gtest.h>
#include <memory>
#include <type_traits>

namespace SagaEngine::Client::Replication {
namespace {

struct Health { uint32_t value; };
constexpr ECS::ComponentTypeId HealthId = 1017;
static_assert(std::is_same_v<ECS::WorldState, Simulation::WorldState>);

void RegisterHealth()
{
    auto& registry = ECS::ComponentRegistry::Instance();
    if (!registry.IsRegistered<Health>())
        registry.Register<Health>(HealthId, "EcsMutationTestHealth");
}

template<typename T>
void AppendComponent(std::vector<uint8_t>& payload, uint32_t entity, uint16_t type, const T& value)
{
    const uint16_t count = 1, size = sizeof(value);
    auto append = [&](const auto& field) {
        const auto* bytes = reinterpret_cast<const uint8_t*>(&field);
        payload.insert(payload.end(), bytes, bytes + sizeof(field));
    };
    append(entity);
    append(count);
    append(type);
    append(size);
    append(value);
}

void AppendHealth(std::vector<uint8_t>& payload, uint32_t entity, uint32_t value)
{
    AppendComponent(payload, entity, HealthId, value);
}

TEST(EcsMutationTests, SimulationSnapshotAndJournalProduceIdenticalBytes)
{
    RegisterHealth();
    ECS::WorldState simulation, network;
    const auto a = simulation.CreateEntity().id;
    const auto b = simulation.CreateEntity().id;
    simulation.AddComponent<Health>(a, {20});
    simulation.AddComponent<Health>(b, {30});
    AuthorityTable authority;
    authority.Reset();
    authority.Register(HealthId, ReplicationAuthority::ServerOwned);
    DecodedWorldSnapshot snapshot;
    snapshot.entityCount = 2;
    AppendHealth(snapshot.payload, b, 30);
    AppendHealth(snapshot.payload, a, 20);
    ASSERT_TRUE(MakeFullSnapshotApplyFn(authority)(network, snapshot));
    EXPECT_EQ(simulation.Serialize(), network.Serialize());

    auto journal = std::make_unique<PatchJournal>();
    ASSERT_TRUE(journal->PushRemove({b, HealthId}));
    ASSERT_EQ(journal->Apply(network), ValidateResult::Ok);
    simulation.RemoveComponent<Health>(b);
    ASSERT_NE(network.GetComponent<Health>(a), nullptr);
    EXPECT_EQ(network.GetComponent<Health>(a)->value, 20u);
    EXPECT_EQ(simulation.Serialize(), network.Serialize());

    DecodedDeltaSnapshot delta;
    delta.dirtyEntityCount = 2;
    AppendHealth(delta.payload, a, 5);
    AppendHealth(delta.payload, b, 7);
    ASSERT_TRUE(MakeDeltaSnapshotApplyFn(authority)(network, delta));
    simulation.AddComponent<Health>(a, {5});
    simulation.AddComponent<Health>(b, {7});
    EXPECT_EQ(simulation.Serialize(), network.Serialize());
    EXPECT_EQ(ECS::WorldState::Deserialize(network.Serialize()).Serialize(), simulation.Serialize());
}

TEST(EcsMutationTests, FullSnapshotPreservesSurvivorsAndInvalidatesRemovedHandles)
{
    RegisterHealth();
    ECS::WorldState world;
    const auto kept = world.CreateEntity();
    const auto removed = world.CreateEntity();
    AuthorityTable table;
    table.Register(HealthId, ReplicationAuthority::ServerOwned);
    const auto apply = MakeFullSnapshotApplyFn(table);
    DecodedWorldSnapshot snapshot;
    snapshot.entityCount = 1;
    AppendHealth(snapshot.payload, kept.id, 25);
    ASSERT_TRUE(apply(world, snapshot));
    ASSERT_TRUE(world.IsValid(kept));
    EXPECT_FALSE(world.IsValid(removed));
    ASSERT_NE(world.GetComponent<Health>(kept), nullptr);
    EXPECT_EQ(world.GetComponent<Health>(kept)->value, 25u);
    const auto replacement = world.CreateEntity();
    EXPECT_EQ(replacement.id, removed.id);
    EXPECT_FALSE(world.IsValid(removed));

    snapshot.payload.pop_back();
    EXPECT_FALSE(apply(world, snapshot));
    EXPECT_TRUE(world.IsValid(kept));
    EXPECT_TRUE(world.IsValid(replacement));
}

TEST(EcsMutationTests, FailedApplyPreservesState)
{
    RegisterHealth();
    ECS::WorldState world;
    const auto entity = world.CreateEntity().id;
    world.AddComponent<Health>(entity, {3});
    const auto before = world.Serialize();
    auto journal = std::make_unique<PatchJournal>();
    uint32_t next = 42;
    auto* data = reinterpret_cast<const uint8_t*>(&next);
    ASSERT_TRUE(journal->PushWrite({entity, HealthId, data, sizeof(next)}));
    ASSERT_TRUE(journal->PushWrite({entity, HealthId, data, 1}));
    EXPECT_EQ(journal->Apply(world), ValidateResult::DataSizeMismatch);
    EXPECT_EQ(world.Serialize(), before);

    AuthorityTable authority;
    authority.Reset();
    authority.Register(HealthId, ReplicationAuthority::ServerOwned);
    DecodedWorldSnapshot snapshot;
    snapshot.entityCount = 2;
    AppendHealth(snapshot.payload, entity, next);
    AppendHealth(snapshot.payload, 2, 1);
    snapshot.payload.pop_back();
    EXPECT_FALSE(MakeFullSnapshotApplyFn(authority)(world, snapshot));
    EXPECT_EQ(world.Serialize(), before);
}

TEST(EcsMutationTests, ReimportedEntityKeepsGenerationAndLeavesFreeList)
{
    ECS::WorldState world;
    const auto first = world.CreateEntity();
    world.DestroyEntity(first.id);
    ASSERT_TRUE(world.EnsureEntity(first.id));
    EXPECT_FALSE(world.IsValid(first));
    EXPECT_NE(world.CreateEntity().id, first.id);
    ASSERT_TRUE(world.EnsureEntity(1000000000));
    const auto restored = ECS::WorldState::Deserialize(world.Serialize());
    EXPECT_TRUE(restored.IsAlive(1000000000));
    EXPECT_EQ(restored.Hash(), world.Hash());
}

TEST(EcsMutationTests, FirstWriteChecksRegisteredSizeBeforeCreatingBlock)
{
    RegisterHealth();
    ECS::WorldState world;
    const auto id = world.CreateEntity().id;
    const auto before = world.Serialize();
    AuthorityTable authority;
    authority.Reset();
    authority.Register(HealthId, ReplicationAuthority::ServerOwned);
    DecodedWorldSnapshot snapshot;
    snapshot.entityCount = 1;
    AppendComponent(snapshot.payload, id, HealthId, uint8_t{7});
    EXPECT_FALSE(MakeFullSnapshotApplyFn(authority)(world, snapshot));
    EXPECT_EQ(world.Serialize(), before);

    DecodedDeltaSnapshot delta;
    delta.dirtyEntityCount = 1;
    AppendHealth(delta.payload, id, 25);
    ASSERT_TRUE(MakeDeltaSnapshotApplyFn(authority)(world, delta));
    ASSERT_NE(world.GetComponent<Health>(id), nullptr);
    EXPECT_EQ(world.GetComponent<Health>(id)->value, 25u);
    const auto accepted = world.Serialize();
    delta.dirtyEntityCount = 2;
    AppendHealth(delta.payload, id, 50);
    delta.payload.resize(delta.payload.size() - 6);
    EXPECT_FALSE(MakeDeltaSnapshotApplyFn(authority)(world, delta));
    EXPECT_EQ(world.Serialize(), accepted);
}

TEST(EcsMutationTests, PositionOnlyUpdatePreservesRotationScaleAndLocalComponents)
{
    RegisterHealth();
    ECS::EnsureStandardComponentsRegistered();
    ECS::WorldState world;
    const auto id = world.CreateEntity().id;
    auto& original = world.AddComponent<ECS::TransformComponent>(id);
    original.transform.scale.x = 3.5f;
    original.transform.rotation.y = 0.5f;
    world.AddComponent<Health>(id, {90});

    AuthorityTable authority;
    authority.Reset();
    authority.Register(ECS::TransformComponent::kTypeId, ReplicationAuthority::ServerOwned);
    ECS::TransformComponent position{};
    position.transform.position.x = 42.0f;
    position.MarkPositionDirty();
    DecodedDeltaSnapshot delta;
    delta.dirtyEntityCount = 1;
    AppendComponent(delta.payload, id, ECS::TransformComponent::kTypeId, position);
    ASSERT_TRUE(MakeDeltaSnapshotApplyFn(authority)(world, delta));

    DecodedWorldSnapshot local;
    local.entityCount = 1;
    AppendHealth(local.payload, id, 10);
    ASSERT_TRUE(MakeFullSnapshotApplyFn(authority)(world, local));
    const auto* updated = world.GetComponent<ECS::TransformComponent>(id);
    ASSERT_NE(updated, nullptr);
    EXPECT_FLOAT_EQ(updated->transform.position.x, 42.0f);
    EXPECT_FLOAT_EQ(updated->transform.rotation.y, 0.5f);
    EXPECT_FLOAT_EQ(updated->transform.scale.x, 3.5f);
    ASSERT_NE(world.GetComponent<Health>(id), nullptr);
    EXPECT_EQ(world.GetComponent<Health>(id)->value, 90u);
}

TEST(EcsMutationTests, UnregisteredComponentsStayLocalWithoutExplicitReset)
{
    RegisterHealth();
    AuthorityTable table;
    EXPECT_EQ(table.Get(HealthId), ReplicationAuthority::ClientOnly);
    ECS::WorldState world;
    const auto id = world.CreateEntity().id;
    world.AddComponent<Health>(id, {10});
    DecodedDeltaSnapshot delta;
    delta.dirtyEntityCount = 1;
    AppendHealth(delta.payload, id, 55);
    ASSERT_TRUE(MakeDeltaSnapshotApplyFn(table)(world, delta));
    ASSERT_NE(world.GetComponent<Health>(id), nullptr);
    EXPECT_EQ(world.GetComponent<Health>(id)->value, 10u);
    table.Register(HealthId, ReplicationAuthority::ServerOwned);
    EXPECT_EQ(table.Get(HealthId + 1), ReplicationAuthority::ClientOnly);
    ASSERT_TRUE(MakeDeltaSnapshotApplyFn(table)(world, delta));
    EXPECT_EQ(world.GetComponent<Health>(id)->value, 55u);
    table.Reset();
    EXPECT_EQ(table.Get(HealthId), ReplicationAuthority::ClientOnly);
}

TEST(EcsMutationTests, StaleDespawnRejectsWholeBatchEvenOnDirectCommit)
{
    RegisterHealth();
    ECS::WorldState world;
    const auto first = world.CreateEntity();
    const auto old = world.CreateEntity();
    world.DestroyEntity(old.id);
    const auto current = world.CreateEntity();
    ASSERT_EQ(current.id, old.id);
    const auto before = world.Serialize();
    auto journal = std::make_unique<PatchJournal>();
    const Health data{15};
    ASSERT_TRUE(journal->PushWrite({first.id, HealthId, reinterpret_cast<const uint8_t*>(&data), sizeof(data)}));
    ASSERT_TRUE(journal->PushDespawn({old.id, old.version}));
    EXPECT_EQ(journal->Commit(world), ValidateResult::GenerationMismatch);
    EXPECT_EQ(world.Serialize(), before);
    journal->Clear();
    ASSERT_TRUE(journal->PushDespawn({current.id, 65536u + current.version}));
    EXPECT_EQ(journal->Apply(world), ValidateResult::GenerationMismatch);
    EXPECT_TRUE(world.IsValid(current));
}

TEST(EcsMutationTests, SpawnInstallsComponentsAndPrecedesWrites)
{
    RegisterHealth();
    ECS::EnsureStandardComponentsRegistered();
    ECS::WorldState world;
    EntitySpawnPatch spawn{42, 7, 2};
    const Health health{32};
    spawn.components[0] = {HealthId, sizeof(Health)};
    std::memcpy(spawn.components[0].inlineData, &health, sizeof(health));
    ECS::TransformComponent transform{};
    static_assert(sizeof(transform) > kMaxInlineComponentData);
    transform.transform.position.x = 15.0f;
    spawn.components[1] = {ECS::TransformComponent::kTypeId, sizeof(transform), {},
                           reinterpret_cast<const uint8_t*>(&transform)};
    auto journal = std::make_unique<PatchJournal>();
    ASSERT_TRUE(journal->PushSpawn(spawn));
    ASSERT_TRUE(journal->PushWrite({43, HealthId, reinterpret_cast<const uint8_t*>(&health), sizeof(health)}));
    ASSERT_TRUE(journal->PushSpawn({43, 0, 0}));
    ASSERT_EQ(journal->Apply(world), ValidateResult::Ok);
    EXPECT_EQ(world.Resolve(42).version, 7u);
    ASSERT_NE(world.GetComponent<Health>(42), nullptr);
    ASSERT_NE(world.GetComponent<Health>(43), nullptr);
    ASSERT_NE(world.GetComponent<ECS::TransformComponent>(42), nullptr);
    EXPECT_EQ(world.GetComponent<Health>(42)->value, 32u);
    EXPECT_EQ(world.GetComponent<Health>(43)->value, 32u);
    EXPECT_FLOAT_EQ(world.GetComponent<ECS::TransformComponent>(42)->transform.position.x, 15.0f);
    EXPECT_EQ(journal->Apply(world), ValidateResult::EntityAlreadyExists);
    world.DestroyEntity(42);
    journal->Clear();
    ASSERT_TRUE(journal->PushSpawn(spawn));
    EXPECT_EQ(journal->Apply(world), ValidateResult::GenerationMismatch);
    journal->Clear();
    ASSERT_TRUE(journal->PushSpawn({42, 8, 0}));
    ASSERT_EQ(journal->Apply(world), ValidateResult::Ok);
    EXPECT_EQ(world.Resolve(42).version, 8u);
    EXPECT_NE(world.CreateEntity().id, 42u);
}

TEST(EcsMutationTests, MalformedSpawnNeverCreatesPartialEntities)
{
    RegisterHealth();
    ECS::EnsureStandardComponentsRegistered();
    ECS::WorldState world;
    auto journal = std::make_unique<PatchJournal>();
    EntitySpawnPatch spawn{2, 0, 1};
    auto check = [&](ValidateResult expected) {
        journal->Clear();
        ASSERT_TRUE(journal->PushSpawn({1, 0, 0}));
        ASSERT_TRUE(journal->PushSpawn(spawn));
        EXPECT_EQ(journal->Apply(world), expected);
        EXPECT_FALSE(world.IsAlive(1));
        EXPECT_FALSE(world.IsAlive(2));
    };
    spawn.components[0] = {ECS::INVALID_COMPONENT_TYPE, 1};
    check(ValidateResult::ComponentNotRegistered);
    spawn.components[0] = {HealthId, 1};
    check(ValidateResult::DataSizeMismatch);
    spawn.components[0] = {ECS::TransformComponent::kTypeId, sizeof(ECS::TransformComponent)};
    check(ValidateResult::DataSizeMismatch);
    spawn.componentCount = 2;
    spawn.components[0] = spawn.components[1] = {HealthId, sizeof(Health)};
    check(ValidateResult::InvalidSpawn);
    spawn.componentCount = kMaxSpawnComponents + 1;
    EXPECT_FALSE(journal->PushSpawn(spawn));
    spawn.componentCount = 1;
    spawn.components[0].dataLen = UINT16_MAX;
    EXPECT_FALSE(journal->PushSpawn(spawn));
}

TEST(EcsMutationTests, SparseImportsAndRetiredGenerationsLeaveLocalIdsAvailable)
{
    ECS::WorldState world;
    ASSERT_TRUE(world.EnsureEntity(ECS::INVALID_ENTITY_ID - 1));
    ASSERT_TRUE(world.EnsureEntity(1));
    auto restored = ECS::WorldState::Deserialize(world.Serialize());
    EXPECT_EQ(world.CreateEntity().id, 2u);
    EXPECT_EQ(restored.CreateEntity().id, 2u);
    ASSERT_TRUE(world.SpawnEntity({3, UINT16_MAX}));
    world.DestroyEntity(3);
    EXPECT_FALSE(world.SpawnEntity({3, 0}));
    EXPECT_FALSE(world.EnsureEntity(3));
    EXPECT_EQ(world.CreateEntity().id, 4u);
}

TEST(EcsMutationTests, SavesRetiredIdsAndNextGenerationsInReuseOrder)
{
    ECS::WorldState world;
    const auto a = world.CreateEntity();
    const auto b = world.CreateEntity();
    world.DestroyEntity(a.id);
    world.DestroyEntity(b.id);
    ASSERT_TRUE(world.SpawnEntity({3, UINT16_MAX}));
    world.DestroyEntity(3);
    auto bytes = world.Serialize();
    auto restored = ECS::WorldState::Deserialize(bytes);
    EXPECT_EQ(restored.Serialize(), bytes);
    EXPECT_FALSE(restored.RestoreEntity({a.id, 0}));
    EXPECT_FALSE(restored.RestoreEntity({3, UINT16_MAX}));
    for (int i = 0; i < 3; ++i)
    {
        const auto next = world.CreateEntity();
        const auto loaded = restored.CreateEntity();
        EXPECT_EQ(loaded.id, next.id);
        EXPECT_EQ(loaded.version, next.version);
        EXPECT_NE(loaded.id, 3u);
    }
    bytes.pop_back();
    EXPECT_THROW((void)ECS::WorldState::Deserialize(bytes), std::runtime_error);
}

TEST(EcsMutationTests, OldWritesAndStaleImagesCannotTouchRecycledIds)
{
    RegisterHealth();
    ECS::WorldState world;
    const auto old = world.CreateEntity();
    ASSERT_TRUE(world.DestroyEntity(old));
    const auto next = world.CreateEntity();
    world.AddComponent<Health>(next, {100});
    AuthorityTable table;
    table.Register(HealthId, ReplicationAuthority::ServerOwned);
    DecodedDeltaSnapshot legacy;
    legacy.dirtyEntityCount = 1;
    AppendHealth(legacy.payload, old.id, 12);
    EXPECT_FALSE(MakeDeltaSnapshotApplyFn(table)(world, legacy));
    EXPECT_FALSE(world.RestoreEntity({next.id, old.version}));
    EXPECT_EQ(world.GetComponent<Health>(next)->value, 100u);
    ASSERT_TRUE(world.RestoreEntity({next.id, 402}));
    EXPECT_FALSE(world.IsValid(next));
    EXPECT_EQ(world.Resolve(next.id).version, 402);
    EXPECT_FALSE(world.HasComponent<Health>(next.id));
}

TEST(EcsMutationTests, BothDeltaHeadersPreserveDespawnGenerationEndToEnd)
{
    for (const auto schema : {0u, 1u})
    {
        ECS::WorldState world;
        AuthorityTable table;
        const auto old = world.CreateEntity();
        world.DestroyEntity(old.id);
        const auto current = world.CreateEntity();
        for (const auto handle : {old, current})
        {
            ::SagaEngine::Replication::DeltaSnapshotBuilder builder;
            builder.BeginSnapshot(1, 2, 1, 0);
            builder.SetSchemaVersion(schema);
            builder.AddTombstone(handle.id, handle.version);
            const auto chunks = builder.Finalize();
            ASSERT_EQ(chunks.size(), 1u);
            const auto& bytes = chunks.front();
            EXPECT_EQ(bytes.size(), (schema ? 40u : 36u) + (handle.version ? 8u : 6u));
            ::SagaEngine::Replication::DeltaSnapshotDecoder decoder;
            ASSERT_TRUE(decoder.Decode(bytes.data(), bytes.size()));
            ASSERT_EQ(decoder.GetDeltas().size(), 1u);
            EXPECT_EQ(decoder.GetDeltas()[0].generation, handle.version);
            const auto wire = DecodeDeltaWire(bytes.data(), bytes.size());
            ASSERT_TRUE(wire.success) << wire.error;
            EXPECT_EQ(wire.decoded.schemaVersion, schema);
            ASSERT_EQ(wire.decoded.entities.size(), 1u);
            EXPECT_EQ(wire.decoded.entities.front().generation, handle.version);
            EXPECT_FALSE(DecodeDeltaWire(bytes.data(), bytes.size() - 1).success);
            EXPECT_FALSE(decoder.Decode(bytes.data(), bytes.size() - 1));
            DecodedDeltaSnapshot delta;
            delta.dirtyEntityCount = wire.decoded.entityCount;
            delta.payload = wire.decoded.payload;
            const auto apply = MakeDeltaSnapshotApplyFn(table);
            EXPECT_EQ(apply(world, delta), handle == current);
            EXPECT_EQ(world.IsValid(current), handle == old);
        }
    }
}

} // namespace
} // namespace SagaEngine::Client::Replication
