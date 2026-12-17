// SPDX-License-Identifier: MPL-2.0
/// @file GameSession.h
/// @brief One game's network session: a server and the players connected to it.
///
/// A GameSession is either the server, which owns the game and accepts
/// players, or a client, which joins one server. Both sides exchange
/// messages: small byte payloads tagged with a channel number, sent either
/// reliably (delivered once, in order, retried on loss) or unreliably
/// (latest wins, may be lost; for positions and other state that is resent
/// anyway).
///
/// It runs on the caller's thread. Nothing happens between calls: Poll()
/// reads every waiting datagram, runs retransmission and keep-alive, and
/// returns what happened since the last call. That fits a game loop that
/// polls once per frame and needs no locks or worker threads.
///
/// Reliable delivery is ReliableChannel. Each peer has one. Unreliable
/// messages bypass it. Datagrams go through an IDatagramSocket, so tests can
/// run the protocol over a simulated link instead of a real UDP port.

#pragma once

#include "SagaEngine/Networking/NetworkTypes.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace SagaEngine::Networking {

/// Peer id 0 is always the server. Players get ids from 1 up, in join order,
/// and an id is never reused within one session.
using PeerId = std::uint32_t;
inline constexpr PeerId kServerPeer = 0;
inline constexpr PeerId kNoPeer = UINT32_MAX;

/// A datagram endpoint. Tests replace the UDP socket with a simulated link.
class IDatagramSocket
{
public:
    virtual ~IDatagramSocket() = default;
    /// Queues one datagram. False when the socket cannot send now.
    virtual bool SendTo(const NetworkAddress& to, std::span<const std::uint8_t> bytes) = 0;
    /// Takes the next waiting datagram, if any, without blocking.
    virtual bool ReceiveFrom(NetworkAddress& from, std::vector<std::uint8_t>& bytes) = 0;
    /// The local port this socket is bound to; 0 when not bound.
    [[nodiscard]] virtual std::uint16_t LocalPort() const = 0;
};

/// A non-blocking UDP socket. Bind port 0 to let the system pick one.
/// Returns null when the port cannot be opened (for example, already in use).
[[nodiscard]] std::unique_ptr<IDatagramSocket> OpenUdpSocket(
    std::uint16_t port, std::string* error = nullptr);

struct GameSessionConfig
{
    /// Players beyond this are turned away with RejectReason::Full.
    std::uint32_t maxPlayers = 8;
    /// A peer that sends nothing for this long is dropped.
    std::uint32_t timeoutMs = 10000;
    /// How often an idle connection says it is still there.
    std::uint32_t keepAliveMs = 1000;
    /// How often a client repeats its join request until the server answers.
    std::uint32_t joinRetryMs = 250;
    /// A client gives up joining after this long.
    std::uint32_t joinTimeoutMs = 5000;
    /// Both sides must agree on this, or the join is refused with
    /// RejectReason::DifferentGame. Use a hash of the game's content, so a
    /// client never joins a server running another build of the game.
    std::string gameIdentity;
};

enum class RejectReason : std::uint8_t
{
    None = 0,
    Full = 1,
    DifferentGame = 2,
    DifferentProtocol = 3,
    ServerClosed = 4,
    NoAnswer = 5,
    ConnectionLost = 6,
    Kicked = 7,
};

[[nodiscard]] const char* RejectReasonText(RejectReason reason) noexcept;

enum class GameSessionEventKind : std::uint8_t
{
    /// Server: a player joined. Client: this client joined (peer is its own id).
    Joined,
    /// Server: a player left or timed out. Client: the server ended the
    /// session or stopped answering; reason says which.
    Left,
    /// Client only: the server refused the join; reason says why.
    Rejected,
    /// A message arrived from peer.
    Message,
};

struct GameSessionEvent
{
    GameSessionEventKind kind = GameSessionEventKind::Message;
    PeerId peer = kNoPeer;
    std::string name;                 ///< Player name for Joined.
    RejectReason reason = RejectReason::None;
    std::uint16_t channel = 0;
    bool reliable = false;
    std::vector<std::uint8_t> bytes;
};

struct GameSessionPeerStats
{
    float rttMs = 0.0F;
    float lossRate = 0.0F;
    std::uint64_t bytesSent = 0; ///< Everything sent to the peer on the wire, unreliable and resends included.
    std::uint64_t bytesReceived = 0;
};

class GameSession
{
public:
    /// Largest message Send() accepts.
    static constexpr std::size_t kMaxMessageBytes = 1200;

    explicit GameSession(GameSessionConfig config = {});
    ~GameSession();
    GameSession(const GameSession&) = delete;
    GameSession& operator=(const GameSession&) = delete;

    /// Starts accepting players on the socket.
    [[nodiscard]] bool Host(std::unique_ptr<IDatagramSocket> socket);
    /// Starts joining the server at address. The result arrives later from
    /// Poll() as Joined or Rejected.
    [[nodiscard]] bool Join(std::unique_ptr<IDatagramSocket> socket,
                            const NetworkAddress& server, std::string playerName);

    /// Reads waiting datagrams, retransmits and keeps connections alive.
    /// nowMs is any monotonic clock in milliseconds.
    void Poll(std::uint32_t nowMs, std::vector<GameSessionEvent>& events);

    /// Sends to one peer. A client can only send to kServerPeer. Messages
    /// larger than kMaxMessageBytes are refused.
    bool Send(PeerId to, std::uint16_t channel, std::span<const std::uint8_t> bytes,
              bool reliable);
    /// Server only: sends to every joined player, except one if given.
    void Broadcast(std::uint16_t channel, std::span<const std::uint8_t> bytes, bool reliable,
                   PeerId except = kNoPeer);

    /// Server: drops one player, telling them why. Client: no effect.
    void Kick(PeerId peer, RejectReason reason = RejectReason::Kicked);
    /// Tells every peer the session is over and stops. Safe to call twice.
    void Close();

    [[nodiscard]] bool IsServer() const noexcept;
    [[nodiscard]] bool IsJoined() const noexcept;
    /// Client: its own id once joined. Server: kServerPeer.
    [[nodiscard]] PeerId LocalPeer() const noexcept;
    [[nodiscard]] std::vector<PeerId> Peers() const;
    [[nodiscard]] std::optional<std::string> PeerName(PeerId peer) const;
    [[nodiscard]] std::optional<GameSessionPeerStats> Stats(PeerId peer) const;
    [[nodiscard]] std::uint16_t LocalPort() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> m_Impl;
};

} // namespace SagaEngine::Networking
