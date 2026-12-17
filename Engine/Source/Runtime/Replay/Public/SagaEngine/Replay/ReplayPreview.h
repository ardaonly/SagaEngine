// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEngine/Replay/Ghost.h"
#include "SagaEngine/Replay/MultiplayerRecording.h"
#include "SagaEngine/Replay/WorldPlayback.h"

#include <memory>
#include <optional>
#include <vector>

namespace SagaEngine::Replay
{
// Owns a preview world. No live simulation, network or script callbacks.
class ReplayPreview
{
public:
    struct Actor
    {
        ECS::EntityKey key;
        Math::Vec3 position;
        std::uint32_t owner;
    };

    struct TrailSample
    {
        std::uint32_t tick;
        std::optional<Math::Vec3> position;
    };

    [[nodiscard]] WorldRecordResult Open(MultiplayerRecording recording);
    [[nodiscard]] WorldRecordResult Load(const std::filesystem::path& path);
    [[nodiscard]] WorldPlayback& Player() noexcept { return player_; }
    [[nodiscard]] const MultiplayerRecording* Network() const noexcept { return net_.get(); }
    [[nodiscard]] const NetCheckpoint* Frame() const noexcept;
    [[nodiscard]] std::span<const NetEvent> Events() const noexcept;
    [[nodiscard]] bool SeekEvent(std::size_t index);
    [[nodiscard]] bool SeekNeighbor(bool forward);

    // The player can replace its world during a seek. Cache values, never handles.
    [[nodiscard]] std::span<const Actor> Actors();
    [[nodiscard]] bool Follow(ECS::EntityKey key);
    [[nodiscard]] ECS::EntityKey Selection() const noexcept { return selection_; }
    [[nodiscard]] std::span<const TrailSample> Trail() const noexcept { return trail_; }
    [[nodiscard]] const GhostTrack& Track() const noexcept { return track_; }

private:
    WorldRecordResult Install(WorldRecording worlds,
        std::unique_ptr<MultiplayerRecording> network);
    WorldPlayback player_;
    std::unique_ptr<MultiplayerRecording> net_;
    ECS::EntityKey selection_;
    GhostTrack track_;
    std::optional<std::uint32_t> cachedTick_;
    std::vector<Actor> actors_;
    std::vector<TrailSample> trail_;
};
} // namespace SagaEngine::Replay
