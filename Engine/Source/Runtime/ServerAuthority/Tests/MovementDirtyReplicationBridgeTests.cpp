// SPDX-License-Identifier: MPL-2.0
/// @file MovementDirtyReplicationBridgeTests.cpp
/// @brief Deterministic tests for authoritative movement dirty replication intent.

#include "SagaEngine/Replication/MovementDirtyReplicationBridge.h"
#include "SagaEngine/ServerAuthority/ZoneServer.h"

#include "SagaEngine/Input/Commands/InputCommandSerializer.h"

#include "SagaEngine/Client/Replication/DeltaSnapshotWire.h"
#include "SagaEngine/Client/Replication/EcsSnapshotApply.h"
#include "SagaEngine/Client/Replication/PacketDemux.h"
#include "SagaEngine/ECS/Components/TransformComponent.h"
#include "SagaEngine/ECS/StandardComponents.h"
#include "SagaEngine/Simulation/WorldState.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <cstring>
#include <vector>

namespace
{

using SagaEngine::Input::FixedFromFloat;
using SagaEngine::Input::InputCommand;
using SagaEngine::Input::InputCommandSerializer;
using SagaEngine::Input::MakeInputCommand;
using SagaEngine::Networking::ClientId;
using SagaEngine::Networking::PacketType;
using SagaEngine::Replication::MovementDirtyReplicationBridge;
using SagaEngine::Replication::MovementDirtyReplicationIntent;
using SagaEngine::ServerAuthority::Simulation::ActorOwnershipResult;
using SagaEngine::ServerAuthority::Simulation::AuthoritativeMovementCommandIntakeDecision;
using SagaEngine::ServerAuthority::Simulation::AuthoritativeMovementDecision;
using SagaEngine::ServerAuthority::Simulation::AuthoritativeMovementTickReport;
using SagaEngine::ServerAuthority::Simulation::EntityId;
using SagaEngine::ServerAuthority::Simulation::Vector3;
using SagaEngine::Networking::ServerPacketNormalizationStatus;
using SagaEngine::ServerAuthority::ZoneServer;
using SagaEngine::ServerAuthority::ZoneServerConfig;

constexpr ClientId kClient = 41;
constexpr EntityId kEntity = 8101;

std::vector<std::uint8_t> MakeFrame(PacketType packetType,
                                    const std::vector<std::uint8_t>& payload)
{
    std::vector<std::uint8_t> frame(
        SagaEngine::Networking::kServerPacketFrameHeaderSize + payload.size());

    const std::uint16_t magic =
        SagaEngine::Networking::kServerPacketFrameMagic;
    const std::uint32_t bodyLength =
        static_cast<std::uint32_t>(payload.size());

    std::memcpy(frame.data(), &magic, sizeof(magic));
    frame[2] = static_cast<std::uint8_t>(packetType);
    frame[3] = 0;
    std::memcpy(frame.data() + 4, &bodyLength, sizeof(bodyLength));
    if (!payload.empty())
    {
        std::memcpy(
            frame.data() + SagaEngine::Networking::kServerPacketFrameHeaderSize,
            payload.data(),
            payload.size());
    }

    return frame;
}

ZoneServerConfig TestConfig()
{
    ZoneServerConfig config;
    config.requireInputBinding = false; // Exercise legacy framing.
    config.bindAddress = "127.0.0.1";
    config.port = 0;
    config.zoneId = 13;
    config.zoneName = "movement-dirty-replication-test";
    config.enableDetailedPacketLog = false;
    return config;
}

InputCommand NetworkCommand(std::uint32_t sequence,
                            float moveX,
                            float moveY,
                            std::uint32_t simulationTick = 1)
{
    auto command = MakeInputCommand(sequence, simulationTick, 1234);
    command.moveX = FixedFromFloat(moveX);
    command.moveY = FixedFromFloat(moveY);
    return command;
}

std::vector<std::uint8_t> SerializeCommand(const InputCommand& command)
{
    const auto bytes = InputCommandSerializer::Serialize(command);
    return std::vector<std::uint8_t>(bytes.begin(), bytes.end());
}

void QueueInputFrame(ZoneServer& server, ClientId clientId, const InputCommand& command)
{
    const auto payload = SerializeCommand(command);
    const auto frame = MakeFrame(PacketType::InputCommand, payload);

    ASSERT_EQ(server.ProcessRawInboundPacketForTesting(
                  clientId,
                  frame.data(),
                  frame.size()),
              ServerPacketNormalizationStatus::Success);
}

} // namespace

TEST(MovementDirtyReplicationBridgeTests, BridgeDeduplicatesPendingEntityAndKeepsLatestTick)
{
    MovementDirtyReplicationBridge bridge;

    AuthoritativeMovementTickReport first;
    first.dirtyEntityIds = {kEntity, kEntity};
    bridge.RecordMovementTick(first, 10);

    AuthoritativeMovementTickReport second;
    second.dirtyEntityIds = {kEntity};
    bridge.RecordMovementTick(second, 12);

    EXPECT_EQ(bridge.PendingCount(), 1u);

    const std::vector<MovementDirtyReplicationIntent> intents =
        bridge.ConsumeDirtyMovementIntents();
    ASSERT_EQ(intents.size(), 1u);
    EXPECT_EQ(intents[0].entityId, kEntity);
    EXPECT_EQ(intents[0].serverTick, 12u);
    EXPECT_EQ(bridge.PendingCount(), 0u);
}

TEST(MovementDirtyReplicationBridgeTests, AcceptedRegisteredMovementProducesIntentAfterTick)
{
    ZoneServer server(TestConfig());
    ASSERT_EQ(server.RegisterControlledActor(
                  kClient,
                  kEntity,
                  Vector3{0.0f, 0.0f, 0.0f}),
              ActorOwnershipResult::Registered);

    QueueInputFrame(server, kClient, NetworkCommand(1, 0.0f, 1.0f));
    EXPECT_EQ(server.GetPendingMovementDirtyReplicationIntentCountForTesting(), 0u);

    const auto report = server.TickMovementForTesting(20, 1.0);
    ASSERT_EQ(report.results.size(), 1u);
    EXPECT_EQ(report.results[0].decision, AuthoritativeMovementDecision::Accepted);
    EXPECT_TRUE(report.results[0].dirty);
    EXPECT_EQ(server.GetPendingMovementDirtyReplicationIntentCountForTesting(), 1u);

    const std::vector<MovementDirtyReplicationIntent> intents =
        server.ConsumeMovementDirtyReplicationIntentsForTesting();
    ASSERT_EQ(intents.size(), 1u);
    EXPECT_EQ(intents[0].entityId, kEntity);
    EXPECT_EQ(intents[0].serverTick, 20u);
    EXPECT_EQ(server.GetPendingMovementDirtyReplicationIntentCountForTesting(), 0u);
}

TEST(MovementDirtyReplicationBridgeTests, UnknownClientRejectsWithoutDirtyIntent)
{
    ZoneServer server(TestConfig());

    QueueInputFrame(server, kClient, NetworkCommand(7, 1.0f, 0.0f));

    const auto intake = server.GetLastMovementIntakeResultForTesting();
    ASSERT_TRUE(intake.has_value());
    EXPECT_EQ(intake->decision, AuthoritativeMovementCommandIntakeDecision::Forwarded);
    ASSERT_TRUE(intake->movementResult.has_value());
    EXPECT_EQ(intake->movementResult->decision,
              AuthoritativeMovementDecision::RejectUnknownClient);

    EXPECT_TRUE(server.TickMovementForTesting(21, 1.0).results.empty());
    EXPECT_EQ(server.GetPendingMovementDirtyReplicationIntentCountForTesting(), 0u);
    EXPECT_TRUE(server.ConsumeMovementDirtyReplicationIntentsForTesting().empty());
}

TEST(MovementDirtyReplicationBridgeTests, MalformedFrameRejectsBeforeDirtyIntent)
{
    ZoneServer server(TestConfig());

    auto frame = MakeFrame(PacketType::InputCommand, {0x01});
    frame[0] ^= 0xFF;

    EXPECT_EQ(server.ProcessRawInboundPacketForTesting(
                  kClient,
                  frame.data(),
                  frame.size()),
              ServerPacketNormalizationStatus::BadMagic);

    EXPECT_FALSE(server.GetLastMovementIntakeResultForTesting().has_value());
    EXPECT_EQ(server.GetPendingMovementDirtyReplicationIntentCountForTesting(), 0u);
    EXPECT_TRUE(server.ConsumeMovementDirtyReplicationIntentsForTesting().empty());
}

TEST(MovementDirtyReplicationBridgeTests, NonInputFrameNormalizesWithoutDirtyIntent)
{
    ZoneServer server(TestConfig());
    ASSERT_EQ(server.RegisterControlledActor(
                  kClient,
                  kEntity,
                  Vector3{0.0f, 0.0f, 0.0f}),
              ActorOwnershipResult::Registered);

    const auto frame = MakeFrame(PacketType::KeepAlive, {0x01, 0x02});
    EXPECT_EQ(server.ProcessRawInboundPacketForTesting(
                  kClient,
                  frame.data(),
                  frame.size()),
              ServerPacketNormalizationStatus::Success);

    EXPECT_FALSE(server.GetLastMovementIntakeResultForTesting().has_value());
    EXPECT_TRUE(server.TickMovementForTesting(22, 1.0).results.empty());
    EXPECT_EQ(server.GetPendingMovementDirtyReplicationIntentCountForTesting(), 0u);
}

TEST(MovementDirtyReplicationBridgeTests, NonMutatingAcceptedInputDoesNotProduceDirtyIntent)
{
    ZoneServer server(TestConfig());
    ASSERT_EQ(server.RegisterControlledActor(
                  kClient,
                  kEntity,
                  Vector3{0.0f, 0.0f, 0.0f}),
              ActorOwnershipResult::Registered);

    QueueInputFrame(server, kClient, NetworkCommand(9, 0.0f, 0.0f));

    const auto report = server.TickMovementForTesting(23, 1.0);
    ASSERT_EQ(report.results.size(), 1u);
    EXPECT_EQ(report.results[0].decision, AuthoritativeMovementDecision::Accepted);
    EXPECT_FALSE(report.results[0].dirty);
    EXPECT_EQ(server.GetPendingMovementDirtyReplicationIntentCountForTesting(), 0u);
}

TEST(MovementDirtyReplicationBridgeTests, MovementCannotChangeAReplacementWithTheSameId)
{
    using namespace SagaEngine;
    ECS::EnsureStandardComponentsRegistered();
    auto config = TestConfig();
    config.tickRateHz = 16;
    ZoneServer server(config);
    ASSERT_TRUE(server.Initialize());
    auto& world = *server.GetWorldState();
    const auto old = world.CreateEntity();
    world.AddComponent<ECS::TransformComponent>(old);
    ASSERT_EQ(server.RegisterControlledActor(kClient, old.id, {}), ActorOwnershipResult::Registered);
    QueueInputFrame(server, kClient, NetworkCommand(1, 1, 0));
    ASSERT_TRUE(world.DestroyEntity(old));
    const auto replacement = world.CreateEntity();
    ASSERT_EQ(old.id, replacement.id);
    world.AddComponent<ECS::TransformComponent>(replacement).transform.position.x = 85;
    server.ForceTick(1.0 / config.tickRateHz);
    EXPECT_FLOAT_EQ(world.GetComponent<ECS::TransformComponent>(replacement)->transform.position.x, 85);
}

TEST(MovementDirtyReplicationBridgeTests, ObserverAppliesOnlyVisibleAuthoritativeMovement)
{
    using namespace SagaEngine;
    using namespace SagaEngine::Client::Replication;
    ZoneServerConfig config = TestConfig();
    config.tickRateHz = 16;
    config.replicationRateHz = 8;
    ZoneServer server(config);
    ASSERT_TRUE(server.Initialize());
    auto* replication = server.GetReplicationManager();
    constexpr ClientId observer = 52;
    constexpr ClientId distant = 63;
    for (auto id : {kClient, observer, distant})
        replication->AddClient(id);

    auto& registry = ECS::ComponentRegistry::Instance();
    if (!registry.IsRegistered<ECS::TransformComponent>())
        registry.Register<ECS::TransformComponent>(ECS::TransformComponent::kTypeId, "TransformComponent");

    Simulation::WorldState clientWorld;
    auto actor = clientWorld.CreateEntity();
    auto* serverWorld = server.GetWorldState();
    ASSERT_EQ(serverWorld->CreateEntity().id, actor.id);
    serverWorld->AddComponent<ECS::TransformComponent>(actor.id, {});
    auto& initial = clientWorld.AddComponent<ECS::TransformComponent>(actor.id, {});
    initial.transform.scale.x = 3.5f;
    ASSERT_EQ(server.RegisterControlledActor(kClient, actor.id, {}), ActorOwnershipResult::Registered);
    ASSERT_EQ(server.RegisterControlledActor(observer, 110, {}), ActorOwnershipResult::Registered);
    ASSERT_EQ(server.RegisterControlledActor(distant, 120, {2000, 0, 0}), ActorOwnershipResult::Registered);

    AuthorityTable authority;
    authority.Register(ECS::TransformComponent::kTypeId, ReplicationAuthority::ServerOwned);
    SnapshotApplyPipeline pipeline;
    ASSERT_TRUE(pipeline.Configure(&clientWorld, MakeFullSnapshotApplyFn(authority),
                                   MakeDeltaSnapshotApplyFn(authority)));
    auto demux = std::make_unique<PacketDemux>();
    demux->Configure();
    ApplyOutcome outcome = ApplyOutcome::InternalError;
    demux->SetCallbacks({}, [&](DecodedDeltaSnapshot&& delta) {
        outcome = pipeline.SubmitDelta(std::move(delta));
    }, [&](const char* reason) { ADD_FAILURE() << reason; });

    auto takePacket = [&](ClientId id) {
        std::vector<uint8_t> bytes;
        replication->SendZoneUpdates(id, [&](const uint8_t* data, size_t size) {
            bytes.assign(data, data + size);
            return true;
        });
        return bytes;
    };
    auto receive = [&](const std::vector<uint8_t>& bytes, uint64_t tick) {
        Networking::Packet packet;
        ASSERT_TRUE(Networking::Packet::Deserialize(bytes.data(), bytes.size(), packet));
        ASSERT_EQ(packet.GetType(), PacketType::DeltaSnapshot);
        ASSERT_TRUE(demux->Enqueue(static_cast<uint16_t>(packet.GetType()), packet.GetSequence(),
                                  bytes.data() + Networking::PACKET_HEADER_SIZE, packet.GetPayloadSize(), tick));
        demux->ProcessQueue(tick);
    };
    auto move = [&](uint32_t tick, float x) {
        QueueInputFrame(server, kClient, NetworkCommand(tick, x, 0, tick));
        server.ForceTick(1.0 / config.tickRateHz);
    };
    move(1, 1);
    move(2, 1);
    bool attempted = false;
    EXPECT_FALSE(replication->SendZoneUpdates(observer, [&](const uint8_t*, size_t) {
        attempted = true;
        return false;
    }));
    ASSERT_TRUE(attempted);
    auto first = takePacket(observer);
    ASSERT_FALSE(first.empty());
    ASSERT_TRUE(takePacket(distant).empty());
    receive(first, 2);
    ASSERT_EQ(outcome, ApplyOutcome::Ok);
    auto authorityPosition = server.GetControlledActorPositionForTesting(actor.id);
    ASSERT_TRUE(authorityPosition);
    ASSERT_GT(authorityPosition->x, 0);
    EXPECT_FLOAT_EQ(serverWorld->GetComponent<ECS::TransformComponent>(actor.id)->transform.position.x,
                    authorityPosition->x);
    auto* transform = clientWorld.GetComponent<ECS::TransformComponent>(actor.id);
    ASSERT_NE(transform, nullptr);
    EXPECT_FLOAT_EQ(transform->transform.position.x, authorityPosition->x);
    EXPECT_FLOAT_EQ(transform->transform.scale.x, 3.5f);

    move(3, -1);
    move(4, -1);
    auto second = takePacket(observer);
    ASSERT_FALSE(second.empty());
    receive(second, 4);
    ASSERT_EQ(outcome, ApplyOutcome::Ok);
    const float latest = server.GetControlledActorPositionForTesting(actor.id)->x;
    EXPECT_FLOAT_EQ(transform->transform.position.x, latest);
    receive(first, 5);
    EXPECT_EQ(outcome, ApplyOutcome::DroppedOld);
    EXPECT_FLOAT_EQ(transform->transform.position.x, latest);

    QueueInputFrame(server, 9999, NetworkCommand(5, 1, 0, 5));
    move(5, 0);
    move(6, 0);
    EXPECT_TRUE(takePacket(observer).empty());
}


TEST(MovementDirtyReplicationBridgeTests, PacketBudgetDefersVisibleMovementIndependentlyPerClient)
{
    using namespace SagaEngine;
    using namespace SagaEngine::Client::Replication;
    auto config = TestConfig();
    config.tickRateHz = config.replicationRateHz = 16;
    ZoneServer server(config);
    ASSERT_TRUE(server.Initialize());
    auto* replication = server.GetReplicationManager();
    constexpr ClientId first = 71, second = 72;
    for (ClientId observer : {first, second})
    {
        replication->AddClient(observer);
        ASSERT_EQ(server.RegisterControlledActor(observer, static_cast<EntityId>(observer), {}),
                  ActorOwnershipResult::Registered);
    }
    constexpr unsigned count = 30;
    for (unsigned i = 0; i < count; ++i)
    {
        ASSERT_EQ(server.RegisterControlledActor(1000 + i, 2000 + i, {}), ActorOwnershipResult::Registered);
        QueueInputFrame(server, 1000 + i, NetworkCommand(1, 1, 0));
    }

    std::unordered_set<EntityId> received[2];
    uint64_t baseline[2]{};
    for (uint64_t tick = 1; tick <= 4; ++tick)
    {
        server.ForceTick(1.0 / config.tickRateHz);
        for (unsigned i = 0; i < 2; ++i)
        {
            if (tick == 1 && i == 1) continue; // One client drains a tick later.
            ClientId client = i == 0 ? first : second;
            std::vector<uint8_t> packet;
            replication->SendZoneUpdates(client, [&](const uint8_t* data, size_t size) {
                packet.assign(data, data + size);
                return true;
            });
            if (!packet.empty()) {
                auto size = packet.size();
                auto data = packet.data();
                EXPECT_LE(size, 1200u);
                Networking::Packet envelope;
                ASSERT_TRUE(Networking::Packet::Deserialize(data, size, envelope));
                ASSERT_EQ(envelope.GetType(), PacketType::DeltaSnapshot);
                auto delta = DecodeDeltaWire(data + Networking::PACKET_HEADER_SIZE, envelope.GetPayloadSize());
                ASSERT_TRUE(delta.success) << delta.error;
                EXPECT_EQ(delta.decoded.baselineTick, baseline[i]);
                EXPECT_EQ(delta.decoded.serverTick, tick);
                baseline[i] = tick;
                for (const auto& record : delta.decoded.entities)
                {
                    EXPECT_GE(record.entityId, 2000u);
                    EXPECT_LT(record.entityId, 2000u + count);
                    EXPECT_TRUE(received[i].insert(record.entityId).second);
                }
            }
        }
        if (tick == 1)
        {
            EXPECT_GT(received[0].size(), 0u);
            EXPECT_LT(received[0].size(), count);
        }
    }
    EXPECT_EQ(received[0].size(), count);
    EXPECT_EQ(received[1], received[0]);
}
