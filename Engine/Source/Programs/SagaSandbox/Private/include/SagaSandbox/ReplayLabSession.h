// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEngine/Replay/Ghost.h"
#include "SagaEngine/Replay/MultiplayerRecording.h"
#include "SagaEngine/Replay/WorldPlayback.h"

#include <memory>

namespace SagaSandbox
{
// Owns a preview world. No live simulation, network or script callbacks.
class ReplayLabSession
{
public:
    struct Actor
    {
        SagaEngine::ECS::EntityKey key;
        SagaEngine::Math::Vec3 position;
        std::uint32_t owner;
    };

    struct TrailSample
    {
        std::uint32_t tick;
        std::optional<SagaEngine::Math::Vec3> position;
    };

    [[nodiscard]] SagaEngine::Replay::WorldRecordResult OpenDemo();
    [[nodiscard]] SagaEngine::Replay::WorldRecordResult Load(const std::filesystem::path& path);
    [[nodiscard]] SagaEngine::Replay::WorldPlayback& Player() noexcept { return player_; }
    [[nodiscard]] const SagaEngine::Replay::MultiplayerRecording* Network() const noexcept { return net_.get(); }
    [[nodiscard]] const SagaEngine::Replay::NetCheckpoint* Frame() const noexcept;
    [[nodiscard]] std::span<const SagaEngine::Replay::NetEvent> Events() const noexcept;
    [[nodiscard]] bool SeekEvent(std::size_t index);
    [[nodiscard]] bool SeekNeighbor(bool forward);

    // The player can replace its world during a seek. Cache values, never handles.
    [[nodiscard]] std::span<const Actor> Actors();
    [[nodiscard]] bool Follow(SagaEngine::ECS::EntityKey key);
    [[nodiscard]] SagaEngine::ECS::EntityKey Selection() const noexcept { return selection_; }
    [[nodiscard]] std::span<const TrailSample> Trail() const noexcept { return trail_; }
    [[nodiscard]] const SagaEngine::Replay::GhostTrack& Track() const noexcept { return track_; }

private:
    SagaEngine::Replay::WorldRecordResult Install(SagaEngine::Replay::WorldRecording worlds,
        std::unique_ptr<SagaEngine::Replay::MultiplayerRecording> network);
    SagaEngine::Replay::WorldPlayback player_;
    std::unique_ptr<SagaEngine::Replay::MultiplayerRecording> net_;
    SagaEngine::ECS::EntityKey selection_;
    SagaEngine::Replay::GhostTrack track_;
    std::optional<std::uint32_t> cachedTick_;
    std::vector<Actor> actors_;
    std::vector<TrailSample> trail_;
};
} // namespace SagaSandbox
