// SPDX-License-Identifier: MPL-2.0

#include "SagaEngine/World/EventStream.h"
#include "SagaEngine/Client/Replication/DeltaSnapshotWire.h"
#include "SagaEngine/Client/Replication/EcsSnapshotApply.h"
#include "SagaEngine/Replication/EcsSnapshotCodec.h"
#include "SagaEngine/ECS/Components/TintComponent.h"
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

TEST(EcsReplicationBoundaryTests, TruncatedImageCannotPartlyUpdateTheWorld)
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

} // namespace
} // namespace SagaEngine::World
