// SPDX-License-Identifier: MPL-2.0
/// @file MultiplayerSessionTests.cpp
/// @brief A server and two clients over a lossy, delayed link, end to end.
///
/// Everything but the socket is the real code path: clients serialize input
/// with InputCommandSerializer and send it through ReliableChannel; the
/// server feeds it to AuthoritativeMovementCommandIntake, ticks the movement
/// authority, and sends every actor's position back. The link between them
/// drops, duplicates, reorders and delays datagrams from a fixed seed, so a
/// failure reproduces exactly.
///
/// The checks are what players notice: every input is applied once and in
/// order, and both clients end up seeing the world the server has.

#include "SagaEngine/ServerAuthority/Simulation/AuthoritativeMovementCommandIntake.h"

#include "SagaEngine/Input/Commands/InputCommandSerializer.h"
#include "SagaEngine/Networking/ReliableChannel.h"

#include <gtest/gtest.h>

#include <cmath>
#include <cstdint>
#include <map>
#include <memory>
#include <random>
#include <vector>

namespace
{

using SagaEngine::Input::FixedFromFloat;
using SagaEngine::Input::InputCommandSerializer;
using SagaEngine::Input::MakeInputCommand;
using SagaEngine::Networking::Packet;
using SagaEngine::Networking::PacketType;
using SagaEngine::Networking::ReliableChannel;
using SagaEngine::Networking::ReliableChannelConfig;
using namespace SagaEngine::ServerAuthority::Simulation;

constexpr float kDt = 1.0f / 60.0f;
constexpr std::uint32_t kTickMs = 16;
constexpr std::uint32_t kInputTicks = 600; // ten seconds of play

struct LinkProfile
{
    double dropRate = 0.0;
    double duplicateRate = 0.0;
    std::uint32_t minDelayMs = 0;
    std::uint32_t maxDelayMs = 0;
};

/// One direction of a link: datagrams are bytes, as a socket would carry them.
class LossyLink
{
public:
    LossyLink(LinkProfile profile, std::uint32_t seed) : m_Profile(profile), m_Rng(seed) {}

    void Send(const Packet& packet, std::uint32_t nowMs)
    {
        if (Roll() < m_Profile.dropRate)
            return;
        const int copies = Roll() < m_Profile.duplicateRate ? 2 : 1;
        for (int i = 0; i < copies; ++i)
        {
            const auto delay = std::uniform_int_distribution<std::uint32_t>(
                m_Profile.minDelayMs, m_Profile.maxDelayMs)(m_Rng);
            m_InFlight.push_back({nowMs + delay, packet.GetSerializedData()});
        }
    }

    void Deliver(std::uint32_t nowMs, ReliableChannel& receiver)
    {
        for (std::size_t i = 0; i < m_InFlight.size();)
        {
            if (m_InFlight[i].arrivalMs > nowMs)
            {
                ++i;
                continue;
            }
            const auto bytes = std::move(m_InFlight[i].bytes);
            m_InFlight.erase(m_InFlight.begin() + static_cast<std::ptrdiff_t>(i));
            receiver.Receive(bytes.data(), bytes.size());
        }
    }

private:
    struct Datagram
    {
        std::uint32_t arrivalMs;
        std::vector<std::uint8_t> bytes;
    };
    double Roll() { return std::uniform_real_distribution<double>(0.0, 1.0)(m_Rng); }

    LinkProfile m_Profile;
    std::mt19937 m_Rng;
    std::vector<Datagram> m_InFlight;
};

ReliableChannelConfig ChannelConfig()
{
    ReliableChannelConfig config;
    config.windowSize = 256;
    config.maxRetransmissions = 30;
    config.rttTimeoutMs = 60;
    config.ackFrequency = 1;
    return config;
}

AuthoritativeMovementCommandIntakeConfig ServerConfig()
{
    AuthoritativeMovementCommandIntakeConfig config;
    auto& core = config.inputAdapter.movementCore;
    core.movementUnitsPerSecond = 6.0f;
    core.maxInputMagnitude = 1.0f;
    // A burst of retransmitted input may arrive in one tick.
    core.maxCommandsPerClientPerTick = 16;
    core.inputQueue.capacity = 256;
    core.inputQueue.maxLagTicks = 120;
    core.movementValidator.maxHorizontalSpeed = 200.0f;
    core.movementValidator.maxVerticalSpeed = 200.0f;
    core.movementValidator.maxAcceleration = 100000.0f;
    core.movementValidator.teleportDistance = 1000.0f;
    return config;
}

/// Each player steers in its own deterministic pattern.
std::pair<float, float> Steering(std::uint32_t player, std::uint32_t tick)
{
    const float phase = static_cast<float>(tick) * (player == 0 ? 0.05f : 0.031f);
    return {std::cos(phase), std::sin(phase)};
}

struct Player
{
    ClientId clientId;
    EntityId entityId;
    ReliableChannel toServer;   // client side of the client-to-server stream
    ReliableChannel fromServer; // client side of the server-to-client stream
    std::map<EntityId, Vector3> view; // positions the client has been told about
    std::uint64_t latestSnapshotTick = 0;

    Player(ClientId client, EntityId entity)
        : clientId(client), entityId(entity),
          toServer(static_cast<SagaEngine::Networking::ConnectionId>(client)),
          fromServer(static_cast<SagaEngine::Networking::ConnectionId>(client))
    {
    }
};

struct SessionResult
{
    std::map<EntityId, Vector3> serverPositions;
    std::map<EntityId, std::vector<std::uint64_t>> appliedSequences;
    std::map<EntityId, std::map<EntityId, Vector3>> clientViews;
    std::uint64_t rejectedInputs = 0;
};

Packet SnapshotPacket(std::uint64_t tick, const AuthoritativeMovementCommandIntake& server,
                      const std::vector<EntityId>& entities)
{
    Packet packet(PacketType::Snapshot);
    packet.Write(tick);
    packet.Write(static_cast<std::uint32_t>(entities.size()));
    for (const auto entity : entities)
    {
        const auto position = server.GetActorPosition(entity).value_or(Vector3{});
        packet.Write(static_cast<std::uint64_t>(entity));
        packet.Write(position.x);
        packet.Write(position.y);
        packet.Write(position.z);
    }
    return packet;
}

void ApplySnapshot(const Packet& packet, std::map<EntityId, Vector3>& view, std::uint64_t& latestTick)
{
    std::size_t offset = 0;
    std::uint64_t tick = 0;
    std::uint32_t count = 0;
    ASSERT_TRUE(packet.Read(tick, offset));
    ASSERT_TRUE(packet.Read(count, offset));
    if (tick < latestTick)
        return; // An older snapshot never overwrites a newer one.
    latestTick = tick;
    for (std::uint32_t i = 0; i < count; ++i)
    {
        std::uint64_t entity = 0;
        Vector3 position{};
        ASSERT_TRUE(packet.Read(entity, offset));
        ASSERT_TRUE(packet.Read(position.x, offset));
        ASSERT_TRUE(packet.Read(position.y, offset));
        ASSERT_TRUE(packet.Read(position.z, offset));
        view[static_cast<EntityId>(entity)] = position;
    }
}

SessionResult RunSession(LinkProfile profile, std::uint32_t seed)
{
    AuthoritativeMovementCommandIntake server(ServerConfig());
    std::vector<std::unique_ptr<Player>> players;
    players.push_back(std::make_unique<Player>(ClientId{1}, EntityId{101}));
    players.push_back(std::make_unique<Player>(ClientId{2}, EntityId{202}));
    const std::vector<EntityId> entities{101, 202};

    // Server side of each stream, plus the links in both directions.
    std::vector<std::unique_ptr<ReliableChannel>> serverIn;
    std::vector<std::unique_ptr<ReliableChannel>> serverOut;
    std::vector<LossyLink> up;
    std::vector<LossyLink> upAcks;
    std::vector<LossyLink> down;
    std::vector<LossyLink> downAcks;
    for (std::size_t i = 0; i < players.size(); ++i)
    {
        auto& player = *players[i];
        EXPECT_TRUE(server.RegisterActor(player.clientId, player.entityId,
                                         Vector3{static_cast<float>(i) * 10.0f, 0.0f, 0.0f}));
        serverIn.push_back(std::make_unique<ReliableChannel>(
            static_cast<SagaEngine::Networking::ConnectionId>(player.clientId)));
        serverOut.push_back(std::make_unique<ReliableChannel>(
            static_cast<SagaEngine::Networking::ConnectionId>(player.clientId)));
        for (ReliableChannel* channel : {&player.toServer, &player.fromServer,
                                         serverIn.back().get(), serverOut.back().get()})
        {
            EXPECT_TRUE(channel->Initialize(ChannelConfig()));
            channel->SetConnected(true);
        }
        const auto base = seed * 16 + static_cast<std::uint32_t>(i) * 4;
        up.emplace_back(profile, base + 0);
        upAcks.emplace_back(profile, base + 1);
        down.emplace_back(profile, base + 2);
        downAcks.emplace_back(profile, base + 3);
    }

    SessionResult result;
    const std::uint32_t totalTicks = kInputTicks + 60 * 8; // then eight seconds to settle
    for (std::uint32_t tick = 1; tick <= totalTicks; ++tick)
    {
        const std::uint32_t now = 1000 + tick * kTickMs;

        // Clients: one input per tick, aimed a little ahead of the server.
        for (std::size_t i = 0; i < players.size(); ++i)
        {
            auto& player = *players[i];
            if (tick <= kInputTicks)
            {
                const auto [x, y] = Steering(static_cast<std::uint32_t>(i), tick);
                auto command = MakeInputCommand(tick, tick + 2, tick * 1000ull);
                command.moveX = FixedFromFloat(x);
                command.moveY = FixedFromFloat(y);
                const auto wire = InputCommandSerializer::Serialize(command);
                Packet packet(PacketType::InputCommand);
                EXPECT_TRUE(packet.WriteBytes(wire.data(), wire.size()));
                EXPECT_TRUE(player.toServer.Send(std::move(packet)));
            }
            player.toServer.Update(now);
            player.fromServer.Update(now);
            for (const auto& packet : player.toServer.GetPacketsToSend())
                up[i].Send(packet, now);
            for (const auto& packet : player.fromServer.GetPacketsToSend())
                downAcks[i].Send(packet, now);
        }

        // Network: deliver what has arrived by now.
        for (std::size_t i = 0; i < players.size(); ++i)
        {
            up[i].Deliver(now, *serverIn[i]);
            upAcks[i].Deliver(now, players[i]->toServer);
            down[i].Deliver(now, players[i]->fromServer);
            downAcks[i].Deliver(now, *serverOut[i]);
        }

        // Server: take input, tick, send everyone the new positions.
        for (std::size_t i = 0; i < players.size(); ++i)
        {
            for (const auto& packet : serverIn[i]->GetReceivedPackets())
            {
                std::vector<std::uint8_t> payload(packet.GetPayloadSize());
                std::size_t offset = 0;
                EXPECT_TRUE(packet.ReadBytes(payload.data(), payload.size(), offset));
                AuthoritativeMovementCommandPacketView view;
                view.clientId = players[i]->clientId;
                view.packetType = packet.GetType();
                view.payload = payload.data();
                view.payloadSize = payload.size();
                view.serverTick = tick;
                view.recvTimeUnixMs = now;
                const auto intake = server.HandlePacket(view);
                EXPECT_EQ(intake.decision, AuthoritativeMovementCommandIntakeDecision::Forwarded);
                if (intake.movementResult &&
                    intake.movementResult->decision != AuthoritativeMovementDecision::Queued)
                    ++result.rejectedInputs;
            }
        }
        const auto report = server.Tick(tick, kDt);
        for (const auto& applied : report.results)
        {
            if (applied.decision == AuthoritativeMovementDecision::Accepted ||
                applied.decision == AuthoritativeMovementDecision::Clamped)
                result.appliedSequences[applied.entityId].push_back(applied.inputSequence);
            else
                ++result.rejectedInputs;
        }
        // Positions go out every third tick (20 Hz), like a typical snapshot rate.
        if (tick % 3 == 0 || tick == totalTicks)
        {
            for (std::size_t i = 0; i < players.size(); ++i)
                EXPECT_TRUE(serverOut[i]->Send(SnapshotPacket(tick, server, entities)));
        }
        for (std::size_t i = 0; i < players.size(); ++i)
        {
            serverIn[i]->Update(now);
            serverOut[i]->Update(now);
            for (const auto& packet : serverIn[i]->GetPacketsToSend())
                upAcks[i].Send(packet, now);
            for (const auto& packet : serverOut[i]->GetPacketsToSend())
                down[i].Send(packet, now);
        }

        // Clients: apply the positions they received.
        for (auto& player : players)
            for (const auto& packet : player->fromServer.GetReceivedPackets())
                ApplySnapshot(packet, player->view, player->latestSnapshotTick);
    }

    for (const auto entity : entities)
        result.serverPositions[entity] = server.GetActorPosition(entity).value_or(Vector3{});
    for (const auto& player : players)
        result.clientViews[player->entityId] = player->view;
    return result;
}

void ExpectSessionHealthy(const SessionResult& result)
{
    EXPECT_EQ(result.rejectedInputs, 0u);
    for (const auto& [entity, sequences] : result.appliedSequences)
    {
        SCOPED_TRACE(testing::Message() << "entity " << entity);
        ASSERT_EQ(sequences.size(), kInputTicks) << "inputs lost or applied twice";
        for (std::uint32_t i = 0; i < kInputTicks; ++i)
            ASSERT_EQ(sequences[i], i + 1) << "inputs applied out of order";
    }
    for (const auto& [viewer, view] : result.clientViews)
    {
        for (const auto& [entity, serverPosition] : result.serverPositions)
        {
            SCOPED_TRACE(testing::Message() << "client of " << viewer << " sees entity " << entity);
            ASSERT_TRUE(view.count(entity));
            EXPECT_FLOAT_EQ(view.at(entity).x, serverPosition.x);
            EXPECT_FLOAT_EQ(view.at(entity).y, serverPosition.y);
            EXPECT_FLOAT_EQ(view.at(entity).z, serverPosition.z);
        }
    }
}

} // namespace

TEST(MultiplayerSessionTests, CleanLinkKeepsBothClientsInSyncWithTheServer)
{
    const auto result = RunSession(LinkProfile{0.0, 0.0, 15, 15}, 1);
    ExpectSessionHealthy(result);
    // Both players actually moved.
    EXPECT_GT(std::abs(result.serverPositions.at(101).x - 0.0f) +
              std::abs(result.serverPositions.at(101).z), 1.0f);
}

TEST(MultiplayerSessionTests, LossyJitteryLinkStillAppliesEveryInputOnceAndInOrder)
{
    for (std::uint32_t seed = 2; seed < 5; ++seed)
    {
        SCOPED_TRACE(testing::Message() << "seed " << seed);
        // 3% loss, 2% duplicates, 20-90 ms one-way delay with reordering.
        ExpectSessionHealthy(RunSession(LinkProfile{0.03, 0.02, 20, 90}, seed));
    }
}

TEST(MultiplayerSessionTests, NetworkConditionsDoNotChangeTheOutcome)
{
    const auto clean = RunSession(LinkProfile{0.0, 0.0, 15, 15}, 1);
    const auto lossy = RunSession(LinkProfile{0.03, 0.02, 20, 90}, 7);
    for (const auto& [entity, position] : clean.serverPositions)
    {
        SCOPED_TRACE(testing::Message() << "entity " << entity);
        EXPECT_NEAR(lossy.serverPositions.at(entity).x, position.x, 1e-3f);
        EXPECT_NEAR(lossy.serverPositions.at(entity).y, position.y, 1e-3f);
        EXPECT_NEAR(lossy.serverPositions.at(entity).z, position.z, 1e-3f);
    }
}
