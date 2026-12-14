// SPDX-License-Identifier: MPL-2.0
/// @file GameplayAuthorityTests.cpp
/// @brief Authoritative interaction, lifetime and late-join integration tests.

#include "SagaEngine/ServerAuthority/ZoneServer.h"
#include "SagaEngine/Client/Gameplay/GameplayCommandClient.h"
#include "SagaEngine/Client/Replication/EcsSnapshotApply.h"
#include "SagaEngine/Client/Replication/PacketDemux.h"
#include "SagaEngine/ECS/Components/EntityStateComponent.h"
#include "SagaEngine/ECS/Components/TransformComponent.h"
#include "SagaEngine/ECS/StandardComponents.h"

#include <gtest/gtest.h>

#include <cstring>

namespace {
using namespace SagaEngine;
using Kind = Gameplay::Commands::InteractKind;
using Owned = ServerAuthority::Simulation::ActorOwnershipResult;
using State = ECS::EntityStateComponent;
using Transform = ECS::TransformComponent;
using Server = ServerAuthority::ZoneServer;
namespace Net = Client::Replication;

class GameplayAuthorityTests : public testing::Test
{
protected:
    Server server{[] {
        ServerAuthority::ZoneServerConfig config;
        config.bindAddress = "127.0.0.1";
        config.port = 0;
        config.replicationRateHz = config.tickRateHz = 16;
        return config;
    }()};
    ECS::WorldState* world{};
    ECS::EntityHandle actor, door;
    uint64_t revision{};
    unsigned calls{};
    ECS::WorldState replica;
    Net::AuthorityTable table;
    Net::SnapshotApplyPipeline pipeline;
    std::unique_ptr<Net::PacketDemux> demux;

    ECS::EntityHandle Create(float x)
    {
        const auto entity = world->CreateEntity();
        world->AddComponent<Transform>(entity).transform.position.x = x;
        world->AddComponent<State>(entity);
        return entity;
    }

    void SetUp() override
    {
        ECS::EnsureStandardComponentsRegistered();
        ASSERT_TRUE(server.Initialize());
        world = server.GetWorldState();
        actor = Create(0);
        door = Create(2);
        server.GetReplicationManager()->AddClient(71);
        ASSERT_EQ(server.RegisterControlledActor(71, actor.id, {}), Owned::Registered);
        ASSERT_FALSE(server.BeginGameplaySession(71, door));
        revision = server.BeginGameplaySession(71, actor);
        ASSERT_NE(revision, 0u);
        BindDoor();
        table.Register(State::kTypeId, Net::ReplicationAuthority::ServerOwned);
        table.Register(Transform::kTypeId, Net::ReplicationAuthority::ServerOwned);
        ResetReceiver();
    }

    void ResetReceiver()
    {
        replica = ECS::WorldState{};
        ASSERT_TRUE(pipeline.Configure(&replica, Net::MakeFullSnapshotApplyFn(table), Net::MakeDeltaSnapshotApplyFn(table)));
        demux = std::make_unique<Net::PacketDemux>();
        demux->SetCallbacks([&](Net::DecodedWorldSnapshot&& full) {
            EXPECT_EQ(pipeline.SubmitFull(std::move(full)), Net::ApplyOutcome::Ok);
        }, [&](Net::DecodedDeltaSnapshot&& delta) {
            EXPECT_EQ(pipeline.SubmitDelta(std::move(delta)), Net::ApplyOutcome::Ok);
        }, [](const char* reason) { ADD_FAILURE() << reason; });
    }

    void BindDoor()
    {
        ECS::SystemAccess access;
        access.Writes<State>();
        ASSERT_TRUE(server.BindInteraction(door, Kind::UseObject, 3, access,
            [this](ECS::SystemCommandBuffer& buffer, ECS::EntityHandle source,
                   ECS::EntityHandle target, const Server::Interaction& cmd) {
                ++calls;
                EXPECT_EQ(source, actor);
                EXPECT_EQ(target, door);
                auto state = *buffer.Get<State>(target);
                state.visible = !state.visible;
                buffer.Set(target, state);
                return cmd.contextId == 0;
            }));
    }

    Server::Interaction Use(uint64_t sequence) const
    {
        Server::Interaction cmd;
        cmd.kind = Kind::UseObject;
        cmd.targetEntity = door.id;
        cmd.targetGeneration = door.version;
        cmd.sessionRevision = revision;
        cmd.sequence = sequence;
        return cmd;
    }

    void Send(const Server::Interaction& cmd, uint64_t client = 71)
    {
        Client::Gameplay::GameplayCommandClient sender([&](const auto&, const uint8_t* data, size_t size) {
            std::vector<uint8_t> frame(Networking::kServerPacketFrameHeaderSize + size);
            const auto magic = Networking::kServerPacketFrameMagic;
            const auto length = static_cast<uint32_t>(size);
            std::memcpy(frame.data(), &magic, sizeof(magic));
            frame[2] = static_cast<uint8_t>(Networking::PacketType::AuthorityRequest);
            std::memcpy(frame.data() + 4, &length, sizeof(length));
            std::memcpy(frame.data() + Networking::kServerPacketFrameHeaderSize, data, size);
            return server.ProcessRawInboundPacketForTesting(client, frame.data(), frame.size()) ==
                Networking::ServerPacketNormalizationStatus::Success;
        });
        ASSERT_TRUE(sender.SendInteract(cmd));
    }

    void Receive(const std::vector<uint8_t>& bytes, Networking::PacketType expected)
    {
        ASSERT_LE(bytes.size(), 1200u);
        Networking::Packet packet;
        ASSERT_TRUE(Networking::Packet::Deserialize(bytes.data(), bytes.size(), packet));
        ASSERT_EQ(packet.GetType(), expected);
        ASSERT_TRUE(demux->Enqueue(static_cast<uint16_t>(expected), packet.GetSequence(),
            bytes.data() + Networking::PACKET_HEADER_SIZE, packet.GetPayloadSize(), packet.GetSequence()));
        demux->ProcessQueue(packet.GetSequence());
    }

    void Tick() { server.ForceTick(1.0 / 16); }

    std::vector<uint8_t> Take(uint64_t client)
    {
        std::vector<uint8_t> bytes;
        server.GetReplicationManager()->SendZoneUpdates(client, [&](const uint8_t* data, size_t size) {
            bytes.assign(data, data + size);
            return true;
        });
        return bytes;
    }
};

TEST_F(GameplayAuthorityTests, OnlyTheAssignedSessionCanQueueAndEachRequestCommitsOnce)
{
    Send(Use(1), 72);
    auto old = Use(1);
    old.sessionRevision = 0;
    old.sequence = 0;
    Send(old);
    Tick();
    EXPECT_EQ(calls, 0u);
    Send(Use(1));
    Send(Use(1));
    EXPECT_EQ(calls, 0u);
    Tick();
    EXPECT_EQ(calls, 1u);
    EXPECT_FALSE(world->GetComponent<State>(door)->visible);
    auto refused = Use(2);
    refused.contextId = 4;
    Send(refused);
    Tick();
    EXPECT_EQ(calls, 2u);
    EXPECT_FALSE(world->GetComponent<State>(door)->visible);
}

TEST_F(GameplayAuthorityTests, RechecksDistanceActivityAndLifetimeAtCommit)
{
    Send(Use(1));
    const auto parent = Create(100);
    ASSERT_TRUE(world->SetParent(door, parent));
    Tick();
    ASSERT_TRUE(world->ClearParent(door));
    Send(Use(2));
    world->GetComponent<State>(actor)->active = false;
    Tick();
    world->GetComponent<State>(actor)->active = true;
    Send(Use(3));
    const auto previous = door;
    ASSERT_TRUE(world->DestroyEntity(door));
    door = Create(2);
    ASSERT_EQ(door.id, previous.id);
    BindDoor();
    Tick();
    EXPECT_EQ(calls, 0u);
    Send(Use(4));
    Tick();
    EXPECT_EQ(calls, 1u);
    Send(Use(5));
    ASSERT_TRUE(world->DestroyEntity(actor));
    actor = Create(0);
    Tick();
    EXPECT_EQ(calls, 1u);
    EXPECT_EQ(server.BeginGameplaySession(71, actor), 0u);
}

TEST_F(GameplayAuthorityTests, ReassignmentDropsPendingActionsAndOldSessionRevisions)
{
    Send(Use(1));
    ASSERT_EQ(server.UnregisterControlledActor(71), Owned::Unregistered);
    ASSERT_EQ(server.RegisterControlledActor(71, actor.id, {}), Owned::Registered);
    const auto next = server.BeginGameplaySession(71, actor);
    ASSERT_NE(next, revision);
    Send(Use(2));
    Tick();
    EXPECT_EQ(calls, 0u);
    revision = next;
    Send(Use(1));
    Tick();
    EXPECT_EQ(calls, 1u);
}

TEST_F(GameplayAuthorityTests, LostOwnershipDuringCallbackCancelsBufferedWrites)
{
    ECS::SystemAccess access;
    access.Writes<State>();
    ASSERT_TRUE(server.BindInteraction(door, Kind::UseObject, 3, access,
        [&](ECS::SystemCommandBuffer& buffer, ECS::EntityHandle, ECS::EntityHandle target, const auto&) {
            auto state = *buffer.Get<State>(target);
            state.visible = false;
            buffer.Set(target, state);
            ++calls;
            EXPECT_EQ(server.UnregisterControlledActor(71), Owned::Unregistered);
            return true;
        }));
    Send(Use(1));
    Tick();
    EXPECT_EQ(calls, 1u);
    EXPECT_TRUE(world->GetComponent<State>(door)->visible);
}

TEST_F(GameplayAuthorityTests, LateJoinContinuesAcrossPacketBudgetsWithoutLosingTheBaseline)
{
    for (unsigned i = 0; i < 50; ++i)
    {
        const auto extra = Create(1);
        server.GetReplicationManager()->RegisterEcsEntity(extra);
    }
    for (int tick = 1; tick <= 5; ++tick)
    {
        Tick();
        auto bytes = Take(71);
        if (bytes.empty()) break;
        Receive(bytes, tick == 1 ? Networking::PacketType::Snapshot : Networking::PacketType::DeltaSnapshot);
        if (tick == 1)
        {
            EXPECT_TRUE(replica.IsAlive(actor.id));
            EXPECT_LT(replica.EntityCount(), world->EntityCount());
        }
    }
    EXPECT_EQ(replica.EntityCount(), world->EntityCount());
}

TEST_F(GameplayAuthorityTests, LateJoinReceivesVisibleStateThenOnlyChangesOnSuccessfulEnqueue)
{
    Send(Use(1));
    Tick();
    ASSERT_FALSE(world->GetComponent<State>(door)->visible);
    const auto observer = Create(1);
    const auto distant = Create(5000);
    auto* replication = server.GetReplicationManager();
    replication->AddClient(72);
    ASSERT_EQ(server.RegisterControlledActor(72, observer.id, {1, 0, 0}), Owned::Registered);
    ASSERT_EQ(server.RegisterControlledActor(73, distant.id, {5000, 0, 0}), Owned::Registered);
    ASSERT_TRUE(server.BeginGameplaySession(72, observer));
    Tick();
    bool attempted = false;
    EXPECT_FALSE(replication->SendZoneUpdates(72, [&](const uint8_t*, size_t) {
        attempted = true;
        return false;
    }));
    ASSERT_TRUE(attempted);
    Receive(Take(72), Networking::PacketType::Snapshot);
    ASSERT_TRUE(replica.HasComponent<State>(door.id));
    EXPECT_FALSE(replica.GetComponent<State>(door.id)->visible);
    EXPECT_FALSE(replica.IsAlive(distant.id));
    Tick();
    EXPECT_TRUE(Take(72).empty());
    Send(Use(2));
    Tick();
    Receive(Take(72), Networking::PacketType::DeltaSnapshot);
    EXPECT_TRUE(replica.GetComponent<State>(door.id)->visible);
    world->GetComponent<Transform>(door)->transform.position.x = 5000;
    Tick();
    Receive(Take(72), Networking::PacketType::DeltaSnapshot);
    EXPECT_FALSE(replica.HasComponent<State>(door.id));
    world->GetComponent<Transform>(door)->transform.position.x = 2;
    Tick();
    Receive(Take(72), Networking::PacketType::DeltaSnapshot);
    EXPECT_TRUE(replica.HasComponent<State>(door.id));
    ASSERT_TRUE(world->DestroyEntity(door));
    Tick();
    Receive(Take(72), Networking::PacketType::DeltaSnapshot);
    EXPECT_FALSE(replica.IsAlive(door.id));
}

TEST_F(GameplayAuthorityTests, ConcurrentLateJoinersConvergeAfterBackpressureAndLiveChanges)
{
    constexpr unsigned clients = 32;
    auto* replication = server.GetReplicationManager();
    for (unsigned i = 0; i < clients; ++i)
    {
        const auto observer = Create(1);
        replication->AddClient(100 + i);
        ASSERT_EQ(server.RegisterControlledActor(100 + i, observer.id, {1, 0, 0}), Owned::Registered);
        ASSERT_NE(server.BeginGameplaySession(100 + i, observer), 0u);
    }
    for (unsigned i = 0; i < 222; ++i) replication->RegisterEcsEntity(Create(2));
    ASSERT_EQ(world->EntityCount(), 256u);

    using Frame = std::vector<uint8_t>;
    std::vector<std::vector<Frame>> streams(clients);
    for (unsigned tick = 0; tick < 48; ++tick)
    {
        if (tick == 3) Send(Use(1));
        Tick();
        bool sent = false;
        for (unsigned i = 0; i < clients; ++i)
        {
            if ((i + tick) % 5 == 0)
            {
                EXPECT_FALSE(replication->SendZoneUpdates(100 + i, [](const uint8_t*, size_t) { return false; }));
                continue;
            }
            auto frame = Take(100 + i);
            if (frame.empty()) continue;
            streams[i].push_back(std::move(frame));
            sent = true;
        }
        if (!sent && tick > 5) break;
    }

    ASSERT_EQ(calls, 1u);
    for (unsigned i = 0; i < clients; ++i)
    {
        SCOPED_TRACE(i);
        ResetReceiver();
        ASSERT_GT(streams[i].size(), 1u);
        for (std::size_t j = 0; j < streams[i].size(); ++j)
            Receive(streams[i][j], j ? Networking::PacketType::DeltaSnapshot : Networking::PacketType::Snapshot);
        ASSERT_EQ(replica.EntityCount(), world->EntityCount());
        ASSERT_TRUE(replica.HasComponent<State>(door.id));
        EXPECT_FALSE(replica.GetComponent<State>(door.id)->visible);
        EXPECT_EQ(replica.Hash(), world->Hash());
    }
}

} // namespace
