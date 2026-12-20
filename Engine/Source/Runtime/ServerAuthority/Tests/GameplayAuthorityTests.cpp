// SPDX-License-Identifier: MPL-2.0
/// @file GameplayAuthorityTests.cpp
/// @brief Authoritative interaction, lifetime and late-join integration tests.

#include "SagaEngine/ServerAuthority/ZoneServer.h"
#include "SagaEngine/Client/Gameplay/ZoneGameplaySession.h"
#include "SagaEngine/Client/Replication/EcsSnapshotApply.h"
#include "SagaEngine/Client/Replication/PacketDemux.h"
#include "SagaEngine/ECS/Components/EntityStateComponent.h"
#include "SagaEngine/ECS/Components/TransformComponent.h"
#include "SagaEngine/ECS/StandardComponents.h"

#include "ZoneTestSocket.h"

#include <gtest/gtest.h>

#include <array>
#include <chrono>
#include <cstring>
#include <thread>

namespace {
using namespace SagaEngine;
using Kind = Gameplay::Commands::InteractKind;
using Owned = ServerAuthority::Simulation::ActorOwnershipResult;
using State = ECS::EntityStateComponent;
using Transform = ECS::TransformComponent;
using Server = ServerAuthority::ZoneServer;
namespace Net = Client::Replication;

struct ZoneReplica
{
    ECS::WorldState replica;
    Net::AuthorityTable table;
    Net::SnapshotApplyPipeline pipeline;
    std::unique_ptr<Net::PacketDemux> demux;

    ZoneReplica()
    {
        table.Register(State::kTypeId, Net::ReplicationAuthority::ServerOwned);
        table.Register(Transform::kTypeId, Net::ReplicationAuthority::ServerOwned);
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
};

class GameplayAuthorityTests : public testing::Test, protected ZoneReplica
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
        ResetReceiver();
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

TEST_F(GameplayAuthorityTests, ParentActivityIsCheckedForActorAndTargetAtCommit)
{
    const auto parent = Create(0);
    ASSERT_TRUE(world->SetParent(door, parent));
    Send(Use(1));
    world->GetComponent<State>(parent)->active = false;
    Tick();
    EXPECT_EQ(calls, 0u);
    ASSERT_TRUE(world->ClearParent(door));
    ASSERT_TRUE(world->SetParent(actor, parent));
    Send(Use(2));
    Tick();
    EXPECT_EQ(calls, 0u);
    *world->GetComponent<State>(parent) = {true, false};
    Send(Use(3));
    Tick();
    EXPECT_EQ(calls, 1u);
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

TEST(ZoneGameplayTests, BindingChangesResetOnlyTheNewInteractionStream)
{
    std::vector<Server::Interaction> commands;
    Client::Gameplay::ZoneGameplaySession session([&](const auto& frame) {
        const auto request = Networking::NormalizeServerPacketFrame(1, frame.data(), frame.size());
        if (!request.Succeeded() || request.packet.packetType != Networking::PacketType::AuthorityRequest)
            return false;
        Gameplay::Commands::ByteReader reader(request.packet.payload, request.packet.payloadSize);
        Server::Interaction command;
        if (!Server::Interaction::Decode(reader, command)) return false;
        commands.push_back(command);
        return true;
    });
    const auto grant = [&](uint64_t revision, ECS::EntityKey actor) {
        const auto bytes = Gameplay::GameplayBinding{actor, revision}.Encode();
        Networking::Packet packet;
        return !bytes.empty() && Networking::Packet::Deserialize(bytes.data(), bytes.size(), packet)
               && session.ReceiveBinding(packet);
    };
    const ECS::EntityKey target{11, 3};
    EXPECT_FALSE(session.InteractWith(target));
    ASSERT_TRUE(grant(8, {7, 0}));
    EXPECT_FALSE(session.InteractWith({}));
    ASSERT_TRUE(session.InteractWith(target, Kind::DialogueReply, 19, 2));
    EXPECT_FALSE(grant(8, {7, 0}));
    EXPECT_FALSE(grant(7, {9, 1}));
    EXPECT_FALSE(grant(9, {}));
    EXPECT_FALSE(grant(0, {8, 1}));
    EXPECT_FALSE(session.ReceiveBinding(Networking::Packet(Networking::PacketType::InputBinding)));
    Networking::Packet malformed(Networking::PacketType::AuthorityTransfer);
    std::array<uint8_t, Gameplay::GameplayBinding::kSize> payload{};
    payload[0] = 2;
    payload[8] = 9;
    ASSERT_TRUE(malformed.WriteBytes(payload.data(), payload.size()));
    EXPECT_FALSE(session.ReceiveBinding(malformed));
    EXPECT_EQ(session.Actor().id, 7u);
    ASSERT_TRUE(session.InteractWith(target));
    ASSERT_TRUE(grant(9, {7, 1}));
    EXPECT_EQ(session.Actor().version, 1u);
    ASSERT_TRUE(session.InteractWith(target));
    ASSERT_EQ(commands.size(), 3u);
    EXPECT_EQ(commands[0].targetGeneration, target.version);
    EXPECT_EQ(commands[0].kind, Kind::DialogueReply);
    EXPECT_EQ(commands[0].contextId, 19u);
    EXPECT_EQ(commands[0].optionIndex, 2u);
    EXPECT_EQ(commands[0].sequence, 1u);
    EXPECT_EQ(commands[1].sessionRevision, 8u);
    EXPECT_EQ(commands[1].sequence, 2u);
    EXPECT_EQ(commands[2].sessionRevision, 9u);
    EXPECT_EQ(commands[2].sequence, 1u);
}

// Admission is a host decision. These two local connections are the only players in this match.
struct LocalMatch final : ServerAuthority::IZoneServerListener
{
    explicit LocalMatch(Server& owner) : server(owner) {}
    Server& server;
    std::vector<Networking::ClientId> arrivals;

    void OnClientConnected(Networking::ClientId client, uint32_t) override
    {
        arrivals.push_back(client);
    }

    void OnTickCompleted(uint64_t, uint64_t) override
    {
        for (auto client : arrivals)
        {
            auto& world = *server.GetWorldState();
            const auto player = world.CreateEntity();
            world.AddComponent<Transform>(player);
            world.AddComponent<State>(player);
            ASSERT_EQ(server.RegisterControlledActor(client, player.id, {}), Owned::Registered);
            ASSERT_NE(server.BeginGameplaySession(client, player), 0u);
        }
        arrivals.clear();
    }
};

struct LocalPlayer : ZoneReplica
{
    using Type = Networking::PacketType;
    asio::io_context io;
    asio::ip::tcp::socket socket{io};
    Client::Gameplay::ZoneGameplaySession session{[this](const auto& frame) {
        return asio::write(socket, asio::buffer(frame)) == frame.size();
    }};

    void Join(uint16_t port)
    {
        using namespace std::chrono_literals;
        ResetReceiver();
        socket.connect({asio::ip::address_v4::loopback(), port});
        std::vector<uint8_t> bytes;
        ASSERT_TRUE(ServerAuthority::Test::ReceiveFrame(socket, bytes, std::chrono::steady_clock::now() + 5s));
        Networking::Packet challenge;
        ASSERT_TRUE(Networking::Packet::Deserialize(bytes.data(), bytes.size(), challenge));
        ASSERT_EQ(challenge.GetType(), Type::HandshakeRequest);
        uint32_t version = 0;
        size_t offset = 0;
        ASSERT_TRUE(challenge.Read(version, offset));
        std::vector<uint8_t> body(sizeof(version));
        std::memcpy(body.data(), &version, sizeof(version));
        const auto response = ServerAuthority::Test::MakeFrame(Type::HandshakeResponse, body);
        asio::write(socket, asio::buffer(response));
        NextSnapshot(Type::Snapshot);
        const auto own = session.Actor();
        ASSERT_NE(own.id, ECS::INVALID_ENTITY_ID);
        ASSERT_TRUE(replica.IsAlive(own.id));
        EXPECT_EQ(replica.Resolve(own.id).version, own.version);
    }

    void NextSnapshot(Type expected = Type::DeltaSnapshot)
    {
        using namespace std::chrono_literals;
        const auto deadline = std::chrono::steady_clock::now() + 5s;
        std::vector<uint8_t> bytes;
        while (std::chrono::steady_clock::now() < deadline)
        {
            ASSERT_TRUE(ServerAuthority::Test::ReceiveFrame(socket, bytes, deadline));
            Networking::Packet packet;
            ASSERT_TRUE(Networking::Packet::Deserialize(bytes.data(), bytes.size(), packet));
            if (packet.GetType() == Type::AuthorityTransfer)
            {
                ASSERT_TRUE(session.ReceiveBinding(packet));
                continue;
            }
            if (packet.GetType() == Type::InputBinding || packet.GetType() == Type::KeepAlive) continue;
            ASSERT_NE(session.Actor().id, ECS::INVALID_ENTITY_ID);
            Receive(bytes, expected);
            return;
        }
        FAIL() << "No world update from local zone";
    }

    bool Use(ECS::EntityId id)
    {
        const auto target = replica.Resolve(id);
        return session.InteractWith({target.id, target.version}, Kind::UseObject);
    }
};

TEST(ZoneGameplayTests, TwoTcpPlayersShareADoorAcrossLateJoin)
{
    ECS::EnsureStandardComponentsRegistered();
    ServerAuthority::ZoneServerConfig config;
    config.bindAddress = "127.0.0.1";
    config.port = 0;
    config.ioThreadCount = 1;
    config.replicationRateHz = config.tickRateHz = 32;
    Server server(config);
    ASSERT_TRUE(server.Initialize());
    auto& world = *server.GetWorldState();
    const auto door = world.CreateEntity();
    world.AddComponent<Transform>(door).transform.position.x = 2;
    world.AddComponent<State>(door);
    ASSERT_TRUE(server.BindInteraction(door, Kind::UseObject, 3, ECS::SystemAccess{}.Writes<State>(),
        [](ECS::SystemCommandBuffer& commands, auto, auto target, const auto&) {
            auto state = *commands.Get<State>(target);
            state.visible = !state.visible;
            commands.Set(target, state);
            return true;
        }));

    LocalMatch match(server);
    LocalPlayer first, second;
    server.AddListener(&match);
    std::thread worker([&] { server.Run(); });
    struct Stop
    {
        Server& server;
        std::thread& worker;
        LocalMatch& match;
        ~Stop() { server.RequestShutdown(); worker.join(); server.RemoveListener(&match); }
    } stop{server, worker, match};

    ASSERT_NO_FATAL_FAILURE(first.Join(server.GetBoundPort()));
    ASSERT_TRUE(first.replica.HasComponent<State>(door.id));
    EXPECT_TRUE(first.replica.GetComponent<State>(door.id)->visible);
    ASSERT_TRUE(first.Use(door.id));
    ASSERT_NO_FATAL_FAILURE(first.NextSnapshot());
    EXPECT_FALSE(first.replica.GetComponent<State>(door.id)->visible);

    ASSERT_NO_FATAL_FAILURE(second.Join(server.GetBoundPort()));
    ASSERT_NE(first.session.Actor().id, second.session.Actor().id);
    ASSERT_TRUE(second.replica.HasComponent<State>(door.id));
    EXPECT_FALSE(second.replica.GetComponent<State>(door.id)->visible);
    ASSERT_NO_FATAL_FAILURE(first.NextSnapshot());
    EXPECT_EQ(first.replica.Hash(), second.replica.Hash());
    ASSERT_TRUE(second.Use(door.id));
    ASSERT_NO_FATAL_FAILURE(second.NextSnapshot());
    ASSERT_NO_FATAL_FAILURE(first.NextSnapshot());
    EXPECT_TRUE(first.replica.GetComponent<State>(door.id)->visible);
    EXPECT_EQ(first.replica.Hash(), second.replica.Hash());
}

} // namespace
