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
///   8 Speed    server -> player, reliable: game speed, zero during a pause.
/// Game messages use channel kGameChannelBase + the game's channel.
///
/// Reliable messages to one player arrive in order whatever their channel,
/// so everything after a Scene message is about the new scene. Moves and game
/// messages may be late or from before their sender heard of it: they start
/// with the number of the scene they were sent in, and others are dropped.

#include "RuntimeNetSession.h"
#include "RuntimeNetSessionDetail.h"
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
using namespace RuntimeNetSessionDetail;
namespace Net = SagaEngine::Networking;
namespace Replay = SagaEngine::Replay;
using Replay::NetEventKind;
using Replay::WorldRecordResult;
namespace Scripting = SagaEngine::Scripting;

namespace
{
constexpr std::uint16_t kSceneChannel = 6;
constexpr std::uint16_t kCopyChannel = 7;
constexpr std::uint16_t kGameChannelBase = 64;

constexpr std::size_t kMaxEntities = 0xFFFF;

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
        else if (clock_)
        {
            // Even a freeze shorter than the world snapshot interval must arrive.
            for (auto& peer : peers_)
                if (!peer.scenePending) (void)ServerSendSpeed(peer);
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
        case kSpeedChannel:
        {
            Reader reader(event.bytes);
            std::uint8_t scene = 0;
            float speed = 1.0F;
            if (clock_ && reader.Get(scene) && scene == sceneNumber_ && reader.Get(speed) && reader.AtEnd())
                clock_->SetSpeed(speed);
            break;
        }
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
            peer.sentSpeed = 1.0F;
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

} // namespace SagaRuntimeApp
