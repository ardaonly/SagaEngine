// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEngine/Replay/WorldRecording.h"

#include <chrono>
#include <functional>

namespace SagaEngine::Replay
{
enum class PlaybackMode { Empty, Paused, Playing, Finished };
enum class PlaybackResult
{
    Ok, Empty, NotPlaying, OutOfRange, InvalidDelta, RestoreFailed, StepLimitReached, SimulationFailed
};

// Single-owner player for an independent ECS world. The recording is immutable
// while open. Treat the world and its handles as borrowed until the next move.
class WorldPlayback
{
public:
    // Advance the draft by one tick, using only the draft and tick-indexed data.
    // External effects cannot be rolled back. Do not re-enter the player.
    using SimulateTick = std::function<bool(ECS::WorldState&, std::uint32_t tick)>;

    WorldPlayback() = default;
    WorldPlayback(const WorldPlayback&) = delete;
    WorldPlayback& operator=(const WorldPlayback&) = delete;

    // Starts paused on the first snapshot. Move a recording in to avoid a copy.
    // Without a simulator the last recorded state is held across empty ticks.
    [[nodiscard]] PlaybackResult Open(WorldRecording recording, SimulateTick simulate = {},
                                      std::uint32_t maxStepsPerMove = 4096);
    [[nodiscard]] PlaybackResult Play();
    void Pause() noexcept;
    [[nodiscard]] PlaybackResult Stop();

    // Seek uses absolute ticks. Step moves by signed ticks and pauses.
    [[nodiscard]] PlaybackResult Seek(std::uint32_t tick);
    [[nodiscard]] PlaybackResult SeekCheckpoint(std::size_t index);
    [[nodiscard]] PlaybackResult Step(std::int32_t ticks);
    [[nodiscard]] PlaybackResult AdvanceTicks(std::uint64_t ticks);
    [[nodiscard]] PlaybackResult Advance(std::chrono::nanoseconds elapsed);

    [[nodiscard]] PlaybackMode Mode() const noexcept { return mode_; }
    [[nodiscard]] const ECS::WorldState* World() const noexcept { return world_ ? &*world_ : nullptr; }
    [[nodiscard]] const WorldRecording& Recording() const noexcept { return recording_; }
    [[nodiscard]] std::optional<std::uint32_t> Tick() const noexcept;
    // Fraction of the current tick for presentation between simulation updates.
    [[nodiscard]] double TickFraction() const noexcept;
    [[nodiscard]] std::optional<std::uint32_t> CheckpointTick() const noexcept;

private:
    [[nodiscard]] PlaybackResult MoveTo(std::uint32_t tick);

    WorldRecording recording_;
    std::optional<ECS::WorldState> world_;
    SimulateTick simulate_;
    std::uint32_t maxSteps_ = 0;
    std::uint32_t tick_ = 0;
    std::size_t checkpoint_ = 0;
    std::uint64_t fraction_ = 0; // billionths of a tick
    PlaybackMode mode_ = PlaybackMode::Empty;
};
} // namespace SagaEngine::Replay
