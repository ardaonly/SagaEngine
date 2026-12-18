// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/Replication/Interest/InterestArea.h"
#include "SagaEngine/Replication/ReplicationManager.h"
#include "SagaEngine/Client/Replication/InterestManagement.h"
#include "SagaEngine/Replication/Interest/VisibilityGraph.h"
#include <algorithm>
#include <limits>
#include <array>
#include <cmath>
#include <gtest/gtest.h>
#include <thread>
#include <chrono>

using namespace SagaEngine::Replication::Interest;

TEST(InterestIndex, MatchesRadiusScanThroughMovesAndReconfiguration) {
    using Update = InterestManager::PositionUpdate;
    InterestManager scan, grid;
    constexpr auto inf = std::numeric_limits<float>::infinity();
    const std::array initial{
        Update{1, Vector3{-.0000001f, 0, 0}}, Update{2, Vector3{4, 0, 0}},
        Update{3, Vector3{-4, 0, 0}}, Update{4, Vector3{0, 4.01f, 0}},
        Update{5, Vector3{3, 0, 3}}, Update{6, Vector3{0, 0, -4}},
        Update{7, Vector3{inf, 0, 0}}, Update{8, Vector3{NAN, 0, 0}}};
    for (auto* manager : {&scan, &grid}) {
        manager->BindObserver(9, 1);
        manager->UpdateEntityPositions(initial);
    }
    const auto compare = [&] {
        auto expected = scan.GetVisibleEntities(9);
        auto actual = grid.GetVisibleEntities(9);
        std::sort(expected.begin(), expected.end());
        std::sort(actual.begin(), actual.end());
        EXPECT_EQ(actual, expected);
    };
    for (float radius : {4.f, 0.f, -1.f, inf, 1.e-32f, 20.f, 2.f}) {
        scan.SetConfig({.cullRadius = radius});
        grid.SetConfig({.cullRadius = radius, .useSpatialIndex = true});
        compare();
    }
    const std::array changes{
        Update{1, Vector3{-10, 0, -8}}, Update{7, Vector3{-10, 0, -9}},
        Update{2, std::nullopt}, Update{2, Vector3{-12, 0, -8}},
        Update{4, Vector3{-10, 0, -8}}, Update{4, std::nullopt}};
    for (auto* manager : {&scan, &grid}) manager->UpdateEntityPositions(changes);
    compare();
    for (auto* manager : {&scan, &grid}) manager->UpdateEntityPosition(2, {-12, 8, -8});
    compare();
    grid.RemoveEntity(7);
    scan.RemoveEntity(7);
    compare();
    grid.SetConfig(scan.GetConfig());
    compare();
    grid.RemoveEntity(1);
    EXPECT_TRUE(grid.GetVisibleEntities(9).empty());
}

TEST(InterestIndex, ExplicitSubscriptionStillRestrictsNearbyEntities) {
    InterestManager manager({.cullRadius = 10, .useSpatialIndex = true});
    manager.BindObserver(20, 1);
    const auto area = manager.CreateArea({5, 0, 0}, 1);
    manager.UpdateEntityPosition(1, {});
    manager.UpdateEntityPosition(2, {5, 0, 0});
    manager.SubscribeClientToArea(20, area);
    EXPECT_EQ(manager.GetVisibleEntities(20), std::vector<EntityId>{2});
    manager.UnsubscribeClientFromArea(20, area);
    EXPECT_EQ(manager.GetVisibleEntities(20).size(), 2u);
    manager.RemoveEntity(1);
    EXPECT_TRUE(manager.GetVisibleEntities(20).empty());
}

TEST(InterestIndex, MovingAcrossEmptyCellsDoesNotGrowGraph) {
    VisibilityGraph graph({.cellSize = 1});
    using Update = InterestManager::PositionUpdate;
    const std::array moves{Update{10, Vector3{-1, 0, 0}}, Update{10, Vector3{1, 0, 0}},
                           Update{10, Vector3{1, 0, 0}}, Update{11, Vector3{0, 0, 0}},
                           Update{11, std::nullopt}};
    graph.UpdateEntities(moves);
    EXPECT_EQ(graph.GetStatistics().totalCells, 1u);
    EXPECT_EQ(graph.QueryEntitiesInRadius({}, 1), std::vector<EntityId>{10});
    graph.UpdateClient(9, {1, 0, 0}, 0);
    graph.RemoveEntity(10);
    EXPECT_EQ(graph.GetStatistics().totalCells, 1u);
    graph.UpdateEntity(12, {1, 0, 0});
    EXPECT_EQ(graph.QueryObserversOf(12), std::vector<ClientId>{9});
}

class InterestTest : public ::testing::Test {
protected:
    std::unique_ptr<InterestManager> _interest;
    
    void SetUp() override {
        InterestConfig config;
        config.viewRadius = 100.0f;
        config.cullRadius = 150.0f;
        config.updateFrequency = 20.0f;
        _interest = std::make_unique<InterestManager>(config);
    }
};

TEST_F(InterestTest, BatchedPositionsPreserveOrderAndAreaTransitions) {
    using Update = InterestManager::PositionUpdate;
    const std::array positions{Update{1, Vector3{}}, Update{2, Vector3{2, 0, 0}},
                               Update{3, Vector3{60, 0, 0}}};
    _interest->BindObserver(7, 1);
    _interest->UpdateEntityPositions(positions);
    EXPECT_EQ(_interest->GetVisibleEntities(7).size(), 3u);
    const auto left = _interest->CreateArea({}, 10);
    const auto right = _interest->CreateArea({60, 0, 0}, 10);
    _interest->UpdateEntityPositions(positions);
    EXPECT_EQ(_interest->GetEntityArea(2), left);
    EXPECT_EQ(_interest->GetEntityArea(3), right);
    const std::array changes{Update{2, Vector3{50, 0, 0}}, Update{3, std::nullopt},
                             Update{2, std::nullopt}, Update{2, Vector3{61, 0, 0}}};
    _interest->UpdateEntityPositions(changes);
    EXPECT_EQ(_interest->GetEntityArea(1), left);
    EXPECT_EQ(_interest->GetEntityArea(2), right);
    EXPECT_EQ(_interest->GetEntitiesInArea(right), std::vector<EntityId>{2});
    Vector3 position;
    EXPECT_FALSE(_interest->GetEntityPosition(3, position));
    ASSERT_TRUE(_interest->GetEntityPosition(2, position));
    EXPECT_EQ(position, Vector3(61, 0, 0));
    _interest->RemoveEntity(2);
    EXPECT_TRUE(_interest->GetEntitiesInArea(right).empty());
}

TEST_F(InterestTest, CreateArea) {
    Vector3 center(0.0f, 0.0f, 0.0f);
    AreaId id = _interest->CreateArea(center, 50.0f);
    
    EXPECT_EQ(id, 1);
    EXPECT_EQ(_interest->GetEntitiesInArea(id).size(), 0);
}

TEST_F(InterestTest, AreaContains) {
    Vector3 center(0.0f, 0.0f, 0.0f);
    AreaId id = _interest->CreateArea(center, 50.0f);
    
    Vector3 inside(10.0f, 10.0f, 10.0f);
    Vector3 outside(100.0f, 100.0f, 100.0f);
    
    auto entities = _interest->GetEntitiesInArea(id);
    EXPECT_EQ(entities.size(), 0);
    
    _interest->UpdateEntityPosition(1, inside);
    _interest->Update(0.1f);
    
    EXPECT_EQ(_interest->GetEntityArea(1), id);
    
    _interest->UpdateEntityPosition(1, outside);
    _interest->Update(0.1f);
    
    EXPECT_NE(_interest->GetEntityArea(1), id);
}

TEST_F(InterestTest, ClientSubscription) {
    Vector3 center(0.0f, 0.0f, 0.0f);
    AreaId areaId = _interest->CreateArea(center, 50.0f);
    
    ClientId client = 1;
    _interest->SubscribeClientToArea(client, areaId);
    
    auto areas = _interest->GetClientSubscribedAreas(client);
    EXPECT_EQ(areas.size(), 1);
    EXPECT_EQ(areas[0], areaId);
    
    _interest->UnsubscribeClientFromArea(client, areaId);
    areas = _interest->GetClientSubscribedAreas(client);
    EXPECT_EQ(areas.size(), 0);
}

TEST_F(InterestTest, VisibleEntities) {
    Vector3 center(0.0f, 0.0f, 0.0f);
    AreaId areaId = _interest->CreateArea(center, 100.0f);
    
    ClientId client = 1;
    _interest->SubscribeClientToArea(client, areaId);
    
    EntityId entity1 = 1;
    EntityId entity2 = 2;
    EntityId entity3 = 3;
    
    _interest->UpdateEntityPosition(client, Vector3(0.0f, 0.0f, 0.0f));
    _interest->UpdateEntityPosition(entity1, Vector3(10.0f, 0.0f, 0.0f));   // Close
    _interest->UpdateEntityPosition(entity2, Vector3(50.0f, 0.0f, 0.0f));   // Medium
    _interest->UpdateEntityPosition(entity3, Vector3(200.0f, 0.0f, 0.0f));  // Far (culled)
    
    _interest->Update(0.1f);
    
    auto visible = _interest->GetVisibleEntities(client);
    
    EXPECT_EQ(visible.size(), 2);
    EXPECT_TRUE(std::find(visible.begin(), visible.end(), entity1) != visible.end());
    EXPECT_TRUE(std::find(visible.begin(), visible.end(), entity2) != visible.end());
    EXPECT_TRUE(std::find(visible.begin(), visible.end(), entity3) == visible.end());
}

TEST_F(InterestTest, MultipleAreas) {
    AreaId area1 = _interest->CreateArea(Vector3(0.0f, 0.0f, 0.0f), 50.0f);
    AreaId area2 = _interest->CreateArea(Vector3(100.0f, 0.0f, 0.0f), 50.0f);
    
    ClientId client = 1;
    _interest->SubscribeClientToArea(client, area1);
    _interest->SubscribeClientToArea(client, area2);
    
    _interest->UpdateEntityPosition(1, Vector3(0.0f, 0.0f, 0.0f));
    _interest->UpdateEntityPosition(2, Vector3(100.0f, 0.0f, 0.0f));
    
    _interest->Update(0.1f);
    
    auto visible = _interest->GetVisibleEntities(client);
    EXPECT_EQ(visible.size(), 2);
}

TEST_F(InterestTest, EntityMovement) {
    AreaId area1 = _interest->CreateArea(Vector3(0.0f, 0.0f, 0.0f), 50.0f);
    AreaId area2 = _interest->CreateArea(Vector3(100.0f, 0.0f, 0.0f), 50.0f);
    
    EntityId entity = 1;
    _interest->UpdateEntityPosition(entity, Vector3(0.0f, 0.0f, 0.0f));
    _interest->Update(0.1f);
    
    EXPECT_EQ(_interest->GetEntityArea(entity), area1);
    
    _interest->UpdateEntityPosition(entity, Vector3(100.0f, 0.0f, 0.0f));
    _interest->Update(0.1f);
    
    EXPECT_EQ(_interest->GetEntityArea(entity), area2);
}

TEST_F(InterestTest, DestroyArea) {
    AreaId areaId = _interest->CreateArea(Vector3(0.0f, 0.0f, 0.0f), 50.0f);
    ClientId client = 1;
    _interest->SubscribeClientToArea(client, areaId);
    
    _interest->DestroyArea(areaId);
    
    auto areas = _interest->GetClientSubscribedAreas(client);
    EXPECT_EQ(areas.size(), 0);
    EXPECT_EQ(_interest->GetEntitiesInArea(areaId).size(), 0);
}

TEST_F(InterestTest, ReplicationIntegration) {
    auto replication = std::make_unique<SagaEngine::Replication::ReplicationManager>();
    replication->Initialize(100);
    replication->SetInterestManager(_interest.get());
    
    AreaId areaId = _interest->CreateArea(Vector3(0.0f, 0.0f, 0.0f), 100.0f);
    ClientId client = 1;
    
    replication->AddClient(client);
    _interest->SubscribeClientToArea(client, areaId);
    
    EntityId entity1 = 1;
    EntityId entity2 = 2;
    
    _interest->UpdateEntityPosition(client, Vector3(0.0f, 0.0f, 0.0f));
    _interest->UpdateEntityPosition(entity1, Vector3(10.0f, 0.0f, 0.0f));
    _interest->UpdateEntityPosition(entity2, Vector3(200.0f, 0.0f, 0.0f));  // Far
    
    _interest->Update(0.1f);
    
    replication->RegisterEntityForReplication(entity1);
    replication->RegisterEntityForReplication(entity2);
    
    replication->MarkComponentDirty(entity1, 0);
    replication->MarkComponentDirty(entity2, 0);
    replication->GatherDirtyEntities(0.0f, true);
    
    int entitiesReceived = 0;
    replication->SendUpdates(client, [&](const uint8_t*, size_t size) {
        if (size > 0) entitiesReceived++;
    });
    
    EXPECT_EQ(entitiesReceived, 1);
    
    replication->Shutdown();
}

TEST(ReplicationGrid, BothPeersAgreeAtHalfOpenBoundaries)
{
    namespace Client = SagaEngine::Client::Replication;
    for (float width : {7.f, 13.f, 41.f, 64.f, 100.f})
    {
        Client::InterestManager client;
        client.Configure({width});
        VisibilityGraphConfig config;
        config.cellSize = width;
        VisibilityGraph server(config);
        for (int i : {-7,-1,0,1,7})
        {
            const float edge = i * width;
            for (float x : {std::nextafter(edge,-INFINITY), edge, std::nextafter(edge,INFINITY)})
            {
                const auto a = client.WorldToCell({x,0,x});
                const auto b = server.CellFromPosition({x,0,x});
                const int expected = i - (x < edge);
                EXPECT_EQ(a.x,expected);
                EXPECT_EQ(a.y,expected);
                EXPECT_EQ(b.x,expected);
                EXPECT_EQ(b.z,expected);
            }
        }
    }
}
