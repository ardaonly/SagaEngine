// SPDX-License-Identifier: MPL-2.0
/// @file RuntimeNetSession.cpp
/// @brief Server and player sides of keeping one game world in step.
///
/// Engine channels on the GameSession:
///   1 Players  server -> player, reliable: who is playing.
///   2 World    server -> player, reliable: what changed in the world.
///   3 State    server -> player, reliable: shared state values (the score).
///   4 Owner    server -> player, reliable: who moves an entity.
///   5 Moves    player -> server, unreliable: where its character went.
///   6 Scene    server -> player, reliable: the game moved to another scene.
///   7 Copy     server -> player, reliable: the server copied a stored object.
/// Game messages use channel kGameChannelBase + the game's channel.
///
/// Reliable messages to one player arrive in order whatever their channel,
/// so everything after a Scene message is about the new scene. Moves and game
/// messages may be late or from before their sender heard of it: they start
/// with the number of the scene they were sent in, and others are dropped.

#include "RuntimeNetSession.h"
#include "RuntimeRouterPort.h"

#include <SagaEngine/Core/Log/Log.h>
#include <SagaEngine/Scripting/WorldStateScriptWorld.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <type_traits>
#include <utility>

namespace SagaRuntimeApp
{
namespace Net = SagaEngine::Networking;
namespace Replay = SagaEngine::Replay;
using Replay::NetEventKind;
using Replay::WorldRecordResult;
namespace Scripting = SagaEngine::Scripting;

namespace
{
constexpr const char* kTag = "SagaRuntime.Net";

constexpr std::uint16_t kPlayersChannel = 1;
constexpr std::uint16_t kWorldChannel = 2;
constexpr std::uint16_t kStateChannel = 3;
constexpr std::uint16_t kOwnerChannel = 4;
constexpr std::uint16_t kMovesChannel = 5;
constexpr std::uint16_t kSceneChannel = 6;
constexpr std::uint16_t kCopyChannel = 7;
constexpr std::uint16_t kGameChannelBase = 64;

constexpr std::size_t kMessageBudget = 1100;
constexpr std::size_t kMaxEntities = 0xFFFF;

enum EntityField : std::uint8_t
{
    kFieldFlags = 1 << 0,
    kFieldPosition = 1 << 1,
    kFieldRotation = 1 << 2,
    kFieldScale = 1 << 3,
    kFieldColor = 1 << 4,
    kFieldDestroyed = 1 << 5,
    /// The object left the player's range: hidden there until it is back.
    kFieldOutOfRange = 1 << 6,
};

enum PlayersOp : std::uint8_t { kPlayerJoined = 1, kPlayerLeft = 2, kYouAre = 3 };

constexpr float kEpsilon = 1e-4F;
constexpr float kSnapDistance = 4.0F;   ///< Further than this, an object jumps instead of gliding.
constexpr float kGlideRate = 15.0F;     ///< How quickly objects catch up, per second.
constexpr std::uint32_t kMoveRefreshMs = 250; ///< Resend an unchanged position this often.

// ─── Byte writer / reader ───────────────────────────────────────────────────
// Values are written in the machine's byte order. Every platform Saga runs on
// is little-endian.

class Writer
{
public:
    template <typename T> void Put(const T& value)
    {
        static_assert(std::is_trivially_copyable_v<T>);
        const auto* bytes = reinterpret_cast<const std::uint8_t*>(&value);
        data_.insert(data_.end(), bytes, bytes + sizeof(T));
    }
    template <typename T, std::size_t N> void Put(const std::array<T, N>& values)
    {
        for (const auto& value : values) Put(value);
    }
    void PutString(std::string_view text)
    {
        const auto size = static_cast<std::uint16_t>(std::min<std::size_t>(text.size(), 0xFFFF));
        Put(size);
        data_.insert(data_.end(), text.begin(), text.begin() + size);
    }
    [[nodiscard]] std::size_t Size() const noexcept { return data_.size(); }
    [[nodiscard]] bool Empty() const noexcept { return data_.empty(); }
    [[nodiscard]] const std::vector<std::uint8_t>& Bytes() const noexcept { return data_; }
    void Clear() { data_.clear(); }

private:
    std::vector<std::uint8_t> data_;
};

class Reader
{
public:
    explicit Reader(std::span<const std::uint8_t> bytes) : bytes_(bytes) {}
    template <typename T> bool Get(T& value)
    {
        static_assert(std::is_trivially_copyable_v<T>);
        if (offset_ + sizeof(T) > bytes_.size()) return false;
        std::memcpy(&value, bytes_.data() + offset_, sizeof(T));
        offset_ += sizeof(T);
        return true;
    }
    template <typename T, std::size_t N> bool Get(std::array<T, N>& values)
    {
        for (auto& value : values)
            if (!Get(value)) return false;
        return true;
    }
    bool GetString(std::string& text)
    {
        std::uint16_t size = 0;
        if (!Get(size) || offset_ + size > bytes_.size()) return false;
        text.assign(reinterpret_cast<const char*>(bytes_.data() + offset_), size);
        offset_ += size;
        return true;
    }
    [[nodiscard]] bool AtEnd() const noexcept { return offset_ >= bytes_.size(); }

private:
    std::span<const std::uint8_t> bytes_;
    std::size_t offset_ = 0;
};

template <std::size_t N>
bool Near(const std::array<float, N>& a, const std::array<float, N>& b, float epsilon = kEpsilon)
{
    for (std::size_t i = 0; i < N; ++i)
        if (std::fabs(a[i] - b[i]) > epsilon) return false;
    return true;
}

std::array<float, 3> V(const Scripting::ScriptVector3& v) { return {v.x, v.y, v.z}; }
Scripting::ScriptVector3 V(const std::array<float, 3>& v) { return {v[0], v[1], v[2]}; }
std::array<float, 4> Q(const Scripting::ScriptQuaternion& q) { return {q.x, q.y, q.z, q.w}; }
Scripting::ScriptQuaternion Q(const std::array<float, 4>& q) { return {q[0], q[1], q[2], q[3]}; }

float Distance(const std::array<float, 3>& a, const std::array<float, 3>& b)
{
    const float x = a[0] - b[0], y = a[1] - b[1], z = a[2] - b[2];
    return std::sqrt(x * x + y * y + z * z);
}

/// Shortest-path normalized blend of two rotations.
std::array<float, 4> Blend(const std::array<float, 4>& from, std::array<float, 4> to, float t)
{
    const float dot = from[0] * to[0] + from[1] * to[1] + from[2] * to[2] + from[3] * to[3];
    if (dot < 0.0F)
        for (auto& c : to) c = -c;
    std::array<float, 4> out{};
    float length = 0.0F;
    for (std::size_t i = 0; i < 4; ++i)
    {
        out[i] = from[i] + (to[i] - from[i]) * t;
        length += out[i] * out[i];
    }
    length = std::sqrt(length);
    if (length < 1e-6F) return to;
    for (auto& c : out) c /= length;
    return out;
}

/// Same rotation, allowing for q and -q.
bool SameRotation(const std::array<float, 4>& a, const std::array<float, 4>& b)
{
    if (Near(a, b)) return true;
    return Near(a, std::array<float, 4>{-b[0], -b[1], -b[2], -b[3]});
}

enum StateType : std::uint8_t { kBool = 0, kInt32 = 1, kDouble = 2, kString = 3 };

} // namespace

RuntimeNetSession::RuntimeNetSession(RuntimeNetOptions options, Scripting::ISagaScriptWorld& world,
                                     std::size_t sceneEntityCount, RuntimeStateStore& state,
                                     std::string gameIdentity)
    : options_(std::move(options))
    , world_(&world)
    , entityCount_(std::min(sceneEntityCount, kMaxEntities))
    , sceneCount_(entityCount_)
    , state_(state)
    , gameIdentity_(std::move(gameIdentity))
    , owners_(entityCount_, 0)
    , owned_(entityCount_)
    , glides_(entityCount_)
{
}

RuntimeNetSession::~RuntimeNetSession() { Stop(); }

std::optional<std::string> RuntimeNetSession::Start(std::unique_ptr<Net::IDatagramSocket> socket)
{
    if (options_.role == RuntimeNetRole::Offline) return std::nullopt;
    Net::GameSessionConfig config;
    config.maxPlayers = std::max<std::uint32_t>(1, options_.maxPlayers);
    config.gameIdentity = gameIdentity_;
    session_ = std::make_unique<Net::GameSession>(config);

    if (options_.role == RuntimeNetRole::Server)
    {
        std::string error;
        if (!socket) socket = Net::OpenUdpSocket(options_.port, &error);
        if (!socket)
            return "Could not open UDP port " + std::to_string(options_.port) + ": " + error;
        const auto port = socket->LocalPort();
        if (!session_->Host(std::move(socket))) return std::string("Could not start the server.");
        LOG_INFO(kTag, "Server is open for up to %u players on UDP port %u.",
                 config.maxPlayers, static_cast<unsigned>(port));
        if (options_.openRouterPort) routerPort_ = std::make_unique<RuntimeRouterPort>(port);
        return std::nullopt;
    }

    // Client: a fresh local port, then the server's address.
    std::string error;
    if (!socket) socket = Net::OpenUdpSocket(0, &error);
    if (!socket) return "Could not open a UDP port: " + error;
    std::string host = options_.host.empty() ? std::string("127.0.0.1") : options_.host;
    if (host == "localhost") host = "127.0.0.1";
    const auto name = options_.playerName.empty() ? std::string("Player") : options_.playerName;
    if (!session_->Join(std::move(socket), Net::NetworkAddress(host, options_.port), name))
        return std::string("Could not start joining the server.");
    LOG_INFO(kTag, "Joining %s:%u as %s.", host.c_str(), static_cast<unsigned>(options_.port),
             name.c_str());
    return std::nullopt;
}

bool RuntimeNetSession::BeginRecording(std::uint32_t tickRate)
{
    if (recording_ || Role() == RuntimeNetRole::Offline || tickRate == 0 || tickRate > 1000 ||
        gameIdentity_.empty()) return false;
    recording_ = std::make_unique<Replay::MultiplayerRecording>(gameIdentity_, tickRate);
    interval_ = std::max(1u, tickRate / 10);
    recordingActive_ = true;
    return true;
}

void RuntimeNetSession::Observe(Replay::NetEvent event)
{
    if (!recordingActive_) return;
    if (pending_.size() >= Replay::MultiplayerRecording::kMaxEvents)
    {
        recordStatus_ = WorldRecordResult::LimitReached;
        recordingActive_ = false;
        return;
    }
    event.tick = nextTick_;
    pending_.push_back(event);
}

void RuntimeNetSession::CaptureCheckpoint(const Scripting::WorldStateScriptWorld& world, std::uint32_t tick)
{
    Replay::NetCheckpoint frame;
    frame.localPlayer = localPlayer_;
    frame.players = PlayerIds();
    for (std::size_t i = 0; i < entityCount_; ++i)
    {
        if (!owners_[i]) continue;
        const auto entity = HandleAt(i);
        if (const auto key = world.EcsEntity(entity))
            frame.owners.push_back({entity.value, {key->id, key->version}, owners_[i]});
    }
    for (auto& item : state_.ChangedSince(0))
        frame.state.push_back({item.entity, std::move(item.behavior), std::move(item.key), std::move(item.value)});
    recordStatus_ = recording_->Capture(tick, world.State(), std::move(frame), pending_);
    pending_.clear();
    if (recordStatus_ != WorldRecordResult::Ok) recordingActive_ = false;
}

void RuntimeNetSession::RecordTick(const Scripting::WorldStateScriptWorld& world)
{
    if (!recordingActive_ || !Ready()) return;
    if (&world != world_)
    {
        recordStatus_ = WorldRecordResult::InvalidWorld;
        recordingActive_ = false;
        return;
    }
    if (nextTick_ % interval_ == 0) CaptureCheckpoint(world, nextTick_);
    ++nextTick_;
}

WorldRecordResult RuntimeNetSession::FinishRecording(const Scripting::WorldStateScriptWorld& world)
{
    if (!recording_) return WorldRecordResult::Empty;
    if (recordingActive_ && &world != world_) return WorldRecordResult::InvalidWorld;
    if (recordingActive_ && Ready())
    {
        if (!nextTick_ || (!pending_.empty() && pending_.back().tick == nextTick_))
            CaptureCheckpoint(world, nextTick_);
        else if ((nextTick_ - 1) % interval_ != 0) CaptureCheckpoint(world, nextTick_ - 1);
    }
    recordingActive_ = false;
    return recordStatus_;
}

void RuntimeNetSession::Stop()
{
    if (session_) session_->Close();
    routerPort_.reset();
}

bool RuntimeNetSession::Ready() const noexcept
{
    return options_.role != RuntimeNetRole::Client ||
        (localPlayer_ != 0 && receivedWorld_ && !pendingScene_);
}

std::optional<std::size_t> RuntimeNetSession::IndexOf(Scripting::ScriptEntityHandle entity) const noexcept
{
    if (!entity.IsValid()) return std::nullopt;
    if (entity.value <= sceneCount_) return static_cast<std::size_t>(entity.value - 1);
    const auto copy = copyIndex_.find(entity.value);
    if (copy == copyIndex_.end()) return std::nullopt;
    return copy->second;
}

bool RuntimeNetSession::RunsBehaviorsOn(Scripting::ScriptEntityHandle entity) const
{
    if (options_.role == RuntimeNetRole::Offline) return true;
    if (options_.role == RuntimeNetRole::Client && localPlayer_ == 0) return false;
    return OwnerOf(entity) == (options_.role == RuntimeNetRole::Server ? 0 : localPlayer_);
}

bool RuntimeNetSession::RunsBehaviorsOn(std::string_view entityId) const
{
    if (options_.role == RuntimeNetRole::Offline) return true;
    const auto found = world_->FindEntity(std::string(entityId));
    return found.Succeeded() && RunsBehaviorsOn(found.entity);
}

NetPeerId RuntimeNetSession::OwnerOf(Scripting::ScriptEntityHandle entity) const
{
    const auto index = IndexOf(entity);
    if (index) return owners_[*index];
    // Objects made while playing are not shared yet: each process owns the
    // copies it made itself.
    return entity.value != 0 && options_.role == RuntimeNetRole::Client ? localPlayer_ : 0;
}

std::vector<RuntimeNetPlayerEvent> RuntimeNetSession::TakePlayerEvents()
{
    return std::exchange(playerEvents_, {});
}

std::vector<RuntimeNetPlayerEvent> RuntimeNetSession::TakeArrivals()
{
    return std::exchange(arrivals_, {});
}

// ─── Copies of stored objects ───────────────────────────────────────────────

void RuntimeNetSession::TrackCopy(std::span<const Scripting::ScriptEntityHandle> handles)
{
    for (const auto handle : handles)
    {
        if (handle.IsValid()) copyIndex_[handle.value] = entityCount_;
        copies_.push_back(handle);
        ++entityCount_;
    }
    owners_.resize(entityCount_, 0);
    owned_.resize(entityCount_);
    glides_.resize(entityCount_);
    for (auto& peer : peers_) peer.sent.resize(entityCount_);
}

bool RuntimeNetSession::ShareCopy(Scripting::ScriptEntityHandle source,
                                  std::span<const Scripting::ScriptEntityHandle> copy)
{
    if (!IsServer() || copy.empty() || entityCount_ + copy.size() > kMaxEntities) return false;
    const auto from = IndexOf(source);
    if (!from) return false;
    shared_.push_back({static_cast<std::uint16_t>(entityCount_), static_cast<std::uint16_t>(*from),
                       static_cast<std::uint16_t>(copy.size())});
    TrackCopy(copy);
    lastSendMs_ = 0; // Players see it this frame.
    return true;
}

bool RuntimeNetSession::ServerSendCopy(PeerState& peer, const SharedCopy& copy)
{
    Writer writer;
    writer.Put(copy.first);
    writer.Put(copy.source);
    writer.Put(copy.count);
    if (!session_->Send(peer.id, kCopyChannel, writer.Bytes(), true)) return false;
    CountCost(RuntimeNetCostKind::World, copy.first, {}, {}, writer.Size(), 1, 0, costRound_);
    ++peer.nextCopy;
    peer.known = std::max<std::size_t>(peer.known, copy.first + copy.count);
    return true;
}

void RuntimeNetSession::ClientReceiveCopy(std::span<const std::uint8_t> bytes)
{
    Reader reader(bytes);
    std::uint16_t first = 0, source = 0, count = 0;
    if (!reader.Get(first) || !reader.Get(source) || !reader.Get(count) || count == 0) return;
    if (first != entityCount_ || source >= entityCount_) return;
    // The same copy the server made: CloneEntity makes a subtree's entities
    // one after another, in the same order on every side.
    std::vector<Scripting::ScriptEntityHandle> handles(count);
    const auto made = world_->CloneEntity(HandleAt(source));
    if (made.succeeded)
        for (std::uint16_t i = 0; i < count; ++i)
            handles[i] = Scripting::ScriptEntityHandle{made.entity.value + i};
    TrackCopy(handles);
}

std::vector<RuntimeNetMessage> RuntimeNetSession::TakeMessages()
{
    return std::exchange(messages_, {});
}

Scripting::ScriptNetRole RuntimeNetSession::NetRole() const noexcept
{
    switch (options_.role)
    {
        case RuntimeNetRole::Server: return Scripting::ScriptNetRole::Server;
        case RuntimeNetRole::Client: return Scripting::ScriptNetRole::Client;
        case RuntimeNetRole::Offline: break;
    }
    return Scripting::ScriptNetRole::Offline;
}

std::vector<std::uint32_t> RuntimeNetSession::PlayerIds() const
{
    std::vector<std::uint32_t> ids;
    ids.reserve(players_.size());
    for (const auto& player : players_) ids.push_back(player.id);
    return ids;
}

std::string RuntimeNetSession::PlayerName(std::uint32_t player) const
{
    for (const auto& known : players_)
        if (known.id == player) return known.name;
    return {};
}

bool RuntimeNetSession::SendBytes(std::uint32_t to, std::uint16_t channel,
    std::span<const std::uint8_t> bytes, bool reliable)
{
    return SendMessage(to, channel, bytes, reliable);
}

bool RuntimeNetSession::SendBytesFrom(const Scripting::ScriptNetSender& sender, std::uint32_t to,
    std::uint16_t channel, std::span<const std::uint8_t> bytes, bool reliable)
{
    return SendMessage(to, channel, bytes, reliable, sender);
}

bool RuntimeNetSession::NextEvent(Scripting::ScriptNetEvent& event)
{
    // Joins and leaves first, so a player is known before their messages.
    if (!playerEvents_.empty())
    {
        const auto next = std::move(playerEvents_.front());
        playerEvents_.erase(playerEvents_.begin());
        event = {};
        event.kind = next.joined ? Scripting::ScriptNetEventKind::PlayerJoined
                                 : Scripting::ScriptNetEventKind::PlayerLeft;
        event.player = next.player.id;
        return true;
    }
    if (messages_.empty()) return false;
    auto next = std::move(messages_.front());
    messages_.erase(messages_.begin());
    event.kind = Scripting::ScriptNetEventKind::Message;
    event.player = next.from;
    event.channel = next.channel;
    event.reliable = next.reliable;
    event.bytes = std::move(next.bytes);
    return true;
}

float RuntimeNetSession::RoundTripMs(NetPeerId peer) const
{
    if (!session_) return 0.0F;
    const auto stats = session_->Stats(peer);
    return stats ? stats->rttMs : 0.0F;
}

RuntimeNetSession::EntityRecord RuntimeNetSession::Read(std::size_t index) const
{
    EntityRecord record;
    record.known = true;
    const auto entity = HandleAt(index);
    const auto position = world_->GetPosition(entity);
    record.exists = world_->Exists(entity) && position.Succeeded();
    if (!record.exists) return record;
    record.position = V(position.position);
    if (const auto rotation = world_->GetRotation(entity); rotation.Succeeded())
        record.rotation = Q(rotation.rotation);
    if (const auto scale = world_->GetScale(entity); scale.Succeeded()) record.scale = V(scale.value);
    if (const auto color = world_->GetColor(entity); color.Succeeded())
        record.color = {color.color.r, color.color.g, color.color.b, color.color.a};
    record.active = world_->GetActive(entity).value;
    record.visible = world_->GetVisible(entity).value;
    return record;
}

// ─── Frame ──────────────────────────────────────────────────────────────────

void RuntimeNetSession::BeginFrame(std::uint32_t nowMs)
{
    nowMs_ = nowMs;
    if (!session_ || ended_) return;
    events_.clear();
    session_->Poll(nowMs, events_);
    for (auto& event : events_) HandleSessionEvent(event);
}

void RuntimeNetSession::EndFrame(std::uint32_t nowMs, double frameSeconds)
{
    nowMs_ = nowMs;
    if (!session_ || ended_) return;
    if (IsServer())
    {
        ServerCheckOwnedMoves();
        const auto interval = 1000U / std::max<std::uint32_t>(1, options_.sendRateHz);
        const bool initial = std::exchange(sceneStartPending_, false);
        if (initial || nowMs - lastSendMs_ >= interval)
        {
            lastSendMs_ = nowMs;
            ++costRound_;
            for (auto& peer : peers_) ServerSendUpdate(peer);
        }
    }
    else
    {
        ClientGlide(frameSeconds);
        ClientSendMoves(nowMs);
    }
    // Send now rather than on the next frame's poll.
    events_.clear();
    session_->Poll(nowMs, events_);
    for (auto& event : events_) HandleSessionEvent(event);
    if (cost_) cost_->Tick(nowMs, PlayerCount(), WireBytesSent());
}

void RuntimeNetSession::HandleSessionEvent(Net::GameSessionEvent& event)
{
    using Kind = Net::GameSessionEventKind;
    if (IsServer())
    {
        switch (event.kind)
        {
            case Kind::Joined: ServerPeerJoined(event.peer, event.name); break;
            case Kind::Left: ServerPeerLeft(event.peer, event.name); break;
            case Kind::Message:
                if (event.channel == kMovesChannel) ServerReceiveMoves(event.peer, event.bytes);
                else if (event.channel >= kGameChannelBase) ReceiveGameMessage(event.peer, event);
                break;
            case Kind::Rejected: break;
        }
        return;
    }

    switch (event.kind)
    {
        case Kind::Joined:
            localPlayer_ = event.peer;
            everJoined_ = true;
            LOG_INFO(kTag, "Joined the server as player %u.", static_cast<unsigned>(event.peer));
            break;
        case Kind::Rejected:
            ended_ = std::string("Could not join the server: ") + Net::RejectReasonText(event.reason) + ".";
            LOG_ERROR(kTag, "%s", ended_->c_str());
            break;
        case Kind::Left:
            Observe({0, NetEventKind::Disconnected, localPlayer_});
            ended_ = std::string("Disconnected: ") + Net::RejectReasonText(event.reason) + ".";
            LOG_WARN(kTag, "%s", ended_->c_str());
            break;
        case Kind::Message:
            if (pendingScene_) waiting_.push_back(std::move(event));
            else ClientHandleMessage(event, false);
            break;
    }
}

void RuntimeNetSession::ClientHandleMessage(Net::GameSessionEvent& event, bool enteringScene)
{
    switch (event.channel)
    {
        case kPlayersChannel: ClientReceivePlayers(event.bytes); break;
        case kWorldChannel: ClientReceiveWorld(event.bytes, enteringScene); break;
        case kStateChannel: ClientReceiveState(event.bytes); break;
        case kOwnerChannel: ClientReceiveOwner(event.bytes); break;
        case kSceneChannel: ClientReceiveScene(event.bytes); break;
        case kCopyChannel: ClientReceiveCopy(event.bytes); break;
        default:
            if (event.channel >= kGameChannelBase) ReceiveGameMessage(0, event);
            break;
    }
}

void RuntimeNetSession::ReceiveGameMessage(NetPeerId from, Net::GameSessionEvent& event)
{
    if (event.bytes.empty() || event.bytes.front() != sceneNumber_) return;
    event.bytes.erase(event.bytes.begin());
    const auto channel = static_cast<std::uint16_t>(event.channel - kGameChannelBase);
    if (recordingActive_ && channel < kUserChannels && event.bytes.size() <= kMessageBudget)
        Observe({0, NetEventKind::Received, from, 0, channel,
                 static_cast<std::uint32_t>(event.bytes.size()), event.reliable});
    messages_.push_back({from, channel, event.reliable, std::move(event.bytes)});
}

// ─── Changing the scene ─────────────────────────────────────────────────────

void RuntimeNetSession::BeginScene(Scripting::ISagaScriptWorld& world,
                                   std::size_t sceneEntityCount, std::string sceneId)
{
    world_ = &world;
    entityCount_ = std::min(sceneEntityCount, kMaxEntities);
    sceneCount_ = entityCount_;
    copies_.clear();
    copyIndex_.clear();
    shared_.clear();
    owners_.assign(entityCount_, 0);
    owned_.assign(entityCount_, {});
    glides_.assign(entityCount_, {});
    messages_.clear();
    playerEvents_.clear();
    for (const auto& player : players_) playerEvents_.push_back({true, player});
    if (cost_) cost_->BeginScene();
    if (options_.role == RuntimeNetRole::Offline) return;

    if (IsServer())
    {
        ++sceneNumber_;
        sceneId_ = std::move(sceneId);
        LOG_INFO(kTag, "Every player moves to the scene %s.", sceneId_.c_str());
        // OnStart runs after BeginScene. Publish its changes in the first
        // world instead of sending the authored defaults and waiting a tick.
        sceneStartPending_ = true;
        // Each player gets the new scene's player template again.
        arrivals_.clear();
        for (const auto& player : players_) arrivals_.push_back({true, player});
        for (auto& peer : peers_)
        {
            peer.sent.assign(entityCount_, {});
            peer.nextCopy = 0;
            peer.known = sceneCount_;
            peer.stateRevision = 0;
            peer.sentEmptyWorld = false;
            peer.nextOwner = 0;
            peer.scenePending = !ServerSendScene(peer.id);
        }
        return;
    }

    receivedWorld_ = false;
    if (!pendingScene_) return;
    pendingScene_.reset();
    sceneNumber_ = pendingNumber_;
    auto waiting = std::exchange(waiting_, {});
    for (auto& event : waiting)
    {
        // The server may have moved on again already.
        if (pendingScene_) waiting_.push_back(std::move(event));
        else ClientHandleMessage(event, true);
    }
}

bool RuntimeNetSession::ServerSendScene(NetPeerId to)
{
    Writer writer;
    writer.Put(sceneNumber_);
    writer.PutString(sceneId_);
    if (!session_->Send(to, kSceneChannel, writer.Bytes(), true)) return false;
    CountCost(RuntimeNetCostKind::Players, std::nullopt, {}, {}, writer.Size(), 1);
    return true;
}

void RuntimeNetSession::ClientReceiveScene(std::span<const std::uint8_t> bytes)
{
    Reader reader(bytes);
    std::uint8_t number = 0;
    std::string scene;
    if (!reader.Get(number) || !reader.GetString(scene)) return;
    pendingNumber_ = number;
    pendingScene_ = std::move(scene);
}

// ─── Game messages ──────────────────────────────────────────────────────────

bool RuntimeNetSession::SendMessage(NetPeerId to, std::uint16_t channel,
                                    std::span<const std::uint8_t> bytes, bool reliable,
                                    const Scripting::ScriptNetSender& sender)
{
    if (!session_ || ended_ || channel >= kUserChannels || bytes.size() > kMessageBudget)
        return false;
    const auto wire = static_cast<std::uint16_t>(kGameChannelBase + channel);
    // Channels 0 and 1 carry com.saga.net's RPCs and [Sync] values.
    const auto count = [&](std::uint32_t recipients)
    {
        if (!cost_) return;
        const auto kind = channel == 0 ? RuntimeNetCostKind::Rpc
            : channel == 1 ? RuntimeNetCostKind::Sync : RuntimeNetCostKind::Message;
        const std::string detail = kind == RuntimeNetCostKind::Message
            ? "channel " + std::to_string(channel) : std::string();
        CountCost(kind, IndexOf(sender.entity), sender.behavior, detail, bytes.size(), recipients);
    };
    std::vector<std::uint8_t> tagged;
    tagged.reserve(bytes.size() + 1);
    tagged.push_back(sceneNumber_);
    tagged.insert(tagged.end(), bytes.begin(), bytes.end());
    bool sent = false;
    if (IsServer() && to == kNetEveryone)
    {
        session_->Broadcast(wire, tagged, reliable);
        sent = true;
        count(PlayerCount());
    }
    else
    {
        if (IsServer()) sent = session_->Send(to, wire, tagged, reliable);
        else if (to == 0) sent = session_->Send(Net::kServerPeer, wire, tagged, reliable);
        if (sent) count(1);
    }
    if (sent && recordingActive_)
        Observe({0, NetEventKind::Sent, to, 0, channel, static_cast<std::uint32_t>(bytes.size()), reliable});
    return sent;
}

// ─── Cost ───────────────────────────────────────────────────────────────────

void RuntimeNetSession::MeasureCost(std::filesystem::path reportPath,
                                    RuntimeNetCostMeter::EntityLookup entities)
{
    if (options_.role == RuntimeNetRole::Offline) return;
    cost_ = std::make_unique<RuntimeNetCostMeter>(std::move(reportPath),
        IsServer() ? "server" : "player", options_.sendRateHz);
    cost_->SetEntityLookup(std::move(entities));
    if (IsClient()) cost_->SetPlayerName(options_.playerName);
}

void RuntimeNetSession::CountCost(RuntimeNetCostKind kind, std::optional<std::size_t> entity,
                                  std::string_view behavior, std::string_view detail,
                                  std::size_t bytes, std::uint32_t recipients,
                                  std::uint8_t fields, std::uint64_t round)
{
    if (!cost_) return;
    // The meter names entities by their place in this side's world.
    if (entity)
    {
        const auto handle = HandleAt(*entity);
        entity = handle.IsValid() ? std::optional<std::size_t>(handle.value - 1) : std::nullopt;
    }
    cost_->Count(kind, entity, behavior, detail, bytes, recipients, fields, round);
}

std::uint64_t RuntimeNetSession::WireBytesSent() const
{
    if (!session_) return 0;
    std::uint64_t total = 0;
    if (IsServer())
    {
        for (const auto peer : session_->Peers())
            if (const auto stats = session_->Stats(peer)) total += stats->bytesSent;
    }
    else if (const auto stats = session_->Stats(Net::kServerPeer))
    {
        total = stats->bytesSent;
    }
    return total;
}

// ─── Server ─────────────────────────────────────────────────────────────────

void RuntimeNetSession::ServerPeerJoined(NetPeerId id, const std::string& name)
{
    LOG_INFO(kTag, "%s joined as player %u.", name.c_str(), static_cast<unsigned>(id));
    // Tell the newcomer who it is and who is already here, then tell everyone.
    Writer you;
    you.Put(kYouAre);
    you.Put(id);
    you.PutString(name);
    session_->Send(id, kPlayersChannel, you.Bytes(), true);
    CountCost(RuntimeNetCostKind::Players, std::nullopt, {}, {}, you.Size(), 1);
    for (const auto& player : players_)
    {
        Writer existing;
        existing.Put(kPlayerJoined);
        existing.Put(player.id);
        existing.PutString(player.name);
        session_->Send(id, kPlayersChannel, existing.Bytes(), true);
        CountCost(RuntimeNetCostKind::Players, std::nullopt, {}, {}, existing.Size(), 1);
    }
    players_.push_back({id, name});
    Writer joined;
    joined.Put(kPlayerJoined);
    joined.Put(id);
    joined.PutString(name);
    session_->Broadcast(kPlayersChannel, joined.Bytes(), true);
    CountCost(RuntimeNetCostKind::Players, std::nullopt, {}, {}, joined.Size(), PlayerCount());

    PeerState peer;
    peer.id = id;
    peer.sent.resize(entityCount_);
    peer.known = sceneCount_;
    peers_.push_back(std::move(peer));
    // A newcomer starts in the game's first scene; send it to this one.
    if (!sceneId_.empty()) peers_.back().scenePending = !ServerSendScene(id);
    if (!sceneStartPending_)
    {
        ++costRound_;
        ServerSendUpdate(peers_.back());
    }
    playerEvents_.push_back({true, {id, name}});
    arrivals_.push_back({true, {id, name}});
    Observe({0, NetEventKind::Joined, id});
}

void RuntimeNetSession::ServerPeerLeft(NetPeerId id, const std::string& name)
{
    LOG_INFO(kTag, "%s (player %u) left.", name.c_str(), static_cast<unsigned>(id));
    peers_.erase(std::remove_if(peers_.begin(), peers_.end(),
        [id](const PeerState& peer) { return peer.id == id; }), peers_.end());
    players_.erase(std::remove_if(players_.begin(), players_.end(),
        [id](const RuntimeNetPlayer& player) { return player.id == id; }), players_.end());
    // What they moved goes back to the server.
    for (std::size_t index = 0; index < entityCount_; ++index)
        if (owners_[index] == id)
            (void)SetOwner(HandleAt(index), 0);
    Writer left;
    left.Put(kPlayerLeft);
    left.Put(id);
    left.PutString(name);
    session_->Broadcast(kPlayersChannel, left.Bytes(), true);
    CountCost(RuntimeNetCostKind::Players, std::nullopt, {}, {}, left.Size(), PlayerCount());
    playerEvents_.push_back({false, {id, name}});
    arrivals_.push_back({false, {id, name}});
    Observe({0, NetEventKind::Left, id});
}

bool RuntimeNetSession::SetOwner(Scripting::ScriptEntityHandle entity, NetPeerId owner)
{
    if (!IsServer()) return false;
    const auto index = IndexOf(entity);
    if (!index) return false;
    if (owner != 0 && std::none_of(players_.begin(), players_.end(),
            [owner](const RuntimeNetPlayer& player) { return player.id == owner; }))
        return false;
    const auto previous = owners_[*index];
    if (previous == owner) return true;
    owners_[*index] = owner;
    Observe({0, NetEventKind::OwnerChanged, owner, entity.value});
    auto& owned = owned_[*index];
    // A player can regain control while a move from their last turn is in flight.
    const auto nextEpoch = static_cast<std::uint8_t>(owned.epoch + 1U);
    owned = {};
    owned.epoch = nextEpoch;
    const auto record = Read(*index);
    owned.position = record.position;
    owned.rotation = record.rotation;
    owned.acceptedMs = nowMs_;
    ServerSendOwner(*index);
    // The previous owner may have predicted a move, and the new owner may
    // still be interpolating. Give both a fresh pose after the owner message.
    for (auto& peer : peers_)
        if (peer.id == owner || peer.id == previous) peer.sent[*index].known = false;
    lastSendMs_ = 0;
    return true;
}

bool RuntimeNetSession::ServerSendOwner(std::size_t index, NetPeerId to)
{
    // The first frame sends the final owner list, including OnStart changes.
    if (sceneStartPending_) return true;
    Writer writer;
    writer.Put(static_cast<std::uint16_t>(index));
    writer.Put(owners_[index]);
    writer.Put(owned_[index].epoch);
    if (to == kNetEveryone && index < sceneCount_)
    {
        session_->Broadcast(kOwnerChannel, writer.Bytes(), true);
        CountCost(RuntimeNetCostKind::Owner, index, {}, {}, writer.Size(), PlayerCount());
        return true;
    }
    if (to == kNetEveryone)
    {
        // Only players who have the copy; the rest hear with the copy.
        std::uint32_t recipients = 0;
        for (const auto& peer : peers_)
            if (index < peer.known && session_->Send(peer.id, kOwnerChannel, writer.Bytes(), true))
                ++recipients;
        CountCost(RuntimeNetCostKind::Owner, index, {}, {}, writer.Size(), recipients);
        return true;
    }
    if (!session_->Send(to, kOwnerChannel, writer.Bytes(), true)) return false;
    CountCost(RuntimeNetCostKind::Owner, index, {}, {}, writer.Size(), 1);
    return true;
}

void RuntimeNetSession::ServerSendUpdate(PeerState& peer)
{
    // Reliable channels share an order. The last world record lets the
    // player start, so the scene, owners and score must be queued first.
    if (peer.scenePending)
    {
        if (!ServerSendScene(peer.id)) return;
        peer.scenePending = false;
        peer.nextOwner = 0;
    }
    // A copy before who owns it and before its first state.
    while (peer.nextCopy < shared_.size())
        if (!ServerSendCopy(peer, shared_[peer.nextCopy])) return;
    while (peer.nextOwner < peer.known)
    {
        if (owners_[peer.nextOwner] != 0 && !ServerSendOwner(peer.nextOwner, peer.id)) return;
        ++peer.nextOwner;
    }
    if (ServerSendState(peer)) ServerSendWorld(peer);
}

void RuntimeNetSession::ServerSendWorld(PeerState& peer)
{
    if (peer.known == 0)
    {
        // An empty scene still needs one world message to release Ready().
        if (!peer.sentEmptyWorld)
            peer.sentEmptyWorld = session_->Send(peer.id, kWorldChannel, {}, true);
        return;
    }
    Writer writer;
    std::size_t first = 0;
    const auto viewers = ServerViewers(peer);
    const auto flush = [&](std::size_t end)
    {
        if (writer.Empty()) return true;
        if (!session_->Send(peer.id, kWorldChannel, writer.Bytes(), true))
        {
            // The reliable queue is full. Retry this range next round, not
            // just the entities that changed since the rejected message.
            for (auto i = first; i < end; ++i) peer.sent[i].known = false;
            return false;
        }
        writer.Clear();
        return true;
    };
    for (std::size_t index = 0; index < peer.known; ++index)
    {
        const auto now = Read(index);
        auto& sent = peer.sent[index];
        std::uint8_t fields = 0;
        if (!now.exists)
        {
            if (sent.known && !sent.exists) continue;
            fields = kFieldDestroyed;
        }
        else if (!ServerInRange(viewers, now, sent))
        {
            // Told once; the first world still names every index. A
            // character the player owns is where its range is measured from.
            if (sent.known && sent.outOfRange)
                continue;
            fields = kFieldOutOfRange;
        }
        else
        {
            const bool fresh = !sent.known || !sent.exists || sent.outOfRange;
            if (fresh || sent.active != now.active || sent.visible != now.visible) fields |= kFieldFlags;
            if (fresh || !Near(sent.position, now.position)) fields |= kFieldPosition;
            if (fresh || !SameRotation(sent.rotation, now.rotation)) fields |= kFieldRotation;
            if (fresh || !Near(sent.scale, now.scale)) fields |= kFieldScale;
            if (fresh || !Near(sent.color, now.color)) fields |= kFieldColor;
            if (fields == 0) continue;
        }
        if (writer.Size() + 64 > kMessageBudget && !flush(index)) return;
        if (writer.Empty()) first = index;
        const auto before = writer.Size();
        writer.Put(static_cast<std::uint16_t>(index));
        writer.Put(fields);
        if (fields & kFieldFlags)
            writer.Put(static_cast<std::uint8_t>((now.active ? 1 : 0) | (now.visible ? 2 : 0)));
        if (fields & kFieldPosition) writer.Put(now.position);
        if (fields & kFieldRotation) writer.Put(now.rotation);
        if (fields & kFieldScale) writer.Put(now.scale);
        if (fields & kFieldColor) writer.Put(now.color);
        CountCost(RuntimeNetCostKind::World, index, {},
                  owners_[index] != 0 ? kNetCostPlayerOwned : std::string_view{},
                  writer.Size() - before, 1, fields, costRound_);
        sent = now;
        sent.outOfRange = fields == kFieldOutOfRange;
    }
    (void)flush(peer.known);
}

std::vector<std::array<float, 3>> RuntimeNetSession::ServerViewers(const PeerState& peer) const
{
    std::vector<std::array<float, 3>> viewers;
    if (!(options_.interestRadius > 0.0F))
        return viewers;
    for (std::size_t index = 0; index < entityCount_; ++index)
    {
        if (owners_[index] != peer.id)
            continue;
        const auto position = world_->GetPosition(HandleAt(index));
        if (position.Succeeded())
            viewers.push_back(V(position.position));
    }
    return viewers;
}

bool RuntimeNetSession::ServerInRange(const std::vector<std::array<float, 3>>& viewers,
                                      const EntityRecord& now,
                                      const EntityRecord& sent) const
{
    // Without a character to measure from, everything is in range.
    if (viewers.empty())
        return true;
    const bool has = sent.known && sent.exists && !sent.outOfRange;
    const float range = options_.interestRadius * (has ? 1.1F : 1.0F);
    // The object's edge: half the diagonal of a box of its scale.
    const float edge = 0.5F * std::sqrt(now.scale[0] * now.scale[0] + now.scale[1] * now.scale[1] +
                                        now.scale[2] * now.scale[2]);
    for (const auto& viewer : viewers)
        if (Distance(viewer, now.position) - edge <= range)
            return true;
    return false;
}

bool RuntimeNetSession::ServerSendState(PeerState& peer)
{
    const auto changed = state_.ChangedSince(peer.stateRevision);
    if (changed.empty()) return true;
    Writer writer;
    auto revision = peer.stateRevision;
    const auto flush = [&]
    {
        if (writer.Empty()) return true;
        if (!session_->Send(peer.id, kStateChannel, writer.Bytes(), true)) return false;
        peer.stateRevision = revision;
        writer.Clear();
        return true;
    };
    for (const auto& item : changed)
    {
        std::size_t size = 8 + 2 + item.behavior.size() + 2 + item.key.size() + 1 + 8;
        if (const auto* text = std::get_if<std::string>(&item.value)) size += 2 + text->size();
        if (size > kMessageBudget) continue; // A value too large for one message stays local.
        if (writer.Size() + size > kMessageBudget && !flush()) return false;
        const auto before = writer.Size();
        writer.Put(item.entity);
        writer.PutString(item.behavior);
        writer.PutString(item.key);
        std::visit([&](const auto& value)
        {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, bool>) { writer.Put(kBool); writer.Put<std::uint8_t>(value ? 1 : 0); }
            else if constexpr (std::is_same_v<T, std::int32_t>) { writer.Put(kInt32); writer.Put(value); }
            else if constexpr (std::is_same_v<T, double>) { writer.Put(kDouble); writer.Put(value); }
            else { writer.Put(kString); writer.PutString(value); }
        }, item.value);
        CountCost(RuntimeNetCostKind::Shared,
                  IndexOf(Scripting::ScriptEntityHandle{item.entity}), item.behavior, item.key,
                  writer.Size() - before, 1, 0, costRound_);
        revision = item.revision;
    }
    return flush();
}

void RuntimeNetSession::ServerReceiveMoves(NetPeerId from, std::span<const std::uint8_t> bytes)
{
    Reader reader(bytes);
    std::uint8_t scene = 0;
    std::uint32_t sequence = 0;
    std::uint16_t count = 0;
    if (!reader.Get(scene) || scene != sceneNumber_ || !reader.Get(sequence) || !reader.Get(count))
        return;
    for (std::uint16_t item = 0; item < count; ++item)
    {
        std::uint16_t index = 0;
        std::uint8_t epoch = 0;
        std::array<float, 3> position{};
        std::array<float, 4> rotation{};
        if (!reader.Get(index) || !reader.Get(epoch) || !reader.Get(position) || !reader.Get(rotation))
            return;
        if (index >= entityCount_ || owners_[index] != from) continue;
        auto& owned = owned_[index];
        // Old news: a move from before the server last moved it, or out of order.
        if (epoch != owned.epoch || (owned.hasReport && sequence <= owned.lastSequence)) continue;
        if (!std::isfinite(position[0]) || !std::isfinite(position[1]) || !std::isfinite(position[2]))
            continue;
        owned.lastSequence = sequence;
        owned.hasReport = true;

        const auto entity = HandleAt(index);
        const float seconds = std::max(0.05F, static_cast<float>(nowMs_ - owned.acceptedMs) / 1000.0F);
        const float allowed = options_.maxPlayerSpeed * seconds + 0.5F;
        if (Distance(position, owned.position) > allowed)
        {
            // Too far, too fast. Keep it where it was; ServerCheckOwnedMoves
            // sends the owner back there.
            ++owned.epoch;
            ServerSendOwner(index, from);
            for (auto& peer : peers_)
                if (peer.id == from) peer.sent[index].position = position;
            LOG_WARN(kTag, "Player %u moved entity %u too fast; moved it back.",
                     static_cast<unsigned>(from), static_cast<unsigned>(index));
            continue;
        }
        float length = 0.0F;
        for (const float c : rotation) length += c * c;
        if (length > 1e-6F && std::isfinite(length))
        {
            length = std::sqrt(length);
            for (auto& c : rotation) c /= length;
            (void)world_->SetRotation(entity, Q(rotation));
            owned.rotation = rotation;
        }
        (void)world_->SetPosition(entity, V(position));
        owned.position = position;
        owned.acceptedMs = nowMs_;
        // The owner already has this; do not echo it back.
        for (auto& peer : peers_)
            if (peer.id == from)
            {
                peer.sent[index].position = position;
                peer.sent[index].rotation = owned.rotation;
            }
    }
}

void RuntimeNetSession::ServerCheckOwnedMoves()
{
    // When server rules moved an owned character (a respawn, a push), the
    // owner must follow. A new epoch makes the server ignore the owner's
    // moves from before it heard.
    for (std::size_t index = 0; index < entityCount_; ++index)
    {
        if (owners_[index] == 0) continue;
        auto& owned = owned_[index];
        const auto now = Read(index);
        if (!now.exists) continue;
        if (Near(now.position, owned.position, 1e-3F) && SameRotation(now.rotation, owned.rotation))
            continue;
        owned.position = now.position;
        owned.rotation = now.rotation;
        owned.acceptedMs = nowMs_;
        ++owned.epoch;
        // Make sure the owner gets the transform with this epoch.
        for (auto& peer : peers_)
            if (peer.id == owners_[index]) peer.sent[index].known = false;
        ServerSendOwner(index, owners_[index]);
        lastSendMs_ = 0; // Send the world this frame.
    }
}

// ─── Client ─────────────────────────────────────────────────────────────────

void RuntimeNetSession::ClientReceivePlayers(std::span<const std::uint8_t> bytes)
{
    Reader reader(bytes);
    std::uint8_t op = 0;
    RuntimeNetPlayer player;
    if (!reader.Get(op) || !reader.Get(player.id) || !reader.GetString(player.name)) return;
    if (op == kYouAre)
    {
        localPlayer_ = player.id;
        return;
    }
    const auto existing = std::find_if(players_.begin(), players_.end(),
        [&](const RuntimeNetPlayer& known) { return known.id == player.id; });
    if (op == kPlayerJoined)
    {
        if (existing != players_.end()) return;
        players_.push_back(player);
        playerEvents_.push_back({true, player});
        Observe({0, NetEventKind::Joined, player.id});
    }
    else if (op == kPlayerLeft && existing != players_.end())
    {
        players_.erase(existing);
        playerEvents_.push_back({false, player});
        Observe({0, NetEventKind::Left, player.id});
    }
}

void RuntimeNetSession::ClientReceiveWorld(std::span<const std::uint8_t> bytes, bool enteringScene)
{
    // The first world includes every index in order, even destroyed ones.
    // Large worlds span multiple reliable messages.
    bool complete = entityCount_ == 0 && bytes.empty();
    Reader reader(bytes);
    while (!reader.AtEnd())
    {
        std::uint16_t index = 0;
        std::uint8_t fields = 0;
        if (!reader.Get(index) || !reader.Get(fields)) return;
        std::uint8_t flags = 0;
        std::array<float, 3> position{}, scale{};
        std::array<float, 4> rotation{}, color{};
        if ((fields & kFieldFlags) && !reader.Get(flags)) return;
        if ((fields & kFieldPosition) && !reader.Get(position)) return;
        if ((fields & kFieldRotation) && !reader.Get(rotation)) return;
        if ((fields & kFieldScale) && !reader.Get(scale)) return;
        if ((fields & kFieldColor) && !reader.Get(color)) return;
        if (index >= entityCount_) continue;
        if (index + 1U == entityCount_) complete = true;
        const auto entity = HandleAt(index);
        if (fields & kFieldDestroyed)
        {
            (void)world_->DestroyEntity(entity);
            glides_[index].active = false;
            continue;
        }
        if (fields & kFieldOutOfRange)
        {
            // Back in range, it comes whole, its visibility with it.
            (void)world_->SetVisible(entity, false);
            glides_[index].active = false;
            continue;
        }
        if (fields & kFieldFlags)
        {
            (void)world_->SetActive(entity, (flags & 1) != 0);
            (void)world_->SetVisible(entity, (flags & 2) != 0);
        }
        if (fields & kFieldScale) (void)world_->SetScale(entity, V(scale));
        if (fields & kFieldColor)
            (void)world_->SetColor(entity, Scripting::ScriptColor{color[0], color[1], color[2], color[3]});

        const bool mine = owners_[index] != 0 && owners_[index] == localPlayer_;
        auto& glide = glides_[index];
        if (mine && (fields & kFieldPosition) && (fields & kFieldRotation))
            owned_[index].awaitingTransform = false;
        // Catch up to all changes queued while loading before starting
        // the new scene. Only live movement needs smoothing.
        const auto current = world_->GetPosition(entity);
        const bool far = (fields & kFieldPosition) && current.Succeeded() &&
            Distance(V(current.position), position) > kSnapDistance;
        if (!receivedWorld_ || enteringScene || mine || far)
        {
            if (fields & kFieldPosition) (void)world_->SetPosition(entity, V(position));
            if (fields & kFieldRotation) (void)world_->SetRotation(entity, Q(rotation));
            if (fields & kFieldPosition) glide.position = position;
            if (fields & kFieldRotation) glide.rotation = rotation;
            glide.active = false;
            continue;
        }
        if (!glide.active)
        {
            if (current.Succeeded()) glide.position = V(current.position);
            if (const auto r = world_->GetRotation(entity); r.Succeeded()) glide.rotation = Q(r.rotation);
        }
        if (fields & kFieldPosition) glide.position = position;
        if (fields & kFieldRotation) glide.rotation = rotation;
        glide.active = true;
    }
    if (complete) receivedWorld_ = true;
}

void RuntimeNetSession::ClientReceiveState(std::span<const std::uint8_t> bytes)
{
    Reader reader(bytes);
    while (!reader.AtEnd())
    {
        RuntimeReplicatedStateValue item;
        std::uint8_t type = 0;
        if (!reader.Get(item.entity) || !reader.GetString(item.behavior) ||
            !reader.GetString(item.key) || !reader.Get(type))
            return;
        switch (type)
        {
            case kBool: { std::uint8_t v = 0; if (!reader.Get(v)) return; item.value = v != 0; break; }
            case kInt32: { std::int32_t v = 0; if (!reader.Get(v)) return; item.value = v; break; }
            case kDouble: { double v = 0; if (!reader.Get(v)) return; item.value = v; break; }
            case kString: { std::string v; if (!reader.GetString(v)) return; item.value = std::move(v); break; }
            default: return;
        }
        state_.ApplyReplicated(item);
    }
}

void RuntimeNetSession::ClientReceiveOwner(std::span<const std::uint8_t> bytes)
{
    Reader reader(bytes);
    std::uint16_t index = 0;
    NetPeerId owner = 0;
    std::uint8_t epoch = 0;
    if (!reader.Get(index) || !reader.Get(owner) || !reader.Get(epoch) || index >= entityCount_)
        return;
    const bool wasMine = owners_[index] != 0 && owners_[index] == localPlayer_;
    if (owners_[index] != owner)
        Observe({0, NetEventKind::OwnerChanged, owner, HandleAt(index).value});
    owners_[index] = owner;
    owned_[index].epoch = epoch;
    owned_[index].hasReport = false;
    if (owner != 0 && owner == localPlayer_ && !wasMine)
    {
        owned_[index].awaitingTransform = true;
        glides_[index].active = false;
        LOG_INFO(kTag, "This player now controls entity %u.", static_cast<unsigned>(index));
    }
}

void RuntimeNetSession::ClientSendMoves(std::uint32_t nowMs)
{
    if (!Ready()) return;
    const auto interval = 1000U / std::max<std::uint32_t>(1, options_.sendRateHz);
    if (nowMs - lastMoveSendMs_ < interval) return;
    const bool refresh = nowMs - lastMoveSendMs_ >= kMoveRefreshMs;

    Writer body;
    std::uint16_t count = 0;
    for (std::size_t index = 0; index < entityCount_; ++index)
    {
        if (owners_[index] != localPlayer_ || owned_[index].awaitingTransform) continue;
        const auto entity = HandleAt(index);
        const auto position = world_->GetPosition(entity);
        const auto rotation = world_->GetRotation(entity);
        if (!position.Succeeded() || !rotation.Succeeded()) continue;
        auto& owned = owned_[index];
        const auto p = V(position.position);
        const auto r = Q(rotation.rotation);
        if (!refresh && owned.hasReport && Near(p, owned.position) && SameRotation(r, owned.rotation))
            continue;
        owned.position = p;
        owned.rotation = r;
        owned.hasReport = true;
        body.Put(static_cast<std::uint16_t>(index));
        body.Put(owned.epoch);
        body.Put(p);
        body.Put(r);
        if (++count == 30) break; // well inside one message
    }
    if (count == 0) return;
    Writer writer;
    writer.Put(sceneNumber_);
    writer.Put(++moveSequence_);
    writer.Put(count);
    std::vector<std::uint8_t> bytes = writer.Bytes();
    bytes.insert(bytes.end(), body.Bytes().begin(), body.Bytes().end());
    session_->Send(Net::kServerPeer, kMovesChannel, bytes, false);
    CountCost(RuntimeNetCostKind::Moves, std::nullopt, {}, "your character", bytes.size(), 1);
    lastMoveSendMs_ = nowMs;
}

void RuntimeNetSession::ClientGlide(double frameSeconds)
{
    const float t = 1.0F - std::exp(-kGlideRate * static_cast<float>(std::max(0.0, frameSeconds)));
    for (std::size_t index = 0; index < entityCount_; ++index)
    {
        auto& glide = glides_[index];
        if (!glide.active) continue;
        const auto entity = HandleAt(index);
        const auto position = world_->GetPosition(entity);
        const auto rotation = world_->GetRotation(entity);
        if (!position.Succeeded() || !rotation.Succeeded()) { glide.active = false; continue; }
        const auto from = V(position.position);
        std::array<float, 3> next{};
        for (std::size_t i = 0; i < 3; ++i) next[i] = from[i] + (glide.position[i] - from[i]) * t;
        const auto turned = Blend(Q(rotation.rotation), glide.rotation, t);
        const bool arrived = Distance(next, glide.position) < 1e-3F &&
            SameRotation(turned, glide.rotation);
        (void)world_->SetPosition(entity, V(arrived ? glide.position : next));
        (void)world_->SetRotation(entity, Q(arrived ? glide.rotation : turned));
        if (arrived) glide.active = false;
    }
}

} // namespace SagaRuntimeApp
