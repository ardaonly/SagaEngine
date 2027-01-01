// SPDX-License-Identifier: MPL-2.0
/// @file RuntimeNetSessionServer.cpp
/// @brief What the server side of a networked Play sends: players joining and
///        leaving, owners, the world, state and the moves it checks.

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

bool RuntimeNetSession::ServerSendSpeed(PeerState& peer)
{
    if (!clock_) return true;
    const float speed = static_cast<float>(clock_->Speed());
    if (peer.sentSpeed == speed) return true;
    Writer writer;
    writer.Put(sceneNumber_);
    writer.Put(speed);
    if (!session_->Send(peer.id, kSpeedChannel, writer.Bytes(), true)) return false;
    peer.sentSpeed = speed;
    CountCost(RuntimeNetCostKind::Shared, std::nullopt, {}, "speed", writer.Size(), 1);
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
    if (!ServerSendSpeed(peer)) return;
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
        const float speed = clock_ ? static_cast<float>(clock_->Speed()) : 1.0F;
        if (speed == 0.0F) continue;
        const float allowed = options_.maxPlayerSpeed * seconds * speed + 0.5F;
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

} // namespace SagaRuntimeApp
