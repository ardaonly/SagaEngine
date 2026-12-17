// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/Replay/ReplayPreview.h"

#include "SagaEngine/ECS/Components/EntityStateComponent.h"
#include "SagaEngine/ECS/Components/TransformComponent.h"
#include "SagaEngine/ECS/StandardComponents.h"

#include <algorithm>
#include <utility>
#include <unordered_map>

namespace SagaEngine::Replay
{
WorldRecordResult ReplayPreview::Install(WorldRecording worlds, std::unique_ptr<MultiplayerRecording> network)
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

WorldRecordResult ReplayPreview::Load(const std::filesystem::path& path)
{
    ECS::EnsureStandardComponentsRegistered();
    if (path.extension() == ".saganet")
    {
        MultiplayerRecording net;
        const auto result = net.Load(path);
        return result == WorldRecordResult::Ok ? Open(std::move(net)) : result;
    }
    if (path.extension() != ".sagaworld") return WorldRecordResult::InvalidFormat;
    WorldRecording worlds;
    const auto result = worlds.Load(path);
    if (result != WorldRecordResult::Ok) return result;
    return Install(std::move(worlds), nullptr);
}

WorldRecordResult ReplayPreview::Open(MultiplayerRecording recording)
{
    if (!recording.Worlds().FrameCount()) return WorldRecordResult::Empty;
    auto worlds = recording.Worlds();
    return Install(std::move(worlds), std::make_unique<MultiplayerRecording>(std::move(recording)));
}

const NetCheckpoint* ReplayPreview::Frame() const noexcept
{
    return net_ ? net_->At(*player_.Tick()) : nullptr;
}

std::span<const NetEvent> ReplayPreview::Events() const noexcept
{
    return net_ ? net_->Events(0, UINT32_MAX) : std::span<const NetEvent>{};
}

bool ReplayPreview::SeekEvent(std::size_t index)
{
    const auto events = Events();
    if (index >= events.size() || player_.Seek(events[index].tick) != PlaybackResult::Ok) return false;
    player_.Pause();
    return true;
}

bool ReplayPreview::SeekNeighbor(bool forward)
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

bool ReplayPreview::Follow(ECS::EntityKey key)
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

std::span<const ReplayPreview::Actor> ReplayPreview::Actors()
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
} // namespace SagaEngine::Replay
