// SPDX-License-Identifier: MPL-2.0
/// @file GameSessionTests.cpp
/// @brief A server and players joining, talking and leaving.
///
/// Most tests run over a simulated network so they are deterministic and
/// can drop datagrams on purpose. One test uses real UDP on the loopback
/// interface to prove the socket side works too.

#include "SagaEngine/Networking/GameSession.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <deque>
#include <map>
#include <memory>
#include <random>
#include <string>
#include <thread>
#include <vector>

namespace
{

using namespace SagaEngine::Networking;

/// A shared in-memory network. Datagrams wait in the receiver's inbox; the
/// network can drop a share of them.
class SimNetwork
{
public:
    explicit SimNetwork(double dropRate = 0.0, std::uint32_t seed = 7)
        : m_DropRate(dropRate), m_Rng(seed) {}

    void Deliver(const NetworkAddress& from, const NetworkAddress& to,
                 std::span<const std::uint8_t> bytes)
    {
        if (m_Blocked.count(to.ToString()) || m_Blocked.count(from.ToString())) return;
        if (m_DropRate > 0.0 && std::uniform_real_distribution<double>(0, 1)(m_Rng) < m_DropRate)
            return;
        m_Inboxes[to.ToString()].push_back({from, {bytes.begin(), bytes.end()}});
    }

    bool Take(const NetworkAddress& self, NetworkAddress& from, std::vector<std::uint8_t>& bytes)
    {
        auto& inbox = m_Inboxes[self.ToString()];
        if (inbox.empty()) return false;
        from = inbox.front().first;
        bytes = std::move(inbox.front().second);
        inbox.pop_front();
        return true;
    }

    /// Cuts one address off, as if its cable was pulled.
    void Block(const NetworkAddress& address) { m_Blocked[address.ToString()] = true; }

private:
    double m_DropRate;
    std::mt19937 m_Rng;
    std::map<std::string, std::deque<std::pair<NetworkAddress, std::vector<std::uint8_t>>>> m_Inboxes;
    std::map<std::string, bool> m_Blocked;
};

class SimSocket final : public IDatagramSocket
{
public:
    SimSocket(SimNetwork& network, NetworkAddress self) : m_Network(network), m_Self(std::move(self)) {}
    bool SendTo(const NetworkAddress& to, std::span<const std::uint8_t> bytes) override
    {
        m_Network.Deliver(m_Self, to, bytes);
        return true;
    }
    bool ReceiveFrom(NetworkAddress& from, std::vector<std::uint8_t>& bytes) override
    {
        return m_Network.Take(m_Self, from, bytes);
    }
    std::uint16_t LocalPort() const override { return m_Self.port; }

private:
    SimNetwork& m_Network;
    NetworkAddress m_Self;
};

const NetworkAddress kServerAddress{"10.0.0.1", 27015};

NetworkAddress ClientAddress(int index) { return {"10.0.0." + std::to_string(10 + index), 50000}; }

std::vector<std::uint8_t> Bytes(const std::string& text) { return {text.begin(), text.end()}; }
std::string Text(const std::vector<std::uint8_t>& bytes) { return {bytes.begin(), bytes.end()}; }

GameSessionConfig Config(std::uint32_t maxPlayers = 8)
{
    GameSessionConfig config;
    config.maxPlayers = maxPlayers;
    config.gameIdentity = "coin-rush-build-1";
    return config;
}

/// One server and some clients on one simulated network, stepped together.
struct Match
{
    explicit Match(double dropRate = 0.0, std::uint32_t maxPlayers = 8)
        : network(dropRate), server(Config(maxPlayers))
    {
        EXPECT_TRUE(server.Host(std::make_unique<SimSocket>(network, kServerAddress)));
    }

    GameSession& AddClient(const std::string& name, GameSessionConfig config = Config())
    {
        const auto index = static_cast<int>(clients.size());
        clients.push_back(std::make_unique<GameSession>(std::move(config)));
        clientEvents.emplace_back();
        EXPECT_TRUE(clients.back()->Join(
            std::make_unique<SimSocket>(network, ClientAddress(index)), kServerAddress, name));
        return *clients.back();
    }

    void Step(int frames = 1, std::uint32_t frameMs = 16)
    {
        for (int frame = 0; frame < frames; ++frame)
        {
            now += frameMs;
            for (std::size_t index = 0; index < clients.size(); ++index)
                clients[index]->Poll(now, clientEvents[index]);
            server.Poll(now, serverEvents);
        }
    }

    static std::vector<GameSessionEvent> Of(const std::vector<GameSessionEvent>& events,
                                            GameSessionEventKind kind)
    {
        std::vector<GameSessionEvent> found;
        std::copy_if(events.begin(), events.end(), std::back_inserter(found),
                     [kind](const auto& event) { return event.kind == kind; });
        return found;
    }

    SimNetwork network;
    GameSession server;
    std::vector<std::unique_ptr<GameSession>> clients;
    std::vector<std::vector<GameSessionEvent>> clientEvents;
    std::vector<GameSessionEvent> serverEvents;
    std::uint32_t now = 1000;
};

TEST(GameSession, TwoPlayersJoinWithIdsAndNames)
{
    Match match;
    auto& ada = match.AddClient("Ada");
    auto& bora = match.AddClient("Bora");
    match.Step(5);

    const auto joins = Match::Of(match.serverEvents, GameSessionEventKind::Joined);
    ASSERT_EQ(joins.size(), 2U);
    EXPECT_EQ(joins[0].name, "Ada");
    EXPECT_EQ(joins[1].name, "Bora");
    EXPECT_NE(joins[0].peer, joins[1].peer);
    EXPECT_NE(joins[0].peer, kServerPeer);

    EXPECT_TRUE(ada.IsJoined());
    EXPECT_TRUE(bora.IsJoined());
    EXPECT_EQ(ada.LocalPeer(), joins[0].peer);
    EXPECT_EQ(bora.LocalPeer(), joins[1].peer);
    EXPECT_EQ(match.server.Peers().size(), 2U);
    EXPECT_EQ(match.server.PeerName(ada.LocalPeer()).value_or(""), "Ada");
}

TEST(GameSession, ReliableMessagesArriveOnceAndInOrder)
{
    Match match(/*dropRate=*/0.25);
    auto& ada = match.AddClient("Ada");
    match.Step(60);
    ASSERT_TRUE(ada.IsJoined());

    for (int index = 0; index < 100; ++index)
    {
        const auto text = Bytes("score " + std::to_string(index));
        EXPECT_TRUE(match.server.Send(ada.LocalPeer(), 3, text, true));
        match.Step();
    }
    match.Step(400);
    for (const auto& e : match.serverEvents)
        if (e.kind == GameSessionEventKind::Left) ADD_FAILURE() << "the player was dropped: " << RejectReasonText(e.reason);

    std::vector<std::string> received;
    for (const auto& event : Match::Of(match.clientEvents[0], GameSessionEventKind::Message))
    {
        EXPECT_TRUE(event.reliable);
        EXPECT_EQ(event.channel, 3);
        received.push_back(Text(event.bytes));
    }
    ASSERT_EQ(received.size(), 100U);
    for (int index = 0; index < 100; ++index)
        EXPECT_EQ(received[static_cast<std::size_t>(index)], "score " + std::to_string(index));
    EXPECT_TRUE(ada.IsJoined());
}

TEST(GameSession, BroadcastReachesEveryPlayerButTheOneLeftOut)
{
    Match match;
    auto& ada = match.AddClient("Ada");
    auto& bora = match.AddClient("Bora");
    auto& cem = match.AddClient("Cem");
    match.Step(5);

    match.server.Broadcast(1, Bytes("coin taken"), true, bora.LocalPeer());
    match.Step(5);

    EXPECT_EQ(Match::Of(match.clientEvents[0], GameSessionEventKind::Message).size(), 1U);
    EXPECT_EQ(Match::Of(match.clientEvents[1], GameSessionEventKind::Message).size(), 0U);
    EXPECT_EQ(Match::Of(match.clientEvents[2], GameSessionEventKind::Message).size(), 1U);
    (void)ada;
    (void)cem;
}

TEST(GameSession, ClientMessagesReachTheServerFromTheRightPlayer)
{
    Match match;
    auto& ada = match.AddClient("Ada");
    auto& bora = match.AddClient("Bora");
    match.Step(5);

    EXPECT_TRUE(ada.Send(kServerPeer, 2, Bytes("pos a"), false));
    EXPECT_TRUE(bora.Send(kServerPeer, 2, Bytes("pos b"), false));
    // A client talks to the server only; it cannot address another player.
    EXPECT_FALSE(ada.Send(bora.LocalPeer(), 2, Bytes("hi"), true));
    match.Step(2);

    const auto messages = Match::Of(match.serverEvents, GameSessionEventKind::Message);
    ASSERT_EQ(messages.size(), 2U);
    for (const auto& message : messages)
    {
        EXPECT_FALSE(message.reliable);
        if (message.peer == ada.LocalPeer()) EXPECT_EQ(Text(message.bytes), "pos a");
        else EXPECT_EQ(Text(message.bytes), "pos b");
    }
}

TEST(GameSession, FullServerTurnsTheNextPlayerAway)
{
    Match match(0.0, /*maxPlayers=*/2);
    match.AddClient("Ada");
    match.AddClient("Bora");
    auto& cem = match.AddClient("Cem");
    match.Step(5);

    const auto rejected = Match::Of(match.clientEvents[2], GameSessionEventKind::Rejected);
    ASSERT_EQ(rejected.size(), 1U);
    EXPECT_EQ(rejected[0].reason, RejectReason::Full);
    EXPECT_FALSE(cem.IsJoined());
    EXPECT_EQ(match.server.Peers().size(), 2U);
}

TEST(GameSession, AnotherBuildOfTheGameIsRefused)
{
    Match match;
    auto config = Config();
    config.gameIdentity = "coin-rush-build-2";
    auto& stale = match.AddClient("Ada", config);
    match.Step(5);

    const auto rejected = Match::Of(match.clientEvents[0], GameSessionEventKind::Rejected);
    ASSERT_EQ(rejected.size(), 1U);
    EXPECT_EQ(rejected[0].reason, RejectReason::DifferentGame);
    EXPECT_FALSE(stale.IsJoined());
}

TEST(GameSession, LeavingPlayerIsReportedToTheServer)
{
    Match match;
    auto& ada = match.AddClient("Ada");
    match.AddClient("Bora");
    match.Step(5);
    const auto adaId = ada.LocalPeer();

    ada.Close();
    match.Step(2);

    const auto left = Match::Of(match.serverEvents, GameSessionEventKind::Left);
    ASSERT_EQ(left.size(), 1U);
    EXPECT_EQ(left[0].peer, adaId);
    EXPECT_EQ(left[0].name, "Ada");
    EXPECT_EQ(match.server.Peers().size(), 1U);
}

TEST(GameSession, SilentPlayerTimesOutAndSilentServerEndsTheClient)
{
    Match match;
    auto& ada = match.AddClient("Ada");
    match.Step(5);
    ASSERT_TRUE(ada.IsJoined());

    match.network.Block(ClientAddress(0));
    match.Step(700); // a little over the 10 second timeout

    const auto serverLeft = Match::Of(match.serverEvents, GameSessionEventKind::Left);
    ASSERT_EQ(serverLeft.size(), 1U);
    EXPECT_TRUE(serverLeft[0].reason == RejectReason::NoAnswer ||
                serverLeft[0].reason == RejectReason::ConnectionLost);
    EXPECT_FALSE(ada.IsJoined());
    EXPECT_EQ(Match::Of(match.clientEvents[0], GameSessionEventKind::Left).size(), 1U);
}

TEST(GameSession, ClosingServerTellsEveryPlayer)
{
    Match match;
    match.AddClient("Ada");
    match.AddClient("Bora");
    match.Step(5);

    match.server.Close();
    match.Step(2);

    for (std::size_t index = 0; index < 2; ++index)
    {
        const auto left = Match::Of(match.clientEvents[index], GameSessionEventKind::Left);
        ASSERT_EQ(left.size(), 1U);
        EXPECT_EQ(left[0].reason, RejectReason::ServerClosed);
    }
}

TEST(GameSession, NoServerMeansTheJoinGivesUp)
{
    SimNetwork network;
    GameSession client(Config());
    ASSERT_TRUE(client.Join(std::make_unique<SimSocket>(network, ClientAddress(0)),
                            kServerAddress, "Ada"));
    std::vector<GameSessionEvent> events;
    for (std::uint32_t now = 1000; now < 7000; now += 16) client.Poll(now, events);

    const auto rejected = Match::Of(events, GameSessionEventKind::Rejected);
    ASSERT_EQ(rejected.size(), 1U);
    EXPECT_EQ(rejected[0].reason, RejectReason::NoAnswer);
}

TEST(GameSession, OversizedMessageIsRefused)
{
    Match match;
    auto& ada = match.AddClient("Ada");
    match.Step(5);
    const std::vector<std::uint8_t> big(GameSession::kMaxMessageBytes + 1, 0xAB);
    EXPECT_FALSE(match.server.Send(ada.LocalPeer(), 0, big, true));
    EXPECT_FALSE(ada.Send(kServerPeer, 0, big, false));
}

TEST(GameSession, RealUdpOnLoopback)
{
    std::string error;
    auto serverSocket = OpenUdpSocket(0, &error);
    ASSERT_NE(serverSocket, nullptr) << error;
    const auto port = serverSocket->LocalPort();
    ASSERT_NE(port, 0);

    GameSession server(Config());
    ASSERT_TRUE(server.Host(std::move(serverSocket)));
    GameSession client(Config());
    ASSERT_TRUE(client.Join(OpenUdpSocket(0), NetworkAddress{"127.0.0.1", port}, "Ada"));

    std::vector<GameSessionEvent> serverEvents;
    std::vector<GameSessionEvent> clientEvents;
    const auto start = std::chrono::steady_clock::now();
    const auto now = [&]
    {
        return static_cast<std::uint32_t>(1000 + std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - start).count());
    };
    bool sent = false;
    for (int frame = 0; frame < 300; ++frame)
    {
        client.Poll(now(), clientEvents);
        server.Poll(now(), serverEvents);
        if (client.IsJoined() && !sent)
        {
            sent = client.Send(kServerPeer, 9, Bytes("hello server"), true);
        }
        if (!Match::Of(serverEvents, GameSessionEventKind::Message).empty()) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    ASSERT_TRUE(client.IsJoined());
    const auto messages = Match::Of(serverEvents, GameSessionEventKind::Message);
    ASSERT_EQ(messages.size(), 1U);
    EXPECT_EQ(Text(messages[0].bytes), "hello server");
    EXPECT_EQ(messages[0].channel, 9);
}

} // namespace
