// SPDX-License-Identifier: MPL-2.0
/// @file ComponentEventsTests.cpp
/// @brief Tests component events across world updates and entity lifetimes.

#include "SagaEngine/ECS/Query.h"
#include "SagaEngine/ECS/ArchetypeMigration.h"
#include "SagaEngine/ECS/Components/TransformComponent.h"
#include "SagaEngine/ECS/StandardComponents.h"

#include <gtest/gtest.h>

namespace SagaEngine::ECS {
namespace {

struct EventCount { int value; };
struct EventTag {};

class ComponentEventsTests : public ::testing::Test
{
protected:
    WorldState world;
    void SetUp() override
    {
        auto& registry = ComponentRegistry::Instance();
        if (!registry.IsRegistered<EventCount>())
            registry.Register<EventCount>(0x71700006, "EventCount");
        if (!registry.IsRegistered<EventTag>())
            registry.Register<EventTag>(0x71700007, "EventTag");
    }
};

TEST_F(ComponentEventsTests, RawTypedAndMigrationWritesUseTheSameEventStream)
{
    const auto entity = world.CreateEntity();
    std::vector<ComponentEvent> events;
    for (const auto kind : {ComponentEvent::Added, ComponentEvent::Modified, ComponentEvent::Removed})
        ASSERT_NE(world.Observers().RegisterGlobal(kind, [&](EntityId id, ComponentTypeId type, ComponentEvent event) {
            EXPECT_EQ(id, entity.id);
            EXPECT_EQ(type, GetComponentTypeId<EventCount>());
            events.push_back(event);
        }), kInvalidObserverHandle);

    ArchetypeMigrator migrator(world);
    ASSERT_EQ(migrator.AddComponent(entity, GetComponentTypeId<EventCount>()), MigrationResult::Success);
    const EventCount value{5};
    ASSERT_NE(world.WriteComponentRaw(entity.id, GetComponentTypeId<EventCount>(),
        {reinterpret_cast<const uint8_t*>(&value), sizeof(value)}), nullptr);
    world.AddComponent<EventCount>(entity, value);
    world.RemoveComponent<EventCount>(entity);
    world.RemoveComponent<EventCount>(entity);
    EXPECT_TRUE(events.empty());
    world.DispatchComponentEvents();
    EXPECT_EQ(events, (std::vector<ComponentEvent>{
        ComponentEvent::Added, ComponentEvent::Modified, ComponentEvent::Removed}));
}

TEST_F(ComponentEventsTests, RejectedDraftDoesNotLeakEventsOrChanges)
{
    const auto entity = world.CreateEntity();
    const auto before = world.Changes();
    std::vector<EntityHandle> events;
    ASSERT_NE(world.Observers().Observe<EventTag>(ComponentEvent::Added,
        [&](EntityHandle h) { events.push_back(h); }), kInvalidObserverHandle);
    const auto update = [&](WorldState& draft) {
        EXPECT_TRUE(draft.AddTag<EventTag>(draft.Resolve(entity.id)));
        draft.DispatchComponentEvents();
        EXPECT_TRUE(events.empty());
    };
    EXPECT_FALSE(world.TryUpdate([&](WorldState& draft) { update(draft); return false; }));
    world.DispatchComponentEvents();
    EXPECT_TRUE(events.empty());
    EXPECT_EQ(world.Changes().revision, before.revision);
    ASSERT_TRUE(world.TryUpdate([&](WorldState& draft) { update(draft); return true; }));
    EXPECT_EQ(Query(&world).ChangedSince<EventTag>(before).Handles(), std::vector<EntityHandle>{entity});
    world.DispatchComponentEvents();
    EXPECT_EQ(events, std::vector<EntityHandle>{entity});
}

TEST_F(ComponentEventsTests, DestroyPreservesGenerationAndOrdersRemovalsByType)
{
    const auto old = world.CreateEntity();
    ASSERT_TRUE(world.AddTag<EventTag>(old));
    world.AddComponent<EventCount>(old);
    std::vector<ComponentTypeId> types;
    ASSERT_NE(world.Observers().RegisterGlobal(ComponentEvent::Removed,
        [&](EntityId, ComponentTypeId type, ComponentEvent) { types.push_back(type); }), 0u);
    EntityHandle removed;
    ASSERT_NE(world.Observers().Observe<EventTag>(ComponentEvent::Removed,
        [&](EntityHandle entity) { removed = entity; }), 0u);
    ASSERT_TRUE(world.DestroySubtree(old));
    const auto replacement = world.CreateEntity();
    ASSERT_EQ(replacement.id, old.id);
    world.DispatchComponentEvents();
    EXPECT_EQ(removed, old);
    EXPECT_FALSE(world.IsValid(removed));
    EXPECT_EQ(types, (std::vector<ComponentTypeId>{
        GetComponentTypeId<EventCount>(), GetComponentTypeId<EventTag>()}));
}

TEST_F(ComponentEventsTests, DispatchDefersNestedWritesAndHonorsUnsubscribe)
{
    const auto entity = world.CreateEntity();
    int calls = 0;
    ObserverHandle cancel{};
    ASSERT_NE(world.Observers().Observe<EventCount>(ComponentEvent::Added, [&](EntityHandle h) {
        ++calls;
        world.Observers().Unregister(cancel);
        world.AddComponent<EventCount>(h, {2});
        world.DispatchComponentEvents();
    }), 0u);
    cancel = world.Observers().Observe<EventCount>(ComponentEvent::Added, [&](EntityHandle) { FAIL(); });
    ASSERT_NE(world.Observers().Observe<EventCount>(ComponentEvent::Modified,
        [&](EntityHandle) { ++calls; }), 0u);
    world.AddComponent<EventCount>(entity, {1});
    ASSERT_NE(world.Observers().Observe<EventCount>(ComponentEvent::Added, [&](EntityHandle) { FAIL(); }), 0u);
    world.DispatchComponentEvents();
    EXPECT_EQ(calls, 1);
    world.DispatchComponentEvents();
    EXPECT_EQ(calls, 2);
}

TEST_F(ComponentEventsTests, CopyIsIsolatedAndMoveTransfersPendingEvents)
{
    const auto entity = world.CreateEntity();
    int calls = 0;
    ASSERT_NE(world.Observers().Observe<EventTag>(ComponentEvent::Added,
        [&](EntityHandle h) { EXPECT_EQ(h, entity); ++calls; }), 0u);
    ASSERT_TRUE(world.AddTag<EventTag>(entity));
    auto copy = world;
    EXPECT_EQ(copy.Observers().ObserverCount(), 0u);
    copy.DispatchComponentEvents();
    EXPECT_EQ(calls, 0);
    WorldState moved(std::move(world));
    moved.DispatchComponentEvents();
    EXPECT_EQ(calls, 1);
}

TEST_F(ComponentEventsTests, KeepWorldTracksTheAdjustedLocalTransform)
{
    EnsureStandardComponentsRegistered();
    const auto a = world.CreateEntity();
    const auto b = world.CreateEntity();
    world.AddComponent<TransformComponent>(a).transform.position.x = 4;
    world.AddComponent<TransformComponent>(b);
    const auto since = world.Changes();
    ASSERT_TRUE(world.SetParent(b, a, ReparentMode::KeepWorld));
    EXPECT_EQ(Query(&world).ChangedSince<TransformComponent>(since).Handles(), std::vector<EntityHandle>{b});
}

} // namespace
} // namespace SagaEngine::ECS
