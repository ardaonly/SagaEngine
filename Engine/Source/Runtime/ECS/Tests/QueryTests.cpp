// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/ECS/Query.h"
#include "SagaEngine/Simulation/WorldState.h"

#include <gtest/gtest.h>

namespace SagaEngine::ECS {
namespace {

struct QueryPosition { float x; };
struct QueryVisible { bool visible; };

TEST(QueryTests, RegisteredTypesAndNumericIdsSelectTheSameLiveEntities)
{
    auto& registry = ComponentRegistry::Instance();
    if (!registry.IsRegistered<QueryPosition>())
        registry.Register<QueryPosition>(0x71700001, "QueryPosition");
    if (!registry.IsRegistered<QueryVisible>())
        registry.Register<QueryVisible>(0x71700002, "QueryVisible");
    Simulation::WorldState world;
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
    Simulation::WorldState world;
    Query query(&world);
    EXPECT_TRUE(query.Execute().empty());
    const auto first = world.CreateEntity().id;
    const auto second = world.CreateEntity().id;
    world.DestroyEntity(first);
    EXPECT_EQ(query.Execute(), (std::vector<EntityId>{second}));
}

} // namespace
} // namespace SagaEngine::ECS
