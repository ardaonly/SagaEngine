// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEngine/ECS/WorldState.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <vector>

namespace SagaEngine::Replay
{
enum class WorldRecordResult
{
    Ok, Empty, InvalidRate, OutOfOrder, LimitReached, InvalidFormat,
    UnsupportedVersion, ChecksumMismatch, InvalidWorld, IoError
};

// Full, sparse ECS snapshots from a single simulation clock. Capture at a
// quiescent tick boundary. Files contain raw ECS data for trusted, compatible
// builds with the same component registrations and memory layouts.
class WorldRecording
{
public:
    static constexpr std::size_t kMaxFrames = 4096;
    static constexpr std::size_t kMaxBytes = 64 * 1024 * 1024;

    explicit WorldRecording(std::uint32_t tickRate = 60) noexcept : rate_(tickRate) {}

    [[nodiscard]] WorldRecordResult Capture(std::uint32_t tick, const ECS::WorldState& world);
    // Restore an exact absolute tick into a new world. Resolve IDs again in
    // that world. No live handles, observers or external systems are rewound.
    [[nodiscard]] std::optional<ECS::WorldState> Restore(std::uint32_t tick) const;
    // Every full snapshot is a checkpoint. Ticks outside the recording have no index.
    [[nodiscard]] std::optional<std::size_t> CheckpointAtOrBefore(std::uint32_t tick) const noexcept;
    [[nodiscard]] std::optional<ECS::WorldState> RestoreCheckpoint(std::size_t index) const;
    [[nodiscard]] std::uint32_t Rate() const noexcept { return rate_; }
    [[nodiscard]] std::size_t FrameCount() const noexcept { return frames_.size(); }
    [[nodiscard]] std::optional<std::uint32_t> TickAt(std::size_t index) const noexcept;
    [[nodiscard]] std::uint64_t Duration() const noexcept;
    void Clear() noexcept;

    [[nodiscard]] std::vector<std::uint8_t> Encode() const;
    // A failed load or decode leaves all previous frames and the rate intact.
    [[nodiscard]] WorldRecordResult Decode(std::span<const std::uint8_t> bytes);
    [[nodiscard]] WorldRecordResult Save(const std::filesystem::path& file) const;
    [[nodiscard]] WorldRecordResult Load(const std::filesystem::path& file);

private:
    struct Frame
    {
        std::uint32_t tick;
        std::vector<std::uint8_t> bytes;
    };

    [[nodiscard]] WorldRecordResult CheckTick(std::uint32_t tick) const noexcept;

    std::uint32_t rate_;
    std::size_t payloadBytes_ = 0;
    std::vector<Frame> frames_;
};
} // namespace SagaEngine::Replay
