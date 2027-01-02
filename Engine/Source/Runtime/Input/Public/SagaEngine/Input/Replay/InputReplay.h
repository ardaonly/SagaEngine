// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEngine/Input/Networking/InputCommandStream.h"
#include "SagaEngine/Replay/SparseTimeline.h"

#include <filesystem>
#include <optional>

namespace SagaEngine::Input
{
enum class ReplayMode { Idle, Recording, Playing, Paused, Finished };
enum class ReplayResult
{
    Ok, Busy, Empty, InvalidRate, LayoutMismatch, RateMismatch, LimitReached,
    InvalidFormat, UnsupportedVersion, ChecksumMismatch, InvalidCommand, IoError
};

[[nodiscard]] const char* ReplayMessage(ReplayResult result) noexcept;

[[nodiscard]] constexpr uint32_t SimulationTickOf(const InputCommand& command) noexcept
{
    return command.simulationTick;
}

// Single owner, one call per simulation tick. Only resolved commands are captured.
// Seek changes the input cursor. Restoring world state is the caller's responsibility.
class InputReplay
{
public:
    using CommandTimeline = Replay::SparseTimeline<InputCommand, &SimulationTickOf>;
    static constexpr uint32_t kMaxTicks = 1'000'000;
    [[nodiscard]] ReplayResult Record(const InputCommandStream& stream, uint32_t hz,
                                      uint32_t maxTicks = kMaxTicks);
    [[nodiscard]] ReplayResult Play(const InputCommandStream& stream, uint32_t hz);
    void Stop() noexcept;
    void Pause() noexcept;
    void Resume() noexcept;
    [[nodiscard]] bool Seek(uint32_t offset) noexcept;
    [[nodiscard]] bool Step() noexcept;
    void SetLoop(bool loop) noexcept { loop_ = loop; }

    // Offline playback preserves the original wire bytes. Empty ticks have no command.
    [[nodiscard]] std::optional<InputCommand> Next() noexcept;
    // Local simulation uses fresh sequence, tick and time. A full queue never skips input.
    [[nodiscard]] QueueInputResult QueueTick(InputCommandStream& stream, uint32_t tick,
                                             uint64_t timeUs, uint32_t hz);

    [[nodiscard]] std::vector<uint8_t> Encode() const;
    [[nodiscard]] ReplayResult Decode(std::span<const uint8_t> bytes,
                                      const InputCommandStream& stream, uint32_t hz);
    [[nodiscard]] ReplayResult Save(const std::filesystem::path& file) const;
    [[nodiscard]] ReplayResult Load(const std::filesystem::path& file,
                                    const InputCommandStream& stream, uint32_t hz);

    [[nodiscard]] ReplayMode Mode() const noexcept { return mode_; }
    [[nodiscard]] ReplayResult CaptureStatus() const noexcept { return captureStatus_; }
    [[nodiscard]] uint64_t LayoutId() const noexcept { return layout_; }
    [[nodiscard]] uint32_t Rate() const noexcept { return hz_; }
    [[nodiscard]] uint32_t Cursor() const noexcept { return cursor_; }
    [[nodiscard]] uint32_t Duration() const noexcept;
    [[nodiscard]] CommandTimeline Timeline() const & noexcept { return CommandTimeline{Commands()}; }
    CommandTimeline Timeline() const && = delete;
    [[nodiscard]] std::span<const InputCommand> Commands() const noexcept { return commands_; }

private:
    [[nodiscard]] ReplayResult Compatible(const InputCommandStream&, uint32_t hz) const noexcept;
    [[nodiscard]] ReplayResult CheckAppend(const InputCommand& command) const noexcept;
    [[nodiscard]] bool Active() const noexcept;
    [[nodiscard]] const InputCommand* Current() const noexcept;
    void Advance() noexcept;

    std::vector<InputCommand> commands_;
    uint64_t layout_ = 0;
    uint32_t hz_ = 0, limit_ = kMaxTicks, cursor_ = 0;
    size_t index_ = 0;
    ReplayMode mode_ = ReplayMode::Idle;
    ReplayResult captureStatus_ = ReplayResult::Ok;
    bool loop_ = false, step_ = false;
};
} // namespace SagaEngine::Input
