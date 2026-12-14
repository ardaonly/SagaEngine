// SPDX-License-Identifier: MPL-2.0
/// @file QueryTests.cpp
/// @brief Tests typed queries, tags and change cursors.

#include "SagaEngine/ECS/Query.h"
#include "SagaEngine/ECS/WorldState.h"

#include <gtest/gtest.h>

namespace SagaEngine::ECS {
namespace {

struct QueryPosition { float x; };
struct QueryVisible { bool visible; };

struct EnemyTag {};
struct SleepingTag {};

class TypedQueryTests : public ::testing::Test
{
protected:
    WorldState world;
    void SetUp() override
    {
        auto& registry = ComponentRegistry::Instance();
        if (!registry.IsRegistered<QueryPosition>())
            registry.Register<QueryPosition>(0x71700001, "QueryPosition");
        if (!registry.IsRegistered<EnemyTag>())
            registry.Register<EnemyTag>(0x71700004, "EnemyTag");
        if (!registry.IsRegistered<SleepingTag>())
            registry.Register<SleepingTag>(0x71700005, "SleepingTag");
    }
};

TEST_F(TypedQueryTests, ReusesResultsAndScansOnlyTheSmallestBlock)
{
    std::vector<EntityHandle> expected;
    for (int i = 0; i < 256; ++i)
    {
        const auto entity = world.CreateEntity();
        world.AddComponent<QueryPosition>(entity, {float(i)});
        if (i % 8 == 0)
        {
            ASSERT_TRUE(world.AddTag<EnemyTag>(entity));
            expected.push_back(entity);
        }
    }
    const auto cursor = world.Changes();
    Query active(&world);
    active.WithComponent<QueryPosition>().WithTag<EnemyTag>().WithoutTag<SleepingTag>();
    std::vector<EntityHandle> rows;
    const auto stats = active.Collect(rows);
    EXPECT_EQ(stats.candidates, 32u);
    EXPECT_EQ(stats.matched, expected.size());
    EXPECT_EQ(rows, expected);
    const auto capacity = rows.capacity();
    ASSERT_TRUE(world.RemoveTag<EnemyTag>(expected.front()));
    expected.erase(expected.begin());
    ASSERT_TRUE(world.AddTag<SleepingTag>(expected.back()));
    expected.pop_back();
    active.Collect(rows);
    EXPECT_EQ(rows, expected);
    EXPECT_EQ(rows.capacity(), capacity);
    active.ChangedSince<QueryPosition>(cursor);
    EXPECT_EQ(active.Collect(rows).matched, 0u);
    EXPECT_TRUE(rows.empty());
    ASSERT_TRUE(world.MarkModified<QueryPosition>(expected.back()));
    EXPECT_EQ(active.Execute(), std::vector<EntityId>{expected.back().id});
    EXPECT_EQ((world.Query<QueryPosition, EnemyTag, EnemyTag>()),
              Query(&world).WithTag<EnemyTag>().WithComponent<QueryPosition>().Handles());
    EXPECT_EQ(world.Query<>(), Query(&world).Handles());
    EXPECT_EQ(active.Handles(), std::vector<EntityHandle>{expected.back()});
    EXPECT_EQ(Query(nullptr).Collect(rows).matched, 0u);
    EXPECT_TRUE(rows.empty());
}

TEST_F(TypedQueryTests, WideQueryAndContradictoryTermsRespectSwapRemoval)
{
    Query query(&world);
    for (unsigned i = 0; i < 12; ++i) query.WithoutComponent(0x71930000 + i);
    const auto a = world.CreateEntity();
    const auto b = world.CreateEntity();
    const auto c = world.CreateEntity();
    for (auto entity : {a, b, c}) ASSERT_TRUE(world.AddTag<EnemyTag>(entity));
    ASSERT_TRUE(world.RemoveTag<EnemyTag>(a));
    query.WithTag<EnemyTag>();
    EXPECT_EQ(query.Execute(), (std::vector<EntityId>{b.id, c.id}));
    query.WithoutTag<EnemyTag>();
    EXPECT_TRUE(query.Handles().empty());
}

TEST_F(TypedQueryTests, CachedOutputTracksReplacementsAndMultipleCursors)
{
    const auto start = world.Changes();
    const auto a = world.CreateEntity();
    const auto b = world.CreateEntity();
    world.AddComponent<QueryPosition>(a, {1});
    world.AddComponent<QueryPosition>(b, {2});
    const auto mid = world.Changes();
    Query query(&world);
    query.ChangedSince<QueryPosition>(mid).ChangedSince<QueryPosition>(start).WithoutTag<SleepingTag>();
    std::vector<EntityHandle> rows;
    ASSERT_TRUE(world.MarkModified<QueryPosition>(a));
    ASSERT_EQ(query.Collect(rows).matched, 1u);
    EXPECT_EQ(rows.front(), a);
    ASSERT_TRUE(world.TryUpdate([&](WorldState& draft) {
        draft.DestroyEntity(a.id);
        const auto replacement = draft.CreateEntity();
        draft.AddComponent<QueryPosition>(replacement, {3});
        return draft.MarkModified<QueryPosition>(draft.Resolve(b.id));
    }));
    query.Collect(rows);
    const auto replacement = world.Resolve(a.id);
    EXPECT_NE(replacement, a);
    EXPECT_EQ(rows, (std::vector<EntityHandle>{replacement, b}));
    const auto reference = query.WithFilter([](EntityId) { return true; }).Handles();
    EXPECT_EQ(rows, reference);
}

TEST_F(TypedQueryTests, TagsShareComponentLifetimeAndPersistInTheWorld)
{
    const auto a = world.CreateEntity();
    const auto b = world.CreateEntity();
    world.AddComponent<QueryPosition>(b, {2});
    world.AddComponent<QueryPosition>(a, {1});
    ASSERT_TRUE(world.AddTag<EnemyTag>(b));
    ASSERT_TRUE(world.AddTag<EnemyTag>(a));
    EXPECT_FALSE(world.AddTag<EnemyTag>(a));
    ASSERT_TRUE(world.AddTag<SleepingTag>(a));
    EXPECT_EQ((world.Query<EnemyTag, QueryPosition>()), (std::vector<EntityHandle>{a, b}));
    const auto awake = Query(&world).WithTag<EnemyTag>().WithoutTag<SleepingTag>();
    EXPECT_EQ(awake.Handles(), std::vector<EntityHandle>{b});
    EXPECT_EQ(Query(&world).WithoutComponent<QueryPosition>().Handles().size(), 0u);
    const auto copy = WorldState::Deserialize(world.Serialize());
    EXPECT_TRUE(copy.HasTag<SleepingTag>(copy.Resolve(a.id)));
    ASSERT_TRUE(world.RemoveTag<SleepingTag>(a));
    EXPECT_FALSE(world.RemoveTag<SleepingTag>(a));
    EXPECT_EQ(awake.Handles(), (std::vector<EntityHandle>{a, b}));
    ASSERT_TRUE(world.DestroyEntity(b));
    const auto replacement = world.CreateEntity();
    EXPECT_FALSE(world.HasTag<EnemyTag>(replacement));
    EXPECT_FALSE(world.AddTag<EnemyTag>(b));
}

TEST_F(TypedQueryTests, EachSkipsRecycledIdsAndKeepsTheCurrentRowAlive)
{
    const auto a = world.CreateEntity();
    const auto b = world.CreateEntity();
    world.AddComponent<QueryPosition>(a, {5});
    world.AddComponent<QueryPosition>(b, {6});
    ASSERT_TRUE(world.AddTag<EnemyTag>(a));
    ASSERT_TRUE(world.AddTag<EnemyTag>(b));
    int visits = 0;
    Query(&world).Each<EnemyTag, QueryPosition>([&](EntityHandle entity, EnemyTag, const QueryPosition& row) {
        ++visits;
        ASSERT_EQ(entity, a);
        ASSERT_TRUE(world.DestroyEntity(b));
        const auto replacement = world.CreateEntity();
        ASSERT_TRUE(world.AddTag<EnemyTag>(replacement));
        world.AddComponent<QueryPosition>(replacement, {9});
        world.RemoveComponent<QueryPosition>(entity);
        EXPECT_FLOAT_EQ(row.x, 5);
    });
    EXPECT_EQ(visits, 1);
}

TEST_F(TypedQueryTests, IndependentCursorsSurviveSwapRemovalAndIgnoreNoOpWrites)
{
    const auto a = world.CreateEntity();
    const auto b = world.CreateEntity();
    const auto start = world.Changes();
    world.AddComponent<QueryPosition>(a, {1});
    world.AddComponent<QueryPosition>(b, {2});
    const auto afterAdds = world.Changes();
    const auto changed = Query(&world).ChangedSince<QueryPosition>(afterAdds);
    world.RemoveComponent<QueryPosition>(a);
    world.AddComponent<QueryPosition>(b, {2});
    EXPECT_TRUE(changed.Handles().empty());
    EXPECT_EQ(Query(&world).ChangedSince<QueryPosition>(start).Handles(), std::vector<EntityHandle>{b});
    const auto* live = world.GetComponent<QueryPosition>(b);
    ASSERT_NE(live, nullptr);
    EXPECT_TRUE(changed.Handles().empty());
    world.GetComponent<QueryPosition>(b)->x = 3;
    ASSERT_TRUE(world.MarkModified<QueryPosition>(b));
    EXPECT_EQ(changed.Handles(), std::vector<EntityHandle>{b});
    const auto copy = world;
    EXPECT_TRUE(Query(&copy).ChangedSince<QueryPosition>(start).Handles().empty());
    EXPECT_FALSE(world.MarkModified<QueryPosition>(a));
    EXPECT_EQ(copy.Serialize(), world.Serialize());
}

TEST_F(TypedQueryTests, FilterCannotSelectAReplacementThroughAnOldId)
{
    const auto first = world.CreateEntity();
    const auto second = world.CreateEntity();
    const auto matches = Query(&world).WithFilter([&](EntityId id) {
        if (id == first.id)
        {
            EXPECT_TRUE(world.DestroyEntity(second));
            EXPECT_EQ(world.CreateEntity().id, second.id);
        }
        return true;
    }).Handles();
    EXPECT_EQ(matches, std::vector<EntityHandle>{first});
}

TEST(QueryTests, RegisteredTypesAndNumericIdsSelectTheSameLiveEntities)
{
    auto& registry = ComponentRegistry::Instance();
    if (!registry.IsRegistered<QueryPosition>())
        registry.Register<QueryPosition>(0x71700001, "QueryPosition");
    if (!registry.IsRegistered<QueryVisible>())
        registry.Register<QueryVisible>(0x71700002, "QueryVisible");
    WorldState world;
    const auto first = world.CreateEntity().id;
    const auto second = world.CreateEntity().id;
    const auto third = world.CreateEntity().id;
    for (const auto id : {third, second, first})
        world.AddComponent<QueryPosition>(id);
    world.AddComponent<QueryVisible>(third);
    world.AddComponent<QueryVisible>(first);

    Query query(&world);
    query.WithComponent<QueryPosition>().WithComponent<QueryVisible>();
    const std::vector<EntityId> both{first, third};
    EXPECT_EQ(query.Execute(), both);
    EXPECT_EQ(world.Query({0x71700002, 0x71700001, 0x71700002}), both);

    world.RemoveComponent<QueryVisible>(first);
    world.AddComponent<QueryVisible>(second);
    std::vector<EntityId> visited;
    query.WithFilter([&](EntityId id) {
        visited.push_back(id);
        return id == third;
    });
    EXPECT_EQ(query.Execute(), (std::vector<EntityId>{third}));
    EXPECT_EQ(visited, (std::vector<EntityId>{second, third}));
    EXPECT_TRUE(world.Query({0x71700003}).empty());
}

TEST(QueryTests, EmptyRequirementsFollowEntityLifetime)
{
    WorldState world;
    Query query(&world);
    EXPECT_TRUE(query.Execute().empty());
    const auto first = world.CreateEntity().id;
    const auto second = world.CreateEntity().id;
    world.DestroyEntity(first);
    EXPECT_EQ(query.Execute(), (std::vector<EntityId>{second}));
}

} // namespace
} // namespace SagaEngine::ECS
