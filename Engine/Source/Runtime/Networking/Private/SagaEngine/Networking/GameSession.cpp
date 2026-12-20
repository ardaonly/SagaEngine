// SPDX-License-Identifier: MPL-2.0
/// @file GameSession.cpp
/// @brief Server and client of one game session over datagrams.
///
/// Every datagram is one Packet. Join requests, answers, keep-alives and
/// goodbyes travel on their own; reliable messages travel inside the
/// peer's ReliableChannel as RPCEvent packets; unreliable messages are
/// Custom packets. A message payload is a 16-bit channel followed by the
/// caller's bytes.

#include "SagaEngine/Networking/GameSession.h"

#include "SagaEngine/Networking/Packet.h"
#include "SagaEngine/Networking/ReliableChannel.h"

#include <asio.hpp>

#include <algorithm>
#include <deque>
#include <map>
#include <utility>

namespace SagaEngine::Networking {

namespace {

constexpr std::uint32_t kGameProtocol = 1;
constexpr std::size_t kMaxName = 32;
constexpr std::size_t kMaxIdentity = 128;

// ─── UDP socket ─────────────────────────────────────────────────────────────

class UdpDatagramSocket final : public IDatagramSocket
{
public:
    UdpDatagramSocket() : m_Socket(m_Io) {}

    bool Open(std::uint16_t port, std::string* error)
    {
        asio::error_code ec;
        m_Socket.open(asio::ip::udp::v4(), ec);
        if (!ec) m_Socket.bind(asio::ip::udp::endpoint(asio::ip::udp::v4(), port), ec);
        if (!ec) m_Socket.non_blocking(true, ec);
        if (!ec)
        {
            asio::error_code ignored;
            m_Socket.set_option(asio::socket_base::receive_buffer_size(1 << 18), ignored);
            m_Socket.set_option(asio::socket_base::send_buffer_size(1 << 18), ignored);
        }
        if (ec)
        {
            if (error) *error = ec.message();
            return false;
        }
        return true;
    }

    bool SendTo(const NetworkAddress& to, std::span<const std::uint8_t> bytes) override
    {
        asio::error_code ec;
        const auto address = asio::ip::make_address(to.host, ec);
        if (ec) return false;
        m_Socket.send_to(asio::buffer(bytes.data(), bytes.size()),
                         asio::ip::udp::endpoint(address, to.port), 0, ec);
        return !ec;
    }

    bool ReceiveFrom(NetworkAddress& from, std::vector<std::uint8_t>& bytes) override
    {
        for (;;)
        {
            asio::ip::udp::endpoint sender;
            asio::error_code ec;
            bytes.resize(2048);
            const auto size = m_Socket.receive_from(
                asio::buffer(bytes.data(), bytes.size()), sender, 0, ec);
            // Windows reports an earlier send to a closed port as a failed
            // receive. That says nothing about this datagram; skip it.
            if (ec == asio::error::connection_refused || ec == asio::error::connection_reset)
                continue;
            if (ec) return false;
            bytes.resize(size);
            from = NetworkAddress(sender.address().to_string(), sender.port());
            return true;
        }
    }

    [[nodiscard]] std::uint16_t LocalPort() const override
    {
        asio::error_code ec;
        const auto endpoint = m_Socket.local_endpoint(ec);
        return ec ? 0 : endpoint.port();
    }

private:
    asio::io_context m_Io;
    asio::ip::udp::socket m_Socket;
};

// ─── Payload helpers ────────────────────────────────────────────────────────

void WriteString(Packet& packet, const std::string& text, std::size_t limit)
{
    const auto size = static_cast<std::uint16_t>(std::min(text.size(), limit));
    packet.Write(size);
    packet.WriteBytes(reinterpret_cast<const std::uint8_t*>(text.data()), size);
}

bool ReadString(const Packet& packet, std::size_t& offset, std::string& text, std::size_t limit)
{
    std::uint16_t size = 0;
    if (!packet.Read(size, offset) || size > limit) return false;
    text.resize(size);
    return size == 0 ||
        packet.ReadBytes(reinterpret_cast<std::uint8_t*>(text.data()), size, offset);
}

Packet MessagePacket(PacketType type, std::uint16_t channel, std::span<const std::uint8_t> bytes)
{
    Packet packet(type);
    packet.Write(channel);
    if (!bytes.empty()) packet.WriteBytes(bytes.data(), bytes.size());
    return packet;
}

bool ReadMessage(const Packet& packet, std::uint16_t& channel, std::vector<std::uint8_t>& bytes)
{
    std::size_t offset = 0;
    if (!packet.Read(channel, offset)) return false;
    const auto size = packet.GetPayloadSize() - offset;
    bytes.resize(size);
    return size == 0 || packet.ReadBytes(bytes.data(), size, offset);
}

} // namespace

std::unique_ptr<IDatagramSocket> OpenUdpSocket(std::uint16_t port, std::string* error)
{
    auto socket = std::make_unique<UdpDatagramSocket>();
    if (!socket->Open(port, error)) return nullptr;
    return socket;
}

const char* RejectReasonText(RejectReason reason) noexcept
{
    switch (reason)
    {
        case RejectReason::None: return "none";
        case RejectReason::Full: return "the server is full";
        case RejectReason::DifferentGame: return "the server runs a different version of the game";
        case RejectReason::DifferentProtocol: return "the server runs a different engine version";
        case RejectReason::ServerClosed: return "the server closed the session";
        case RejectReason::NoAnswer: return "the server did not answer";
        case RejectReason::ConnectionLost: return "the connection was lost";
        case RejectReason::Kicked: return "removed by the server";
    }
    return "unknown";
}

// ─── Session ────────────────────────────────────────────────────────────────

struct GameSession::Impl
{
    struct Peer
    {
        PeerId id = kNoPeer;
        NetworkAddress address;
        std::string name;
        std::unique_ptr<ReliableChannel> channel;
        std::deque<Packet> waiting; ///< Reliable messages the send window had no room for.
        std::uint32_t lastHeardMs = 0;
        std::uint32_t lastSentMs = 0;
        std::uint64_t wireBytes = 0; ///< Every datagram byte sent to this peer, resends included.
        bool lost = false;
    };

    enum class Role { None, Server, Client };

    GameSessionConfig config;
    std::unique_ptr<IDatagramSocket> socket;
    Role role = Role::None;
    std::uint32_t nowMs = 0;
    bool clockStarted = false;
    bool closed = false;

    // Server
    std::map<PeerId, Peer> peers;
    PeerId nextPeer = 1;

    // Client
    Peer server;
    PeerId localPeer = kNoPeer;
    bool joined = false;
    bool joining = false;
    std::uint32_t joinStartedMs = 0;
    std::uint32_t lastJoinSentMs = 0;
    std::string playerName;

    std::vector<GameSessionEvent>* events = nullptr;

    static std::unique_ptr<ReliableChannel> MakeChannel(PeerId id, Peer& peer)
    {
        auto channel = std::make_unique<ReliableChannel>(id);
        ReliableChannelConfig channelConfig;
        // A reliable packet that never arrives stalls in-order delivery for
        // good, so retry for a few seconds and then treat the peer as gone.
        channelConfig.maxRetransmissions = 20;
        channelConfig.ackFrequency = 1;
        channel->Initialize(channelConfig);
        channel->SetConnected(true);
        channel->SetOnPacketLost([&peer](std::uint32_t) { peer.lost = true; });
        return channel;
    }

    void Raw(const NetworkAddress& to, const Packet& packet)
    {
        const auto bytes = packet.GetSerializedData();
        socket->SendTo(to, bytes);
    }

    bool RawToPeer(Peer& peer, const Packet& packet)
    {
        const auto bytes = packet.GetSerializedData();
        if (!socket->SendTo(peer.address, bytes)) return false;
        peer.wireBytes += bytes.size();
        peer.lastSentMs = nowMs;
        return true;
    }

    void Emit(GameSessionEvent event)
    {
        if (events) events->push_back(std::move(event));
    }

    void FlushPeer(Peer& peer)
    {
        while (!peer.waiting.empty() && peer.channel->Send(peer.waiting.front()))
            peer.waiting.pop_front();
        peer.channel->Update(nowMs);
        for (const auto& packet : peer.channel->GetPacketsToSend())
            RawToPeer(peer, packet);
        if (nowMs - peer.lastSentMs >= config.keepAliveMs)
            RawToPeer(peer, Packet(PacketType::KeepAlive));
    }

    bool SendTo(Peer& peer, std::uint16_t channel, std::span<const std::uint8_t> bytes,
                bool reliable)
    {
        if (reliable)
        {
            auto packet = MessagePacket(PacketType::RPCEvent, channel, bytes);
            if (peer.waiting.size() >= 256 || peer.lost) return false;
            if (!peer.waiting.empty() || !peer.channel->Send(packet))
                peer.waiting.push_back(std::move(packet));
            return true;
        }
        return RawToPeer(peer, MessagePacket(PacketType::Custom, channel, bytes));
    }

    /// Hands the datagram to a peer that is already known. False when it is
    /// not a peer datagram.
    void ReceiveFromPeer(Peer& peer, const Packet& packet, std::span<const std::uint8_t> bytes)
    {
        peer.lastHeardMs = nowMs;
        switch (packet.GetType())
        {
            case PacketType::Ack:
            case PacketType::Nack:
            case PacketType::RPCEvent:
                peer.channel->Receive(bytes.data(), bytes.size());
                for (const auto& delivered : peer.channel->GetReceivedPackets())
                {
                    GameSessionEvent event;
                    event.kind = GameSessionEventKind::Message;
                    event.peer = peer.id;
                    event.reliable = true;
                    if (ReadMessage(delivered, event.channel, event.bytes))
                        Emit(std::move(event));
                }
                break;
            case PacketType::Custom:
            {
                GameSessionEvent event;
                event.kind = GameSessionEventKind::Message;
                event.peer = peer.id;
                if (ReadMessage(packet, event.channel, event.bytes)) Emit(std::move(event));
                break;
            }
            default:
                break;
        }
    }

    // ── Server ──

    Peer* FindPeer(const NetworkAddress& address)
    {
        for (auto& [id, peer] : peers)
            if (peer.address == address) return &peer;
        return nullptr;
    }

    void Answer(const NetworkAddress& to, RejectReason reason, PeerId id)
    {
        Packet answer(PacketType::HandshakeResponse);
        answer.Write(static_cast<std::uint8_t>(reason == RejectReason::None ? 1 : 0));
        answer.Write(static_cast<std::uint8_t>(reason));
        answer.Write(id);
        Raw(to, answer);
    }

    void ServerReceive(const NetworkAddress& from, const Packet& packet,
                       std::span<const std::uint8_t> bytes)
    {
        if (auto* peer = FindPeer(from))
        {
            if (packet.GetType() == PacketType::HandshakeRequest)
            {
                // The answer was lost; the client asked again.
                Answer(from, RejectReason::None, peer->id);
                peer->lastHeardMs = nowMs;
                return;
            }
            if (packet.GetType() == PacketType::Disconnect)
            {
                DropPeer(peer->id, RejectReason::None, false);
                return;
            }
            ReceiveFromPeer(*peer, packet, bytes);
            return;
        }
        if (packet.GetType() != PacketType::HandshakeRequest) return;

        std::size_t offset = 0;
        std::uint32_t protocol = 0;
        std::string name;
        std::string identity;
        if (!packet.Read(protocol, offset) || !ReadString(packet, offset, name, kMaxName) ||
            !ReadString(packet, offset, identity, kMaxIdentity))
            return;
        if (protocol != kGameProtocol) { Answer(from, RejectReason::DifferentProtocol, kNoPeer); return; }
        if (identity != config.gameIdentity) { Answer(from, RejectReason::DifferentGame, kNoPeer); return; }
        if (peers.size() >= config.maxPlayers) { Answer(from, RejectReason::Full, kNoPeer); return; }

        const auto id = nextPeer++;
        auto& peer = peers[id];
        peer.id = id;
        peer.address = from;
        peer.name = name.empty() ? "Player " + std::to_string(id) : name;
        peer.channel = MakeChannel(id, peer);
        peer.lastHeardMs = nowMs;
        peer.lastSentMs = nowMs;
        Answer(from, RejectReason::None, id);
        GameSessionEvent event;
        event.kind = GameSessionEventKind::Joined;
        event.peer = id;
        event.name = peer.name;
        Emit(std::move(event));
    }

    void DropPeer(PeerId id, RejectReason reason, bool tell)
    {
        const auto found = peers.find(id);
        if (found == peers.end()) return;
        if (tell)
        {
            Packet bye(PacketType::Disconnect);
            bye.Write(static_cast<std::uint8_t>(reason));
            Raw(found->second.address, bye);
        }
        GameSessionEvent event;
        event.kind = GameSessionEventKind::Left;
        event.peer = id;
        event.name = found->second.name;
        event.reason = reason;
        peers.erase(found);
        Emit(std::move(event));
    }

    void ServerUpdate()
    {
        std::vector<std::pair<PeerId, RejectReason>> gone;
        for (auto& [id, peer] : peers)
        {
            if (peer.lost) gone.emplace_back(id, RejectReason::ConnectionLost);
            else if (nowMs - peer.lastHeardMs >= config.timeoutMs)
                gone.emplace_back(id, RejectReason::NoAnswer);
            else FlushPeer(peer);
        }
        for (const auto& [id, reason] : gone) DropPeer(id, reason, true);
    }

    // ── Client ──

    void SendJoin()
    {
        Packet request(PacketType::HandshakeRequest);
        request.Write(kGameProtocol);
        WriteString(request, playerName, kMaxName);
        WriteString(request, config.gameIdentity, kMaxIdentity);
        Raw(server.address, request);
        lastJoinSentMs = nowMs;
    }

    void EndClient(GameSessionEventKind kind, RejectReason reason)
    {
        joined = false;
        joining = false;
        closed = true;
        GameSessionEvent event;
        event.kind = kind;
        event.peer = kServerPeer;
        event.reason = reason;
        Emit(std::move(event));
    }

    void ClientReceive(const NetworkAddress& from, const Packet& packet,
                       std::span<const std::uint8_t> bytes)
    {
        if (from != server.address) return;
        if (packet.GetType() == PacketType::HandshakeResponse)
        {
            if (!joining) return; // A repeated answer after joining.
            std::size_t offset = 0;
            std::uint8_t accepted = 0;
            std::uint8_t reason = 0;
            PeerId id = kNoPeer;
            if (!packet.Read(accepted, offset) || !packet.Read(reason, offset) ||
                !packet.Read(id, offset))
                return;
            if (!accepted)
            {
                EndClient(GameSessionEventKind::Rejected, static_cast<RejectReason>(reason));
                return;
            }
            joining = false;
            joined = true;
            localPeer = id;
            server.lastHeardMs = nowMs;
            server.lastSentMs = nowMs;
            GameSessionEvent event;
            event.kind = GameSessionEventKind::Joined;
            event.peer = id;
            event.name = playerName;
            Emit(std::move(event));
            return;
        }
        if (!joined) return;
        if (packet.GetType() == PacketType::Disconnect)
        {
            std::size_t offset = 0;
            std::uint8_t reason = static_cast<std::uint8_t>(RejectReason::ServerClosed);
            packet.Read(reason, offset);
            EndClient(GameSessionEventKind::Left,
                      reason == 0 ? RejectReason::ServerClosed : static_cast<RejectReason>(reason));
            return;
        }
        ReceiveFromPeer(server, packet, bytes);
    }

    void ClientUpdate()
    {
        if (joining)
        {
            if (nowMs - joinStartedMs >= config.joinTimeoutMs)
                EndClient(GameSessionEventKind::Rejected, RejectReason::NoAnswer);
            else if (nowMs - lastJoinSentMs >= config.joinRetryMs)
                SendJoin();
            return;
        }
        if (!joined) return;
        if (server.lost) { EndClient(GameSessionEventKind::Left, RejectReason::ConnectionLost); return; }
        if (nowMs - server.lastHeardMs >= config.timeoutMs)
        {
            EndClient(GameSessionEventKind::Left, RejectReason::NoAnswer);
            return;
        }
        FlushPeer(server);
    }
};

GameSession::GameSession(GameSessionConfig config) : m_Impl(std::make_unique<Impl>())
{
    m_Impl->config = std::move(config);
}

GameSession::~GameSession() { Close(); }

bool GameSession::Host(std::unique_ptr<IDatagramSocket> socket)
{
    if (!socket || m_Impl->closed || m_Impl->role != Impl::Role::None) return false;
    m_Impl->socket = std::move(socket);
    m_Impl->role = Impl::Role::Server;
    return true;
}

bool GameSession::Join(std::unique_ptr<IDatagramSocket> socket, const NetworkAddress& server,
                       std::string playerName)
{
    if (!socket || m_Impl->closed || m_Impl->role != Impl::Role::None) return false;
    auto& impl = *m_Impl;
    impl.socket = std::move(socket);
    impl.role = Impl::Role::Client;
    impl.server.id = kServerPeer;
    impl.server.address = server;
    impl.server.channel = Impl::MakeChannel(kServerPeer, impl.server);
    impl.playerName = playerName.substr(0, kMaxName);
    impl.joining = true;
    impl.joinStartedMs = impl.nowMs;
    impl.SendJoin();
    return true;
}

void GameSession::Poll(std::uint32_t nowMs, std::vector<GameSessionEvent>& events)
{
    auto& impl = *m_Impl;
    if (impl.role == Impl::Role::None || impl.closed) return;
    if (!impl.clockStarted)
    {
        // Join() ran before the first clock reading; start its timers now.
        impl.clockStarted = true;
        impl.joinStartedMs = impl.lastJoinSentMs = nowMs;
    }
    impl.nowMs = nowMs;
    impl.events = &events;

    NetworkAddress from;
    std::vector<std::uint8_t> bytes;
    while (impl.socket->ReceiveFrom(from, bytes))
    {
        Packet packet;
        if (!Packet::Deserialize(bytes.data(), bytes.size(), packet)) continue;
        if (impl.role == Impl::Role::Server) impl.ServerReceive(from, packet, bytes);
        else impl.ClientReceive(from, packet, bytes);
        if (impl.closed) break;
    }
    if (!impl.closed)
    {
        if (impl.role == Impl::Role::Server) impl.ServerUpdate();
        else impl.ClientUpdate();
    }
    impl.events = nullptr;
}

bool GameSession::Send(PeerId to, std::uint16_t channel, std::span<const std::uint8_t> bytes,
                       bool reliable)
{
    auto& impl = *m_Impl;
    if (bytes.size() > kMaxMessageBytes || impl.closed) return false;
    if (impl.role == Impl::Role::Client)
        return to == kServerPeer && impl.joined && impl.SendTo(impl.server, channel, bytes, reliable);
    if (impl.role != Impl::Role::Server) return false;
    const auto peer = impl.peers.find(to);
    return peer != impl.peers.end() && impl.SendTo(peer->second, channel, bytes, reliable);
}

void GameSession::Broadcast(std::uint16_t channel, std::span<const std::uint8_t> bytes,
                            bool reliable, PeerId except)
{
    auto& impl = *m_Impl;
    if (impl.role != Impl::Role::Server || impl.closed || bytes.size() > kMaxMessageBytes) return;
    for (auto& [id, peer] : impl.peers)
        if (id != except) impl.SendTo(peer, channel, bytes, reliable);
}

void GameSession::Kick(PeerId peer, RejectReason reason)
{
    if (m_Impl->role == Impl::Role::Server && !m_Impl->closed)
        m_Impl->DropPeer(peer, reason, true);
}

void GameSession::Close()
{
    auto& impl = *m_Impl;
    if (impl.closed || impl.role == Impl::Role::None) { impl.closed = true; return; }
    Packet bye(PacketType::Disconnect);
    bye.Write(static_cast<std::uint8_t>(RejectReason::ServerClosed));
    if (impl.role == Impl::Role::Server)
    {
        for (const auto& [id, peer] : impl.peers) impl.Raw(peer.address, bye);
        impl.peers.clear();
    }
    else if (impl.joined || impl.joining)
    {
        impl.Raw(impl.server.address, Packet(PacketType::Disconnect));
    }
    impl.joined = impl.joining = false;
    impl.closed = true;
}

bool GameSession::IsServer() const noexcept { return m_Impl->role == Impl::Role::Server; }

bool GameSession::IsJoined() const noexcept
{
    return m_Impl->role == Impl::Role::Server ? !m_Impl->closed : m_Impl->joined;
}

PeerId GameSession::LocalPeer() const noexcept
{
    return m_Impl->role == Impl::Role::Server ? kServerPeer : m_Impl->localPeer;
}

std::vector<PeerId> GameSession::Peers() const
{
    std::vector<PeerId> ids;
    for (const auto& [id, peer] : m_Impl->peers) ids.push_back(id);
    return ids;
}

std::optional<std::string> GameSession::PeerName(PeerId peer) const
{
    const auto found = m_Impl->peers.find(peer);
    if (found == m_Impl->peers.end()) return std::nullopt;
    return found->second.name;
}

std::optional<GameSessionPeerStats> GameSession::Stats(PeerId peer) const
{
    const Impl::Peer* found = nullptr;
    if (m_Impl->role == Impl::Role::Client && peer == kServerPeer) found = &m_Impl->server;
    else if (const auto it = m_Impl->peers.find(peer); it != m_Impl->peers.end()) found = &it->second;
    if (!found || !found->channel) return std::nullopt;
    const auto stats = found->channel->GetStatistics();
    return GameSessionPeerStats{stats.currentRttMs, stats.packetLossRate, found->wireBytes,
                                stats.bytesReceived};
}

std::uint16_t GameSession::LocalPort() const noexcept
{
    return m_Impl->socket ? m_Impl->socket->LocalPort() : 0;
}

} // namespace SagaEngine::Networking
