// SPDX-License-Identifier: MPL-2.0

#include "SagaEngine/World/EventStream.h"
#include "SagaEngine/World/WorldNode.h"
#include "SagaEngine/Client/Replication/DeltaSnapshotWire.h"
#include "SagaEngine/Client/Replication/WorldSnapshotWire.h"
#include "SagaEngine/Client/Replication/EcsSnapshotApply.h"
#include "SagaEngine/Replication/EcsSnapshotCodec.h"
#include "SagaEngine/ECS/Components/TransformComponent.h"
#include "SagaEngine/ECS/Components/EntityStateComponent.h"
#include "SagaEngine/ECS/Components/TintComponent.h"
#include "SagaEngine/ECS/Components/LightComponents.h"
#include "SagaEngine/ECS/StandardComponents.h"

#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <string>
#include <vector>

namespace SagaEngine::World {
namespace {

struct TemporaryPaths
{
    TemporaryPaths()
    {
        const auto unique = std::to_string(
            std::chrono::steady_clock::now().time_since_epoch().count());
        log = std::filesystem::temp_directory_path() / ("saga-events-" + unique + ".log");
        snapshot = std::filesystem::temp_directory_path() / ("saga-snapshot-" + unique + ".bin");
    }

    ~TemporaryPaths()
    {
        std::error_code error;
        std::filesystem::remove(log, error);
        std::filesystem::remove(snapshot, error);
    }

    std::filesystem::path log;
    std::filesystem::path snapshot;
};

TEST(EventStreamTests, UsesConfiguredPathsAndRoundTripsEventsAndSnapshot)
{
    TemporaryPaths paths;
    const auto logPath = paths.log.string();
    const auto snapshotPath = paths.snapshot.string();
    EventStreamConfig config;
    config.logPath = logPath.c_str();
    config.snapshotPath = snapshotPath.c_str();
    config.flushBytes = 1;
    config.fsyncOnFlush = false;

    {
        EventStream writer(config);
        ASSERT_TRUE(writer.Open());
        WorldEvent event;
        event.type = WorldEventType::EntitySpawned;
        event.entityId = 17;
        event.cellId.gen = 7;
        event.payload = {4, 5, 6};
        writer.Append(std::move(event));
        writer.Close();

        WorldSnapshot snapshot;
        snapshot.baseSequence = 1;
        snapshot.worldTick = 90;
        snapshot.timestampUs = 1234;
        snapshot.stateData = {9, 8, 7, 6};
        ASSERT_TRUE(writer.SaveSnapshot(snapshot));
    }

    EventStream reader(config);
    ASSERT_TRUE(reader.Open());
    ASSERT_TRUE(reader.LoadFromFile());
    ASSERT_EQ(reader.EventCount(), 1u);
    ASSERT_NE(reader.GetEvent(1), nullptr);
    EXPECT_EQ(reader.GetEvent(1)->entityId, 17u);
    EXPECT_EQ(reader.GetEvent(1)->cellId.gen, 7);
    EXPECT_EQ(reader.GetEventsAfter(0).size(), 1u);
    EXPECT_EQ(reader.GetEvent(1)->payload, (std::vector<uint8_t>{4, 5, 6}));

    const auto restored = reader.LoadLatestSnapshot();
    ASSERT_TRUE(restored.has_value());
    EXPECT_EQ(restored->baseSequence, 1u);
    EXPECT_EQ(restored->worldTick, 90u);
    EXPECT_EQ(restored->timestampUs, 1234u);
    EXPECT_EQ(restored->stateData, (std::vector<uint8_t>{9, 8, 7, 6}));
}

namespace Net = Client::Replication;

TEST(WorldNodeReplicationBoundaryTests, TwoClientsReceiveIndependentGenerationSafeUpdates)
{
    ECS::EnsureStandardComponentsRegistered();
    WorldNode node;
    ASSERT_TRUE(node.Init({}));
    auto& server = node.WorldStateRef();
    constexpr EntityId id = 0xAB000042u;
    ASSERT_TRUE(server.SpawnEntity({id, 513}));
    node.SpawnEntity(id, {0, 0});
    node.Relevance().SetEdge(1, {.target = id, .weight = 1.0f, .reason = RelevanceReason::Custom});
    server.AddComponent<ECS::TransformComponent>(id).transform.position.x = 17;
    server.AddComponent<ECS::EntityStateComponent>(id).visible = false;
    server.AddComponent<ECS::TintComponent>(id).rgba[0] = 0.5f;
    server.AddComponent<ECS::DirectionalLightComponent>(id).castsShadows = true;
    server.AddComponent<ECS::LocalLightComponent>(id).range = 24;
    const auto a = node.AddClientSession(1);
    const auto b = node.AddClientSession(1);
    ASSERT_TRUE(node.ReplicateToClient(a));
    ASSERT_TRUE(node.ReplicateToClient(b));
    const auto& first = *node.GetClientSession(a);
    const auto& second = *node.GetClientSession(b);
    EXPECT_FALSE(first.snapshotIsDelta);
    EXPECT_EQ(first.snapshotBytes, second.snapshotBytes);
    auto full = Net::DecodeSnapshotWire(first.snapshotBytes.data(), first.snapshotBytes.size());
    ASSERT_TRUE(full.success) << full.error;
    ASSERT_EQ(full.decoded.entities.size(), 1u);
    EXPECT_EQ(full.decoded.entities[0].entityId, id);
    EXPECT_EQ(full.decoded.entities[0].generation, 513);
    EXPECT_EQ(full.decoded.entities[0].components.size(), 5u);

    ECS::WorldState client;
    Net::AuthorityTable authority;
    for (auto type : {ECS::TransformComponent::kTypeId, ECS::EntityStateComponent::kTypeId,
                      ECS::TintComponent::kTypeId, ECS::DirectionalLightComponent::kTypeId,
                      ECS::LocalLightComponent::kTypeId})
        authority.Register(type, Net::ReplicationAuthority::ServerOwned);
    Net::SnapshotApplyPipeline pipeline;
    ASSERT_TRUE(pipeline.Configure(&client, Net::MakeFullSnapshotApplyFn(authority),
                                   Net::MakeDeltaSnapshotApplyFn(authority)));
    ASSERT_EQ(pipeline.SubmitFull({full.decoded.serverTick, 1, full.decoded.payload,
                                   full.decoded.payloadCRC32}), Net::ApplyOutcome::Ok);
    const auto original = client.Resolve(id);
    ASSERT_EQ(original.version, 513);
    EXPECT_FLOAT_EQ(client.GetComponent<ECS::TransformComponent>(original)->transform.position.x, 17);
    EXPECT_FALSE(client.GetComponent<ECS::EntityStateComponent>(original)->visible);
    EXPECT_FLOAT_EQ(client.GetComponent<ECS::TintComponent>(original)->rgba[0], 0.5f);
    EXPECT_TRUE(client.GetComponent<ECS::DirectionalLightComponent>(original)->castsShadows);
    EXPECT_FLOAT_EQ(client.GetComponent<ECS::LocalLightComponent>(original)->range, 24);
    EXPECT_FALSE(node.ReplicateToClient(a));

    server.GetComponent<ECS::TransformComponent>(id)->transform.position.x = 25;
    ASSERT_TRUE(node.ReplicateToClient(a));
    ASSERT_TRUE(first.snapshotIsDelta);
    EXPECT_FALSE(node.ReplicateToClient(a));
    ASSERT_TRUE(node.ReplicateToClient(b));
    EXPECT_EQ(first.snapshotBytes, second.snapshotBytes);
    const auto change = Net::DecodeDeltaWire(first.snapshotBytes.data(), first.snapshotBytes.size());
    ASSERT_TRUE(change.success) << change.error;
    ASSERT_EQ(change.decoded.entities.size(), 1u);
    EXPECT_EQ(change.decoded.entities[0].components.size(), 1u);
    EXPECT_EQ(change.decoded.entities[0].generation, 513);
    EXPECT_EQ(change.decoded.baselineTick, full.decoded.serverTick);
    Net::DecodedDeltaSnapshot update{change.decoded.baselineTick, change.decoded.serverTick, 1,
                                     change.decoded.payload};
    ASSERT_EQ(pipeline.SubmitDelta(Net::DecodedDeltaSnapshot(update)), Net::ApplyOutcome::Ok);
    EXPECT_FLOAT_EQ(client.GetComponent<ECS::TransformComponent>(original)->transform.position.x, 25);

    const auto apply = Net::MakeDeltaSnapshotApplyFn(authority);
    const auto applyLatest = [&]() {
        const auto packet = Net::DecodeDeltaWire(first.snapshotBytes.data(), first.snapshotBytes.size());
        return packet.success && apply(client, {packet.decoded.baselineTick, packet.decoded.serverTick,
                                               packet.decoded.entityCount, packet.decoded.payload});
    };
    server.RemoveComponent<ECS::TintComponent>(id);
    ASSERT_TRUE(node.ReplicateToClient(a));
    ASSERT_TRUE(applyLatest());
    EXPECT_FALSE(client.HasComponent<ECS::TintComponent>(original));
    EXPECT_TRUE(client.IsValid(original));

    server.DestroyEntity(id);
    ASSERT_TRUE(server.SpawnEntity({id, 514}));
    server.AddComponent<ECS::TransformComponent>(id).transform.position.x = 99;
    ASSERT_TRUE(node.ReplicateToClient(a));
    ASSERT_TRUE(applyLatest());
    EXPECT_FALSE(client.IsValid(original));
    EXPECT_EQ(client.Resolve(id).version, 514);
    EXPECT_FALSE(apply(client, update));
    EXPECT_FALSE(Net::MakeFullSnapshotApplyFn(authority)(client, {1, 1, full.decoded.payload}));
    EXPECT_FLOAT_EQ(client.GetComponent<ECS::TransformComponent>(id)->transform.position.x, 99);

    node.DespawnEntity(id);
    ASSERT_TRUE(node.ReplicateToClient(a));
    ASSERT_TRUE(applyLatest());
    EXPECT_FALSE(client.IsAlive(id));
    EXPECT_FALSE(node.ReplicateToClient(a));
    node.Shutdown();
}

TEST(WorldNodeReplicationBoundaryTests, TruncatedImageCannotPartlyUpdateTheWorld)
{
    ECS::EnsureStandardComponentsRegistered();
    ECS::WorldState server;
    ECS::WorldState client;
    Net::AuthorityTable authority;
    authority.Register(ECS::TintComponent::kTypeId, Net::ReplicationAuthority::ServerOwned);
    Replication::DeltaSnapshotBuilder builder;
    builder.BeginSnapshot(1, 2, 2, 1);
    for (const auto id : {2u, 3u})
    {
        ASSERT_TRUE(server.SpawnEntity({id, 500}));
        server.AddComponent<ECS::TintComponent>(id);
        Replication::EntityDelta image;
        ASSERT_TRUE(Replication::CaptureEntity(server, server.Resolve(id), image));
        builder.AddEntity(image);
    }
    auto packets = builder.Finalize();
    ASSERT_EQ(packets.size(), 1u);
    auto& bytes = packets[0];
    Replication::DeltaSnapshotDecoder decoder;
    ASSERT_TRUE(decoder.Decode(bytes.data(), bytes.size()));
    ASSERT_EQ(decoder.GetDeltas().size(), 2u);
    EXPECT_EQ(decoder.GetDeltas()[0].generation, 500);
    auto result = Net::DecodeDeltaWire(bytes.data(), bytes.size());
    ASSERT_TRUE(result.success);
    const auto old = client.CreateEntity();
    result.decoded.payload.pop_back();
    EXPECT_FALSE(Net::MakeDeltaSnapshotApplyFn(authority)(client, {1, 2, 2, result.decoded.payload}));
    EXPECT_TRUE(client.IsValid(old));
    EXPECT_FALSE(client.IsAlive(2));
    bytes.resize(Replication::DeltaSnapshotBuilder::kHeaderWireSize + 7);
    EXPECT_FALSE(Net::DecodeDeltaWire(bytes.data(), bytes.size()).success);
}

TEST(WorldNodeReplicationBoundaryTests, LargeChangesPublishOneCompleteTickWithoutDroppingEntities)
{
    ECS::EnsureStandardComponentsRegistered();
    WorldNode node;
    ASSERT_TRUE(node.Init({}));
    auto& server = node.WorldStateRef();
    for (EntityId id = 2; id < 72; ++id)
    {
        ASSERT_TRUE(server.EnsureEntity(id));
        server.AddComponent<ECS::TransformComponent>(id);
        node.SpawnEntity(id, {0, 0});
        node.Relevance().SetEdge(1, {.target = id, .weight = 1.0f, .reason = RelevanceReason::Custom});
    }
    const auto session = node.AddClientSession(1);
    ASSERT_TRUE(node.ReplicateToClient(session));
    for (EntityId id = 2; id < 72; ++id)
        server.GetComponent<ECS::TransformComponent>(id)->transform.position.x = static_cast<float>(id);
    ASSERT_TRUE(node.ReplicateToClient(session));
    const auto& packet = *node.GetClientSession(session);
    EXPECT_FALSE(packet.snapshotIsDelta);
    const auto full = Net::DecodeSnapshotWire(packet.snapshotBytes.data(), packet.snapshotBytes.size());
    ASSERT_TRUE(full.success) << full.error;
    ASSERT_EQ(full.decoded.entities.size(), 70u);
    EXPECT_EQ(full.decoded.entities.front().entityId, 2u);
    EXPECT_EQ(full.decoded.entities.back().entityId, 71u);
    EXPECT_FALSE(node.ReplicateToClient(session));
    node.Shutdown();
}

TEST(WorldNodeReplicationBoundaryTests, SuppressesSnapshotsWithoutRealComponentData)
{
    WorldNode node;
    ASSERT_TRUE(node.Init(WorldNodeConfig{}));
    const SimCellId cell{0, 0};
    node.SpawnEntity(1, cell);
    node.SpawnEntity(2, cell);
    node.MarkEntityDirty(2, ComponentMask{1});
    node.Relevance().SetEdge(1, RelevanceEdge{
        .target = 2,
        .weight = 1.0f,
        .reason = RelevanceReason::Custom,
    });
    const auto sessionId = node.AddClientSession(1);

    EXPECT_FALSE(node.ReplicateToClient(sessionId));
    ASSERT_NE(node.GetClientSession(sessionId), nullptr);
    EXPECT_TRUE(node.GetClientSession(sessionId)->needsFullSnapshot);
    EXPECT_EQ(node.Stats().snapshotsSent, 0u);

    node.Shutdown();
}

} // namespace
} // namespace SagaEngine::World
