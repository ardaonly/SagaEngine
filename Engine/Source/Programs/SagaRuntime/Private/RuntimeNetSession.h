// SPDX-License-Identifier: MPL-2.0
/// @file RuntimeNetSession.h
/// @brief Keeps the worlds of a server and its players in step.
///
/// The server is the authority. It runs the game's rules, owns the shared
/// state (the score) and sends every player what changed in the world:
/// which objects are active and visible, where they are, their size and
/// color. Players see the server's world; between updates, objects glide
/// to where the server last put them.
///
/// Each player owns its own character. The owner moves it locally, so it
/// answers the keys without waiting for the server, and reports where it
/// went. The server checks the move (no faster than maxPlayerSpeed) and
/// takes it, or puts the character back. When the server moves a
/// character itself, for example to respawn it, the owner is told and
/// follows.
///
/// Which behaviors run where follows from that:
///  - Offline: every behavior.
///  - Server: every behavior except those on characters players own.
///  - Client: only behaviors on the character this player owns.
///
/// With RuntimeNetOptions::interestRadius, the server sends each player only
/// the objects near a character the player owns; the player hides the rest
/// until they come near again, when the server sends them whole.
///
/// Both sides must run the same build of the game: entities are matched by
/// their place in the scene. Copies of stored objects (server storage and
/// the player template) are sent too: the server tells each player which
/// stored object was copied, the player makes the same copy, and from then
/// on it is kept in step like a scene entity. Other entities scripts create
/// at run time are not sent over the network.

#pragma once

#include "RuntimeNetCost.h"
#include "RuntimeGameClock.h"
#include "RuntimeNetOptions.h"
#include "RuntimeStateStore.h"

#include <SagaEngine/Networking/GameSession.h>
#include <SagaEngine/Replay/MultiplayerRecording.h>
#include <SagaEngine/Scripting/LowLevel/ISagaScriptHost.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <unordered_map>
#include <string>
#include <utility>
#include <vector>

namespace SagaEngine::Scripting { class WorldStateScriptWorld; }
namespace SagaRuntimeApp { class RuntimeRouterPort; }

namespace SagaRuntimeApp
{

using NetPeerId = SagaEngine::Networking::PeerId;
/// Sends to every player (server only).
inline constexpr NetPeerId kNetEveryone = SagaEngine::Networking::kNoPeer - 1;

struct RuntimeNetPlayer
{
    NetPeerId id = 0;
    std::string name;
};

struct RuntimeNetPlayerEvent
{
    bool joined = true;
    RuntimeNetPlayer player;
};

struct RuntimeNetMessage
{
    NetPeerId from = 0;
    std::uint16_t channel = 0;
    bool reliable = false;
    std::vector<std::uint8_t> bytes;
};

class RuntimeNetSession final : public SagaEngine::Scripting::ISagaScriptNetPort
{
public:
    /// Channels a game can use for its own messages.
    static constexpr std::uint16_t kUserChannels = 1024;

    /// sceneEntityCount entities, at handles 1..count (RuntimeWorld's
    /// index + 1), are kept in step. gameIdentity must match between server
    /// and players; use the game's content hash.
    RuntimeNetSession(RuntimeNetOptions options, SagaEngine::Scripting::ISagaScriptWorld& world,
                      std::size_t sceneEntityCount, RuntimeStateStore& state,
                      std::string gameIdentity);
    ~RuntimeNetSession();
    RuntimeNetSession(const RuntimeNetSession&) = delete;
    RuntimeNetSession& operator=(const RuntimeNetSession&) = delete;

    /// Opens the network for Server and Client; nothing to do Offline.
    /// Pass a socket to use instead of a UDP port (tests). Returns the
    /// reason when it cannot start.
    [[nodiscard]] std::optional<std::string> Start(
        std::unique_ptr<SagaEngine::Networking::IDatagramSocket> socket = {});

    /// Only the server writes speed. A late joiner gets it before its world.
    void UseClock(RuntimeGameClock& clock) noexcept { clock_ = &clock; }

    /// Before the frame's simulation: takes in what arrived.
    void BeginFrame(std::uint32_t nowMs);
    /// After the frame's simulation: sends what changed and, on a player,
    /// glides other objects toward where the server put them.
    void EndFrame(std::uint32_t nowMs, double frameSeconds);
    // Enable before joining. Record tick zero once ready, then after each full
    // simulation tick. Finish flushes a partial checkpoint interval.
    [[nodiscard]] bool BeginRecording(std::uint32_t tickRate);
    void RecordTick(const SagaEngine::Scripting::WorldStateScriptWorld& world);
    [[nodiscard]] SagaEngine::Replay::WorldRecordResult FinishRecording(
        const SagaEngine::Scripting::WorldStateScriptWorld& world);
    [[nodiscard]] const SagaEngine::Replay::MultiplayerRecording* Recording() const noexcept
    { return recording_.get(); }

    // ── Changing the scene ──────────────────────────────────────────────

    /// Moves the session to another scene's world; the players stay. Call
    /// with every behavior stopped and state already cleared for the scene.
    ///
    /// Server: announces the scene now and sends its initialized world at
    /// the end of the first frame, after the scene's behaviors have started.
    /// Client: call it for the scene in PendingScene. The client is Ready
    /// again once the server's world arrived.
    ///
    /// Who owns what starts over, and every player is announced again, so
    /// the new scene's behaviors get OnPlayerJoined for each. Messages sent
    /// in the old scene are dropped. A recording ends before this.
    void BeginScene(SagaEngine::Scripting::ISagaScriptWorld& world, std::size_t sceneEntityCount,
                    std::string sceneId);
    /// Client: the id of the scene the server moved to, until BeginScene.
    /// What the server sends after it waits here meanwhile.
    [[nodiscard]] const std::optional<std::string>& PendingScene() const noexcept
    { return pendingScene_; }

    /// Says goodbye to the other side.
    void Stop();

    [[nodiscard]] RuntimeNetRole Role() const noexcept { return options_.role; }
    [[nodiscard]] bool IsServer() const noexcept { return options_.role == RuntimeNetRole::Server; }
    [[nodiscard]] bool IsClient() const noexcept { return options_.role == RuntimeNetRole::Client; }
    /// Client: joined and received the world. Server and Offline: always.
    [[nodiscard]] bool Ready() const noexcept;
    /// Client: its own player id once joined; 0 otherwise.
    [[nodiscard]] NetPeerId LocalPlayer() const noexcept { return localPlayer_; }
    /// Set when the session can no longer go on, with the reason.
    [[nodiscard]] const std::optional<std::string>& Ended() const noexcept { return ended_; }
    /// True when it ended before the player ever joined (refused or no server).
    [[nodiscard]] bool EndedBeforeJoining() const noexcept { return ended_ && !everJoined_; }

    /// Whether this process runs behaviors on the entity (see the file comment).
    [[nodiscard]] bool RunsBehaviorsOn(SagaEngine::Scripting::ScriptEntityHandle entity) const;
    /// Same, by the entity's stable id.
    [[nodiscard]] bool RunsBehaviorsOn(std::string_view entityId) const;

    // ── Players and ownership ───────────────────────────────────────────

    [[nodiscard]] const std::vector<RuntimeNetPlayer>& Players() const noexcept { return players_; }
    [[nodiscard]] std::vector<RuntimeNetPlayerEvent> TakePlayerEvents();
    /// Server: players who joined or left since the last call, for the host
    /// to give each its own copy of the player template. Every player comes
    /// again after BeginScene. Separate from what scripts see.
    [[nodiscard]] std::vector<RuntimeNetPlayerEvent> TakeArrivals();

    // ── Copies of stored objects ────────────────────────────────────────
    /// Server: shares a copy the server made of `source`, a scene entity or
    /// an earlier shared copy. `copy` lists the copy's entities in the order
    /// CloneEntity made them, its top first. Every player makes the same
    /// copy and keeps it in step from then on, players who join later too.
    /// False for a client, an unknown source or too many entities.
    bool ShareCopy(SagaEngine::Scripting::ScriptEntityHandle source,
                   std::span<const SagaEngine::Scripting::ScriptEntityHandle> copy);
    /// Entities kept in step: the scene's and the shared copies'.
    [[nodiscard]] std::size_t SharedEntityCount() const noexcept { return entityCount_; }

    // ── Game messages ───────────────────────────────────────────────────

    /// Server: to one player or kNetEveryone. Client: to the server only (0).
    /// channel < kUserChannels; at most 1100 bytes.
    bool SendMessage(NetPeerId to, std::uint16_t channel, std::span<const std::uint8_t> bytes,
                     bool reliable, const SagaEngine::Scripting::ScriptNetSender& sender = {});
    [[nodiscard]] std::vector<RuntimeNetMessage> TakeMessages();

    // ── What it costs ───────────────────────────────────────────────────

    /// Measures what each object, shared value and behavior sends and, once
    /// a second, writes the report to reportPath (see RuntimeNetCost.h).
    /// entities names each entity by index. An empty path measures without
    /// writing. Does nothing Offline.
    void MeasureCost(std::filesystem::path reportPath, RuntimeNetCostMeter::EntityLookup entities);
    /// The meter, or null when cost is not measured.
    [[nodiscard]] const RuntimeNetCostMeter* Cost() const noexcept { return cost_.get(); }

    /// Round trip to the server (client) or to a player (server), in ms.
    [[nodiscard]] float RoundTripMs(NetPeerId peer = 0) const override;

    // ── What scripts see (ISagaScriptNetPort) ──────────────────────────
    // Scripts take player events and messages through NextEvent; a host
    // that hands this session to scripts does not also call the Take
    // functions above.

    [[nodiscard]] SagaEngine::Scripting::ScriptNetRole NetRole() const noexcept override;
    [[nodiscard]] std::uint32_t LocalPlayerId() const noexcept override { return localPlayer_; }
    [[nodiscard]] std::vector<std::uint32_t> PlayerIds() const override;
    [[nodiscard]] std::string PlayerName(std::uint32_t player) const override;
    /// The player who owns the entity; 0 when the server does. Objects made
    /// while playing belong to the process that made them.
    [[nodiscard]] std::uint32_t OwnerOf(SagaEngine::Scripting::ScriptEntityHandle entity) const override;
    /// Server only: gives an entity to a player to move, or back to the
    /// server with owner 0. Players are told. False for a client, an entity
    /// that is not in the scene, or an unknown player.
    [[nodiscard]] bool SetOwner(SagaEngine::Scripting::ScriptEntityHandle entity,
                                std::uint32_t player) override;
    [[nodiscard]] bool SendBytes(std::uint32_t to, std::uint16_t channel,
        std::span<const std::uint8_t> bytes, bool reliable) override;
    /// Same, counted against the behavior that sent it.
    [[nodiscard]] bool SendBytesFrom(const SagaEngine::Scripting::ScriptNetSender& sender,
        std::uint32_t to, std::uint16_t channel, std::span<const std::uint8_t> bytes,
        bool reliable) override;
    [[nodiscard]] bool NextEvent(SagaEngine::Scripting::ScriptNetEvent& event) override;

private:
    struct EntityRecord
    {
        bool known = false;
        bool exists = false;
        bool active = false;
        bool visible = false;
        std::array<float, 3> position{};
        std::array<float, 4> rotation{0.0F, 0.0F, 0.0F, 1.0F};
        std::array<float, 3> scale{1.0F, 1.0F, 1.0F};
        std::array<float, 4> color{1.0F, 1.0F, 1.0F, 1.0F};
        /// Sent as out of the player's range: hidden there, nothing else.
        bool outOfRange = false;
    };
    struct PeerState
    {
        NetPeerId id = 0;
        std::vector<EntityRecord> sent; ///< What this player last got, per entity.
        float sentSpeed = 1.0F;
        std::uint64_t stateRevision = 0;
        bool sentEmptyWorld = false;
        bool scenePending = false;
        std::size_t nextOwner = 0; ///< Resume the initial ownership list after a full queue.
        std::size_t nextCopy = 0;  ///< Next shared copy to tell this player about.
        std::size_t known = 0;     ///< Entities this player has: the scene's and the copies told.
    };
    /// A copy the server shared: its entities take net indices from `first`.
    struct SharedCopy
    {
        std::uint16_t first = 0;
        std::uint16_t source = 0;
        std::uint16_t count = 0;
    };
    struct OwnedEntity
    {
        std::uint8_t epoch = 0;
        std::array<float, 3> position{};
        std::array<float, 4> rotation{0.0F, 0.0F, 0.0F, 1.0F};
        std::uint32_t acceptedMs = 0;
        std::uint32_t lastSequence = 0;
        bool hasReport = false;
        bool awaitingTransform = false; ///< New owner waits for the server's starting pose.
    };
    struct Glide
    {
        bool active = false;
        std::array<float, 3> position{};
        std::array<float, 4> rotation{0.0F, 0.0F, 0.0F, 1.0F};
    };

    /// Entities go by their net index on the wire: the scene's at their
    /// place in the scene, the shared copies' after them in the order they
    /// were shared. A scene entity's handle is its index + 1 on every side;
    /// a copy has whatever handle this side's world gave it.
    [[nodiscard]] SagaEngine::Scripting::ScriptEntityHandle HandleAt(std::size_t index) const noexcept
    {
        if (index < sceneCount_) return SagaEngine::Scripting::ScriptEntityHandle{index + 1};
        const auto copy = index - sceneCount_;
        return copy < copies_.size() ? copies_[copy] : SagaEngine::Scripting::ScriptEntityHandle{};
    }
    /// Starts keeping `handles` in step as the next net indices.
    void TrackCopy(std::span<const SagaEngine::Scripting::ScriptEntityHandle> handles);
    [[nodiscard]] bool ServerSendCopy(PeerState& peer, const SharedCopy& copy);
    [[nodiscard]] std::optional<std::size_t> IndexOf(
        SagaEngine::Scripting::ScriptEntityHandle entity) const noexcept;
    [[nodiscard]] EntityRecord Read(std::size_t index) const;
    void HandleSessionEvent(SagaEngine::Networking::GameSessionEvent& event);
    void ClientHandleMessage(SagaEngine::Networking::GameSessionEvent& event, bool enteringScene);
    /// A game message, when it was sent in the scene this side is in.
    void ReceiveGameMessage(NetPeerId from, SagaEngine::Networking::GameSessionEvent& event);

    // Server
    void ServerPeerJoined(NetPeerId id, const std::string& name);
    void ServerPeerLeft(NetPeerId id, const std::string& name);
    [[nodiscard]] bool ServerSendScene(NetPeerId to);
    bool ServerSendSpeed(PeerState& peer);
    void ServerSendUpdate(PeerState& peer);
    void ServerSendWorld(PeerState& peer);
    /// Where the characters `peer` owns stand, for its range.
    [[nodiscard]] std::vector<std::array<float, 3>> ServerViewers(const PeerState& peer) const;
    /// Whether `now` is within the range of `viewers`; one the player already
    /// has stays until it is a tenth further out.
    [[nodiscard]] bool ServerInRange(const std::vector<std::array<float, 3>>& viewers,
                                     const EntityRecord& now,
                                     const EntityRecord& sent) const;
    [[nodiscard]] bool ServerSendState(PeerState& peer);
    bool ServerSendOwner(std::size_t index, NetPeerId to = kNetEveryone);
    void ServerReceiveMoves(NetPeerId from, std::span<const std::uint8_t> bytes);
    void ServerCheckOwnedMoves();

    // Client
    void ClientReceiveScene(std::span<const std::uint8_t> bytes);
    void ClientReceiveWorld(std::span<const std::uint8_t> bytes, bool enteringScene);
    void ClientReceiveState(std::span<const std::uint8_t> bytes);
    void ClientReceiveOwner(std::span<const std::uint8_t> bytes);
    void ClientReceivePlayers(std::span<const std::uint8_t> bytes);
    void ClientReceiveCopy(std::span<const std::uint8_t> bytes);
    void ClientSendMoves(std::uint32_t nowMs);
    void ClientGlide(double frameSeconds);

    void Observe(SagaEngine::Replay::NetEvent event);
    void CaptureCheckpoint(const SagaEngine::Scripting::WorldStateScriptWorld& world, std::uint32_t tick);
    std::unique_ptr<SagaEngine::Replay::MultiplayerRecording> recording_;
    std::vector<SagaEngine::Replay::NetEvent> pending_;
    SagaEngine::Replay::WorldRecordResult recordStatus_ = SagaEngine::Replay::WorldRecordResult::Ok;
    std::uint32_t nextTick_ = 0;
    std::uint32_t interval_ = 1;
    bool recordingActive_ = false;

    // Cost
    void CountCost(RuntimeNetCostKind kind, std::optional<std::size_t> entity,
                   std::string_view behavior, std::string_view detail, std::size_t bytes,
                   std::uint32_t recipients, std::uint8_t fields = 0, std::uint64_t round = 0);
    [[nodiscard]] std::uint32_t PlayerCount() const noexcept
    { return static_cast<std::uint32_t>(players_.size()); }
    /// Bytes the socket sent so far, headers and resends included.
    [[nodiscard]] std::uint64_t WireBytesSent() const;

    RuntimeNetOptions options_;
    SagaEngine::Scripting::ISagaScriptWorld* world_;
    std::size_t entityCount_;      ///< Net indices in use: the scene's, then the copies'.
    std::size_t sceneCount_;
    std::vector<SagaEngine::Scripting::ScriptEntityHandle> copies_; ///< By net index - sceneCount_.
    std::unordered_map<std::uint64_t, std::size_t> copyIndex_;     ///< Handle value to net index.
    std::vector<SharedCopy> shared_;  ///< Server: every copy shared in this scene.
    std::vector<RuntimeNetPlayerEvent> arrivals_;
    RuntimeStateStore& state_;
    std::string gameIdentity_;
    std::unique_ptr<SagaEngine::Networking::GameSession> session_;
    std::unique_ptr<RuntimeRouterPort> routerPort_;  ///< Server with --net-open-port.
    std::vector<SagaEngine::Networking::GameSessionEvent> events_;

    std::string sceneId_;              ///< Server: the scene it moved to; empty in the first one.
    std::uint8_t sceneNumber_ = 0;     ///< Counts scene changes; tags moves and game messages.
    std::optional<std::string> pendingScene_;
    std::uint8_t pendingNumber_ = 0;
    std::vector<SagaEngine::Networking::GameSessionEvent> waiting_; ///< Client: for the pending scene.

    std::vector<NetPeerId> owners_;
    std::vector<OwnedEntity> owned_;
    std::vector<RuntimeNetPlayer> players_;
    std::vector<RuntimeNetPlayerEvent> playerEvents_;
    std::vector<RuntimeNetMessage> messages_;
    std::vector<PeerState> peers_;
    std::vector<Glide> glides_;
    std::optional<std::string> ended_;
    NetPeerId localPlayer_ = 0;
    bool everJoined_ = false;
    bool receivedWorld_ = false;
    bool sceneStartPending_ = false; ///< Server: first frame after BeginScene.
    RuntimeGameClock* clock_ = nullptr;
    std::uint32_t nowMs_ = 0;
    std::uint32_t lastSendMs_ = 0;
    std::uint32_t lastMoveSendMs_ = 0;
    std::uint32_t moveSequence_ = 0;
    std::unique_ptr<RuntimeNetCostMeter> cost_;
    std::uint64_t costRound_ = 0; ///< One pass of sending the world to every player.
};

} // namespace SagaRuntimeApp
