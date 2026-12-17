// SPDX-License-Identifier: MPL-2.0
#include "SagaSandbox/ReplayLabSession.h"

#include "SagaEngine/ECS/Components/EntityStateComponent.h"
#include "SagaEngine/ECS/Components/TransformComponent.h"
#include "SagaEngine/ECS/StandardComponents.h"

#include <algorithm>
#include <cmath>
#include <unordered_map>

namespace SagaSandbox
{
using namespace SagaEngine::Replay;
namespace ECS = SagaEngine::ECS;

WorldRecordResult ReplayLabSession::Install(WorldRecording worlds, std::unique_ptr<MultiplayerRecording> network)
{
    if (player_.Open(std::move(worlds)) != PlaybackResult::Ok) return WorldRecordResult::InvalidWorld;
    net_ = std::move(network);
    selection_ = {};
    track_ = {};
    trail_.clear();
    cachedTick_.reset();
    actors_.clear();
    return WorldRecordResult::Ok;
}

WorldRecordResult ReplayLabSession::Load(const std::filesystem::path& path)
{
    ECS::EnsureStandardComponentsRegistered();
    if (path.extension() == ".saganet")
    {
        auto net = std::make_unique<MultiplayerRecording>();
        const auto result = net->Load(path);
        if (result != WorldRecordResult::Ok) return result;
        auto worlds = net->Worlds();
        return Install(std::move(worlds), std::move(net));
    }
    if (path.extension() != ".sagaworld") return WorldRecordResult::InvalidFormat;
    WorldRecording worlds;
    const auto result = worlds.Load(path);
    if (result != WorldRecordResult::Ok) return result;
    return Install(std::move(worlds), nullptr);
}

WorldRecordResult ReplayLabSession::OpenDemo()
{
    ECS::EnsureStandardComponentsRegistered();
    auto net = std::make_unique<MultiplayerRecording>("Relay / practice", 60);
    ECS::WorldState world;
    const auto a = world.CreateEntity();
    const auto b = world.CreateEntity();
    world.AddComponent<ECS::TransformComponent>(a);
    world.AddComponent<ECS::TransformComponent>(b);
    NetCheckpoint frame;
    frame.players = {1, 2};
    frame.owners = {{101, {a.id, a.version}, 1}, {102, {b.id, b.version}, 2}};
    // Ten seconds, ten snapshots per second. Traffic can occur between snapshots.
    for (std::uint32_t i = 0; i <= 100; ++i)
    {
        const auto tick = 120 + 6 * i;
        const float angle = static_cast<float>(i) * 0.062831853f;
        const float x = 12.f * std::cos(angle), z = 6.f * std::sin(angle);
        world.GetComponent<ECS::TransformComponent>(a)->transform.position = {x, 0.f, z};
        world.GetComponent<ECS::TransformComponent>(b)->transform.position = {-x, 0.f, -z};
        frame.state = {{101, "Relay", "score", static_cast<std::int32_t>(i / 25)}};
        std::vector<NetEvent> events;
        if (i == 0) events = {{tick, NetEventKind::Joined, 1}, {tick, NetEventKind::Joined, 2}};
        else if (i % 10 == 0)
        {
            events.push_back({tick - 2, NetEventKind::Received, 1, 0, 3, 48, true});
            events.push_back({tick, NetEventKind::Sent, 2, 0, 3, 32, false});
        }
        if (i == 50)
        {
            frame.owners[0].player = 2;
            events.push_back({tick, NetEventKind::OwnerChanged, 2, 101});
        }
        const auto result = net->Capture(tick, world, frame, events);
        if (result != WorldRecordResult::Ok) return result;
    }
    auto worlds = net->Worlds();
    const auto result = Install(std::move(worlds), std::move(net));
    if (result == WorldRecordResult::Ok) (void)Follow({a.id, a.version});
    return result;
}

const NetCheckpoint* ReplayLabSession::Frame() const noexcept
{
    return net_ ? net_->At(*player_.Tick()) : nullptr;
}

std::span<const NetEvent> ReplayLabSession::Events() const noexcept
{
    return net_ ? net_->Events(0, UINT32_MAX) : std::span<const NetEvent>{};
}

bool ReplayLabSession::SeekEvent(std::size_t index)
{
    const auto events = Events();
    if (index >= events.size() || player_.Seek(events[index].tick) != PlaybackResult::Ok) return false;
    player_.Pause();
    return true;
}

bool ReplayLabSession::SeekNeighbor(bool forward)
{
    const auto tick = player_.Tick();
    if (!tick) return false;
    const auto& tape = player_.Recording();
    auto index = *tape.CheckpointAtOrBefore(*tick);
    if (forward) ++index;
    else if (tape.TickAt(index) == tick)
    {
        if (!index) return false;
        --index;
    }
    if (player_.SeekCheckpoint(index) != PlaybackResult::Ok) return false;
    player_.Pause();
    return true;
}

bool ReplayLabSession::Follow(ECS::EntityKey key)
{
    if (track_.Extract(player_.Recording(), key) != GhostResult::Ok) return false;
    selection_ = key;
    const auto& tape = player_.Recording();
    trail_.clear();
    trail_.reserve(tape.FrameCount());
    for (std::size_t i = 0; i < tape.FrameCount(); ++i)
    {
        const auto tick = *tape.TickAt(i);
        const auto pose = track_.Sample(tick);
        trail_.push_back({tick, pose ? std::optional{pose->position} : std::nullopt});
    }
    return true;
}

std::span<const ReplayLabSession::Actor> ReplayLabSession::Actors()
{
    if (player_.CheckpointTick() == cachedTick_) return actors_;
    cachedTick_ = player_.CheckpointTick();
    actors_.clear();
    const auto& world = *player_.World();
    std::unordered_map<ECS::EntityId, NetOwner> owners;
    if (const auto* frame = Frame())
        for (const auto& owner : frame->owners) owners.emplace(owner.key.id, owner);

    for (const auto& [id, transform] : world.WorldTransforms())
    {
        const auto handle = world.Resolve(id);
        if (!world.HasComponent<ECS::TransformComponent>(handle)) continue;
        const auto* state = world.GetComponent<ECS::EntityStateComponent>(handle);
        if (state && (!state->active || !state->visible)) continue;
        const auto& p = transform.position;
        if (!p.IsFinite()) continue;
        const auto owner = owners.find(id);
        const bool owned = owner != owners.end() && owner->second.key.version == handle.version;
        actors_.push_back({{id, handle.version}, p, owned ? owner->second.player : 0});
    }
    std::sort(actors_.begin(), actors_.end(), [](const Actor& a, const Actor& b) { return a.key.id < b.key.id; });
    return actors_;
}
} // namespace SagaSandbox
