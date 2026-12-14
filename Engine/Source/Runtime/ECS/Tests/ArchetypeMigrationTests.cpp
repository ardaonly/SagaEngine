// SPDX-License-Identifier: MPL-2.0

#include "SagaEngine/ECS/ArchetypeMigration.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <vector>

namespace SagaEngine::ECS {
namespace {

TEST(ArchetypeTests, ComponentSetsAreCanonicalAndReuseOneArchetype)
{
    ArchetypeManager manager;
    auto& first = manager.GetOrCreateArchetype({3, 1, 3, 2});
    auto& second = manager.GetOrCreateArchetype({2, 1, 3});

    EXPECT_EQ(&first, &second);
    EXPECT_EQ(first.GetComponentTypes(), (std::vector<ComponentTypeId>{1, 2, 3}));
    EXPECT_EQ(manager.GetAllArchetypes().size(), 1u);
}

struct Health { uint32_t value = 75; };
struct Speed { uint32_t value = 3; };
struct ExplicitOnly
{
    ExplicitOnly() = delete;
    explicit ExplicitOnly(uint32_t n) : value(n) {}
    uint32_t value;
};

constexpr ComponentTypeId healthId = 0x71720001;
constexpr ComponentTypeId speedId = 0x71720002;
constexpr ComponentTypeId explicitId = 0x71720003;

class ArchetypeMigrationTests : public ::testing::Test
{
protected:
    void SetUp() override
    {
        auto& registry = ComponentRegistry::Instance();
        if (!registry.IsRegistered<Health>())
            registry.Register<Health>(healthId, "MigrationHealth");
        if (!registry.IsRegistered<Speed>())
            registry.Register<Speed>(speedId, "MigrationSpeed");
        if (!registry.IsRegistered<ExplicitOnly>())
            registry.Register<ExplicitOnly>(explicitId, "MigrationExplicit");
    }

    WorldState world;
    ArchetypeMigrator migrator{world};
};

TEST_F(ArchetypeMigrationTests, DeferredValuesSurviveGrowthClearAndReentrantEnqueue)
{
    struct Large { uint32_t data[128] = {123}; };
    auto& types = ComponentRegistry::Instance();
    if (!types.IsRegistered<Large>()) types.Register<Large>(0x71720004, "MigrationLarge");
    const auto next = world.CreateEntity();
    migrator.EnqueueAdd<Large>(next, Large{});
    migrator.ClearDeferred();
    std::vector<EntityHandle> entities;
    for (uint32_t i = 0; i < 256; ++i)
    {
        entities.push_back(world.CreateEntity());
        migrator.EnqueueAdd<Health>(entities.back(), Health{i});
        migrator.EnqueueAdd<Large>(entities.back(), Large{{i + 1}});
    }
    migrator.SetOnMigration([&](auto id, const auto&, const auto& after) {
        if (id == entities.front().id && !after.HasComponent(GetComponentTypeId<Large>()))
            migrator.EnqueueAdd<Health>(next, Health{42});
    });
    ASSERT_EQ(migrator.FlushDeferred(), 512u);
    ASSERT_EQ(migrator.DeferredCount(), 1u);
    EXPECT_FALSE(world.HasComponent<Health>(next));
    ASSERT_EQ(migrator.FlushDeferred(), 1u);
    EXPECT_EQ(world.GetComponent<Health>(next)->value, 42u);
    for (std::size_t i = 0; i < entities.size(); ++i)
    {
        EXPECT_EQ(world.GetComponent<Health>(entities[i])->value, i);
        EXPECT_EQ(world.GetComponent<Large>(entities[i])->data[0], i + 1);
    }
    ASSERT_EQ(migrator.AddComponent(next, GetComponentTypeId<Large>()), MigrationResult::Success);
    EXPECT_EQ(world.GetComponent<Large>(next)->data[0], 123u);
}

TEST_F(ArchetypeMigrationTests, ImmediateMigrationMovesEntityAndNotifiesObserver)
{
    const auto entity = world.CreateEntity();
    world.AddComponent<Speed>(entity, {9});
    int notifications = 0;
    migrator.SetOnMigration([&](EntityId migrated, const Archetype& oldType,
                                const Archetype& newType) {
        EXPECT_EQ(migrated, entity.id);
        EXPECT_TRUE(oldType.HasComponent(speedId));
        EXPECT_FALSE(oldType.HasComponent(healthId));
        EXPECT_TRUE(newType.HasComponent(healthId));
        EXPECT_TRUE(newType.HasComponent(speedId));
        EXPECT_EQ(world.GetArchetype(entity), newType);
        EXPECT_TRUE(world.HasComponent<Health>(entity));
        ++notifications;
    });

    ASSERT_EQ(migrator.AddComponent(entity, healthId), MigrationResult::Success);
    ASSERT_NE(world.GetComponent<Health>(entity), nullptr);
    EXPECT_EQ(world.GetComponent<Health>(entity)->value, 75u);
    EXPECT_EQ(migrator.AddComponent<Health>(entity, {1}), MigrationResult::AlreadyHasComponent);
    EXPECT_EQ(world.GetComponent<Health>(entity)->value, 75u);
    EXPECT_EQ(notifications, 1);
    migrator.SetOnMigration({});
    ASSERT_EQ(migrator.RemoveComponent(entity, healthId), MigrationResult::Success);
    EXPECT_FALSE(world.HasComponent<Health>(entity));
    ASSERT_NE(world.GetComponent<Speed>(entity), nullptr);
    EXPECT_EQ(world.GetComponent<Speed>(entity)->value, 9u);
    EXPECT_EQ(migrator.RemoveComponent(entity, healthId), MigrationResult::DoesNotHaveComponent);
}

TEST_F(ArchetypeMigrationTests, ExactAndSubsetQueriesFollowLiveBlocks)
{
    const auto empty = world.CreateEntity();
    const auto first = world.CreateEntity();
    const auto both = world.CreateEntity();
    const auto last = world.CreateEntity();
    world.AddComponent<Health>(last);
    world.AddComponent<Health>(both);
    world.AddComponent<Speed>(both);
    world.AddComponent<Health>(first);

    const Archetype onlyHealth({healthId, healthId});
    EXPECT_EQ(world.Query({healthId}), (std::vector<EntityId>{first.id, both.id, last.id}));
    EXPECT_EQ(world.QueryExact(onlyHealth), (std::vector<EntityId>{first.id, last.id}));
    EXPECT_EQ(world.QueryExact(Archetype{}), (std::vector<EntityId>{empty.id}));
    EXPECT_EQ(world.GetArchetype(empty), Archetype{});
    EXPECT_EQ(world.GetArchetype(both), Archetype({speedId, healthId}));
    world.RemoveComponent<Speed>(both);
    EXPECT_EQ(world.QueryExact(onlyHealth), world.Query({healthId}));
    ASSERT_TRUE(world.DestroyEntity(first));
    EXPECT_FALSE(world.GetArchetype(first).has_value());
    EXPECT_EQ(world.QueryExact(onlyHealth), (std::vector<EntityId>{both.id, last.id}));
}

TEST_F(ArchetypeMigrationTests, DeferredQueueReportsOnlySuccessfulMigrations)
{
    const auto entity = world.CreateEntity();
    world.AddComponent<Speed>(entity);
    Health health{41};
    migrator.EnqueueAdd<Health>(entity, health);
    health.value = 0;
    migrator.EnqueueRemove(entity, speedId);
    migrator.EnqueueRemove(entity, speedId);
    migrator.EnqueueAdd({}, speedId);
    EXPECT_EQ(migrator.DeferredCount(), 4u);
    EXPECT_FALSE(world.HasComponent<Health>(entity));
    EXPECT_EQ(migrator.FlushDeferred(), 2u);
    EXPECT_EQ(migrator.DeferredCount(), 0u);
    ASSERT_NE(world.GetComponent<Health>(entity), nullptr);
    EXPECT_EQ(world.GetComponent<Health>(entity)->value, 41u);
    EXPECT_FALSE(world.HasComponent<Speed>(entity));
}

TEST_F(ArchetypeMigrationTests, RecycledAndForeignHandlesCannotEditCurrentOccupant)
{
    WorldState other;
    const auto old = world.CreateEntity();
    const auto foreign = other.CreateEntity();
    ASSERT_EQ(old.id, foreign.id);
    EXPECT_EQ(migrator.AddComponent(foreign, speedId), MigrationResult::EntityNotFound);
    EXPECT_FALSE(world.GetArchetype(foreign));
    migrator.EnqueueAdd(old, speedId);
    migrator.EnqueueRemove(old, healthId);
    ASSERT_TRUE(world.DestroyEntity(old));
    const auto current = world.CreateEntity();
    ASSERT_EQ(old.id, current.id);
    world.AddComponent<Health>(current, {55});
    const auto before = world.Serialize();
    EXPECT_EQ(migrator.FlushDeferred(), 0u);
    EXPECT_EQ(world.Serialize(), before);
    EXPECT_EQ(world.GetArchetype(current), Archetype({healthId}));
}

TEST_F(ArchetypeMigrationTests, ObserverCanQueueWorkForTheNextFlush)
{
    const auto entity = world.CreateEntity();
    migrator.SetOnMigration([&](EntityId, const Archetype&, const Archetype& after) {
        if (!after.HasComponent(speedId))
            migrator.EnqueueAdd(entity, speedId);
    });
    migrator.EnqueueAdd(entity, healthId);
    EXPECT_EQ(migrator.FlushDeferred(), 1u);
    EXPECT_EQ(migrator.DeferredCount(), 1u);
    EXPECT_FALSE(world.HasComponent<Speed>(entity));
    EXPECT_EQ(migrator.FlushDeferred(), 1u);
    EXPECT_TRUE(world.HasComponent<Speed>(entity));
    EXPECT_EQ(migrator.DeferredCount(), 0u);
}

TEST_F(ArchetypeMigrationTests, ReplicatedAndOpaqueDataAreVisibleAfterRestore)
{
    const auto entity = world.CreateEntity();
    constexpr ComponentTypeId opaque = 0x71720009;
    const uint8_t bytes[] = {1, 2, 3};
    ASSERT_NE(world.WriteComponentRaw(entity.id, opaque, bytes), nullptr);
    ASSERT_TRUE(world.TryUpdate([&](WorldState& draft) {
        draft.AddComponent<Health>(entity.id, {18});
        return true;
    }));
    const Archetype signature({opaque, healthId});
    const auto before = world.Serialize();
    EXPECT_EQ(world.GetArchetype(entity), signature);
    EXPECT_EQ(world.QueryExact(signature), (std::vector<EntityId>{entity.id}));
    EXPECT_EQ(world.Serialize(), before);
    migrator.EnqueueRemove(entity, healthId);
    world = WorldState::Deserialize(before);
    EXPECT_EQ(migrator.FlushDeferred(), 0u);
    EXPECT_FALSE(world.GetArchetype(entity));
    EXPECT_EQ(world.GetArchetype(world.Resolve(entity.id)), signature);
    EXPECT_EQ(world.Serialize(), before);
}

TEST_F(ArchetypeMigrationTests, UnknownAndNonDefaultTypesDoNotInventComponentValues)
{
    const auto entity = world.CreateEntity();
    const auto before = world.Serialize();
    EXPECT_EQ(migrator.AddComponent(entity, INVALID_COMPONENT_TYPE), MigrationResult::InvalidComponent);
    EXPECT_EQ(migrator.AddComponent(entity, explicitId), MigrationResult::MissingDefault);
    EXPECT_EQ(world.Serialize(), before);
    ASSERT_EQ(migrator.AddComponent<ExplicitOnly>(entity, ExplicitOnly(7)), MigrationResult::Success);
    ASSERT_NE(world.GetComponent<ExplicitOnly>(entity), nullptr);
    EXPECT_EQ(world.GetComponent<ExplicitOnly>(entity)->value, 7u);
}

} // namespace
} // namespace SagaEngine::ECS
