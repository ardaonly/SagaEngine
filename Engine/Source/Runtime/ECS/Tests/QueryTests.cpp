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

TEST_F(TypedQueryTests, ScopesQueriesToLiveDescendantsWithoutReusingGlobalMembership)
{
    const auto house = world.CreateEntity();
    const auto other = world.CreateEntity();
    const auto door = world.CreateEntity();
    const auto room = world.CreateEntity();
    for (auto entity : {house, other, door, room}) ASSERT_TRUE(world.AddTag<EnemyTag>(entity));
    ASSERT_TRUE(world.SetParent(door, room));
    ASSERT_TRUE(world.SetParent(room, house));
    Query doors(&world);
    doors.WithTag<EnemyTag>();
    QueryCache cache;
    EXPECT_EQ(doors.Collect(cache).matched, 4u);
    doors.InChildren(house);
    EXPECT_EQ(doors.Collect(cache).candidates, 2u);
    EXPECT_TRUE(doors.Collect(cache).cacheHit);
    EXPECT_EQ(doors.InChildren(house, true).Collect(cache).matched, 3u);
    EXPECT_EQ(doors.InChildren(other).Collect(cache).matched, 0u);
    EXPECT_EQ(doors.InChildren(house).Collect(cache).matched, 2u);
    EXPECT_EQ(doors.Handles(), (std::vector<EntityHandle>{door, room}));
    ASSERT_TRUE(world.SetParent(room, other));
    EXPECT_EQ(doors.Collect(cache).matched, 0u);
    EXPECT_EQ(doors.InChildren(house, true).Execute(), std::vector<EntityId>{house.id});
    WorldState foreign;
    EXPECT_TRUE(doors.InChildren(foreign.CreateEntity(), true).Handles().empty());
    world.DestroyEntity(house.id);
    const auto replacement = world.CreateEntity();
    ASSERT_TRUE(world.SetParent(room, replacement));
    EXPECT_TRUE(doors.InChildren(house, true).Handles().empty());
    EXPECT_TRUE(Query(&world).InChildren({}).Handles().empty());
}

TEST_F(TypedQueryTests, CachedBranchTracksPublishedHierarchyAndComponentChanges)
{
    const auto house = world.CreateEntity();
    const auto door = world.CreateEntity();
    ASSERT_TRUE(world.SetParent(door, house));
    world.AddComponent<QueryPosition>(door, {1});
    QueryCache cache;
    Query query(&world);
    query.InChildren(house).WithComponent<QueryPosition>().WithoutTag<SleepingTag>();
    EXPECT_EQ(query.Collect(cache).matched, 1u);
    const auto since = world.Changes();
    ASSERT_TRUE(world.MarkModified<QueryPosition>(door));
    EXPECT_TRUE(query.Collect(cache).cacheHit);
    EXPECT_EQ(Query(&world).InChildren(house).ChangedSince<QueryPosition>(since).Collect(cache).matched, 1u);
    ASSERT_TRUE(world.AddTag<SleepingTag>(door));
    EXPECT_EQ(query.Collect(cache).matched, 0u);
    ASSERT_TRUE(world.RemoveTag<SleepingTag>(door));
    EXPECT_EQ(query.Collect(cache).matched, 1u);
    const auto detach = [&](WorldState& draft) { return draft.ClearParent(draft.Resolve(door.id)); };
    EXPECT_FALSE(world.TryUpdate([&](WorldState& draft) { EXPECT_TRUE(detach(draft)); return false; }));
    EXPECT_TRUE(query.Collect(cache).cacheHit);
    ASSERT_TRUE(world.TryUpdate(detach));
    EXPECT_EQ(query.Collect(cache).matched, 0u);
    ASSERT_TRUE(world.SetParent(door, house));
    Query all(&world);
    all.InChildren(house, true);
    EXPECT_EQ(all.Collect(cache).matched, 2u);
    EXPECT_TRUE(all.Collect(cache).cacheHit);
    ASSERT_TRUE(world.DestroyEntity(door));
    EXPECT_EQ(all.Collect(cache).matched, 1u);
    ASSERT_TRUE(world.DestroyEntity(house));
    EXPECT_EQ(all.Collect(cache).matched, 0u);
}

TEST_F(TypedQueryTests, ParentQueryIsNearestFirstAndSharesNoCachedChildren)
{
    const auto root = world.CreateEntity();
    const auto middle = world.CreateEntity();
    const auto seat = world.CreateEntity();
    const auto child = world.CreateEntity();
    ASSERT_TRUE(world.SetParent(middle, root));
    ASSERT_TRUE(world.SetParent(seat, middle));
    ASSERT_TRUE(world.SetParent(child, seat));
    for (auto entity : {root, middle, seat, child}) ASSERT_TRUE(world.AddTag<EnemyTag>(entity));

    Query query(&world);
    QueryCache cache;
    query.WithTag<EnemyTag>().InChildren(seat);
    ASSERT_EQ(query.Collect(cache).matched, 1u);
    EXPECT_EQ(cache.Rows()[0], child);
    query.InParents(seat);
    const auto stats = query.Collect(cache);
    EXPECT_EQ(stats.candidates, 2u);
    EXPECT_EQ(query.Handles(), (std::vector<EntityHandle>{middle, root}));
    EXPECT_TRUE(query.Collect(cache).cacheHit);
    EXPECT_EQ(query.InParents(seat, true).Collect(cache).matched, 3u);
    EXPECT_EQ(query.Execute(), (std::vector<EntityId>{seat.id, middle.id, root.id}));
    EXPECT_EQ(query.InChildren(seat, true).Collect(cache).matched, 2u);
    query.InParents(seat).WithoutTag<SleepingTag>();
    ASSERT_TRUE(world.AddTag<SleepingTag>(middle));
    EXPECT_EQ(query.Handles(), std::vector<EntityHandle>{root});
    ASSERT_TRUE(world.SetParent(seat, root));
    EXPECT_EQ(query.Collect(cache).candidates, 1u);
    ASSERT_TRUE(world.ClearParent(seat));
    EXPECT_EQ(query.Collect(cache).matched, 0u);
    ASSERT_TRUE(world.DestroyEntity(seat));
    const auto reused = world.CreateEntity();
    ASSERT_TRUE(world.SetParent(reused, root));
    EXPECT_TRUE(query.InParents(seat, true).Handles().empty());
    WorldState other;
    EXPECT_TRUE(query.InParents(other.CreateEntity(), true).Handles().empty());
    EXPECT_TRUE(query.InParents({}).Handles().empty());
}

TEST_F(TypedQueryTests, ParentFilterRechecksTheChainAfterReparenting)
{
    const auto outer = world.CreateEntity();
    const auto inner = world.CreateEntity();
    const auto seat = world.CreateEntity();
    ASSERT_TRUE(world.SetParent(inner, outer));
    ASSERT_TRUE(world.SetParent(seat, inner));
    std::vector<EntityId> visited;
    const auto rows = Query(&world).InParents(seat).WithFilter([&](EntityId id) {
        visited.push_back(id);
        EXPECT_TRUE(world.ClearParent(inner));
        return true;
    }).Handles();
    EXPECT_EQ(visited, std::vector<EntityId>{inner.id});
    EXPECT_EQ(rows, std::vector<EntityHandle>{inner});
}

TEST_F(TypedQueryTests, RechecksHierarchyWhenFilterMovesAnotherRow)
{
    const auto root = world.CreateEntity();
    const auto first = world.CreateEntity();
    const auto second = world.CreateEntity();
    ASSERT_TRUE(world.SetParent(first, root));
    ASSERT_TRUE(world.SetParent(second, root));
    int calls = 0;
    const auto rows = Query(&world).InChildren(root).WithFilter([&](EntityId) {
        ++calls;
        EXPECT_TRUE(world.ClearParent(second));
        return true;
    }).Handles();
    EXPECT_EQ(calls, 1);
    EXPECT_EQ(rows, std::vector<EntityHandle>{first});
}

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

TEST_F(TypedQueryTests, CachedMembershipTracksOnlyTheRelevantStructure)
{
    const auto a = world.CreateEntity();
    world.AddComponent<QueryPosition>(a, {1});
    Query query(&world);
    query.WithComponent<QueryPosition>().WithoutTag<SleepingTag>();
    QueryCache cache;
    EXPECT_FALSE(query.Collect(cache).cacheHit);
    ASSERT_EQ(cache.Rows().size(), 1u);
    EXPECT_EQ(cache.Rows().front(), a);
    world.AddComponent<QueryPosition>(a, {2});
    ASSERT_TRUE(world.AddTag<EnemyTag>(a));
    const auto hit = query.Collect(cache);
    EXPECT_TRUE(hit.cacheHit);
    EXPECT_EQ(hit.candidates, 0u);
    EXPECT_EQ(hit.matched, 1u);
    ASSERT_TRUE(world.AddTag<SleepingTag>(a));
    EXPECT_FALSE(query.Collect(cache).cacheHit);
    EXPECT_TRUE(cache.Rows().empty());
    EXPECT_TRUE(query.Collect(cache).cacheHit);
    ASSERT_TRUE(world.RemoveTag<SleepingTag>(a));
    EXPECT_EQ(query.Collect(cache).matched, 1u);
    ASSERT_TRUE(world.DestroyEntity(a));
    const auto next = world.CreateEntity();
    world.AddComponent<QueryPosition>(next, {3});
    ASSERT_FALSE(query.Collect(cache).cacheHit);
    ASSERT_EQ(cache.Rows().size(), 1u);
    EXPECT_EQ(cache.Rows().front(), next);
    WorldState copy(world);
    EXPECT_FALSE(Query(&copy).WithComponent<QueryPosition>().WithoutTag<SleepingTag>().Collect(cache).cacheHit);
    EXPECT_EQ(cache.Rows().front(), copy.Resolve(next.id));
    EXPECT_EQ(Query(&world).WithTag<EnemyTag>().Collect(cache).matched, 0u);
    EXPECT_TRUE(cache.Rows().empty());
    EXPECT_EQ(query.Collect(cache).matched, 1u);
    EXPECT_EQ(cache.Rows().front(), next);
}

TEST_F(TypedQueryTests, CacheKeepsRejectedDraftAndNeverMemoizesCallbacks)
{
    const auto entity = world.CreateEntity();
    world.AddComponent<QueryPosition>(entity, {1});
    QueryCache cache;
    Query query(&world);
    query.WithComponent<QueryPosition>();
    ASSERT_EQ(query.Collect(cache).matched, 1u);
    const auto remove = [&](WorldState& draft) { draft.RemoveComponent<QueryPosition>(entity.id); };
    EXPECT_FALSE(world.TryUpdate([&](WorldState& draft) { remove(draft); return false; }));
    EXPECT_TRUE(query.Collect(cache).cacheHit);
    bool show = false;
    Query filtered = query;
    filtered.WithFilter([&](EntityId) { return show; });
    EXPECT_EQ(filtered.Collect(cache).matched, 0u);
    show = true;
    EXPECT_EQ(filtered.Collect(cache).matched, 1u);
    EXPECT_FALSE(query.Collect(cache).cacheHit);
    ASSERT_TRUE(world.TryUpdate([&](WorldState& draft) { remove(draft); return true; }));
    EXPECT_EQ(query.Collect(cache).matched, 0u);
    EXPECT_TRUE(cache.Rows().empty());
}

TEST_F(TypedQueryTests, RecentWritesMatchDenseScanAcrossSwapRemovalAndDrafts)
{
    std::vector<EntityHandle> actors;
    for (int i = 0; i < 256; ++i)
    {
        const auto h = world.CreateEntity();
        actors.push_back(h);
        world.AddComponent<QueryPosition>(h, {float(i)});
    }
    const auto cursor = world.Changes();
    ASSERT_TRUE(world.MarkModified<QueryPosition>(actors.back()));
    ASSERT_TRUE(world.MarkModified<QueryPosition>(actors[1]));
    ASSERT_TRUE(world.DestroyEntity(actors[1]));
    const auto replacement = world.CreateEntity();
    world.AddComponent<QueryPosition>(replacement, {4});
    ASSERT_TRUE(world.MarkModified<QueryPosition>(replacement));
    ASSERT_TRUE(world.AddTag<SleepingTag>(actors[5]));
    ASSERT_TRUE(world.MarkModified<QueryPosition>(actors[5]));
    Query changed(&world);
    changed.ChangedSince<QueryPosition>(cursor).WithoutTag<SleepingTag>();
    QueryCache cache;
    const auto stats = changed.Collect(cache);
    EXPECT_LT(stats.candidates, 10u);
    EXPECT_FALSE(stats.cacheHit);
    EXPECT_EQ(changed.Handles(), (std::vector<EntityHandle>{replacement, actors.back()}));
    EXPECT_FALSE(world.TryUpdate([&](WorldState& draft) {
        draft.AddComponent<QueryPosition>(actors[3].id, {9});
        return false;
    }));
    EXPECT_EQ(changed.Collect(cache).matched, 2u);
    ASSERT_TRUE(world.TryUpdate([&](WorldState& draft) {
        draft.AddComponent<QueryPosition>(actors[3].id, {8});
        return true;
    }));
    EXPECT_EQ(changed.Execute(), (std::vector<EntityId>{replacement.id, actors[3].id, actors.back().id}));
    const auto reference = Query(&world).ChangedSince<QueryPosition>(cursor).WithoutTag<SleepingTag>()
        .WithFilter([](EntityId) { return true; }).Handles();
    EXPECT_EQ(changed.Handles(), reference);
}

TEST_F(TypedQueryTests, OldCursorsFallBackAndRecentCursorsSurviveHistoryWrap)
{
    std::vector<EntityHandle> actors;
    for (int i = 0; i < 4096; ++i)
    {
        const auto actor = world.CreateEntity();
        world.AddComponent<QueryPosition>(actor);
        actors.push_back(actor);
    }
    const auto old = world.Changes();
    for (int i = 0; i < 720; ++i)
        ASSERT_TRUE(world.MarkModified<QueryPosition>(actors[i]));
    const auto last = world.Changes();
    ASSERT_TRUE(world.MarkModified<QueryPosition>(actors[42]));
    QueryCache cache;
    const auto full = Query(&world).ChangedSince<QueryPosition>(old).Collect(cache);
    EXPECT_EQ(full.candidates, actors.size());
    EXPECT_EQ(full.matched, 720u);
    const auto sparse = Query(&world).ChangedSince<QueryPosition>(old)
        .ChangedSince<QueryPosition>(last).Collect(cache);
    EXPECT_EQ(sparse.candidates, 1u);
    ASSERT_EQ(sparse.matched, 1u);
    EXPECT_EQ(cache.Rows().front(), actors[42]);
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
