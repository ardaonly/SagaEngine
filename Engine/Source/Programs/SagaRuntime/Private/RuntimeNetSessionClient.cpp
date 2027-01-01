// SPDX-License-Identifier: MPL-2.0
/// @file RuntimeNetSessionClient.cpp
/// @brief What the client side of a networked Play receives and sends: players,
///        the world, state, owners, its own moves and gliding.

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
constexpr float kSnapDistance = 4.0F;   ///< Further than this, an object jumps instead of gliding.
constexpr float kGlideRate = 15.0F;     ///< How quickly objects catch up, per second.
constexpr std::uint32_t kMoveRefreshMs = 250; ///< Resend an unchanged position this often.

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

} // namespace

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
