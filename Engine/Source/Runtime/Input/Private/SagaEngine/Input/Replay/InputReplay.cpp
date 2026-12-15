// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/Input/Replay/InputReplay.h"
#include "SagaEngine/Input/Diagnostics/InputDebugger.h"
#include "SagaEngine/Replay/Detail/RecordingIO.h"

#include <algorithm>
#include <array>
#include <limits>
#include <utility>

namespace SagaEngine::Input
{
const char* ReplayMessage(ReplayResult result) noexcept
{
    switch (result)
    {
    case ReplayResult::Ok: return "OK";
    case ReplayResult::Busy: return "Stop the current session first";
    case ReplayResult::Empty: return "No input recorded";
    case ReplayResult::InvalidRate: return "Invalid tick rate";
    case ReplayResult::LayoutMismatch: return "Different command layout";
    case ReplayResult::RateMismatch: return "Different simulation rate";
    case ReplayResult::LimitReached: return "Recording limit reached";
    case ReplayResult::InvalidFormat: return "Invalid replay file";
    case ReplayResult::UnsupportedVersion: return "Unsupported replay version";
    case ReplayResult::ChecksumMismatch: return "Replay checksum failed";
    case ReplayResult::InvalidCommand: return "Invalid input command";
    case ReplayResult::IoError: return "Replay file I/O failed";
    }
    return "Unknown replay error";
}

ReplayResult InputReplay::Compatible(const InputCommandStream& stream, uint32_t hz) const noexcept
{
    if (!stream.configured_ || layout_ != stream.LayoutId()) return ReplayResult::LayoutMismatch;
    return hz == hz_ ? ReplayResult::Ok : ReplayResult::RateMismatch;
}

ReplayResult InputReplay::Record(const InputCommandStream& stream, uint32_t hz, uint32_t maxTicks)
{
    if (mode_ != ReplayMode::Idle) return ReplayResult::Busy;
    if (!stream.configured_) return ReplayResult::LayoutMismatch;
    if (!Replay::Detail::ValidRate(hz)) return ReplayResult::InvalidRate;
    if (!maxTicks || maxTicks > kMaxTicks) return ReplayResult::LimitReached;
    commands_.clear();
    commands_.reserve(std::min(maxTicks, 4096u));
    layout_ = stream.LayoutId();
    hz_ = hz;
    limit_ = maxTicks;
    captureStatus_ = ReplayResult::Ok;
    mode_ = ReplayMode::Recording;
    return ReplayResult::Ok;
}

ReplayResult InputReplay::Play(const InputCommandStream& stream, uint32_t hz)
{
    if (mode_ == ReplayMode::Recording) return ReplayResult::Busy;
    if (commands_.empty()) return ReplayResult::Empty;
    const auto status = Compatible(stream, hz);
    if (status != ReplayResult::Ok) return status;
    Stop();
    mode_ = ReplayMode::Playing;
    return ReplayResult::Ok;
}

void InputReplay::Stop() noexcept
{
    cursor_ = 0;
    index_ = 0;
    step_ = false;
    mode_ = ReplayMode::Idle;
}

void InputReplay::Pause() noexcept
{
    if (mode_ == ReplayMode::Playing) mode_ = ReplayMode::Paused;
}

void InputReplay::Resume() noexcept
{
    if (mode_ == ReplayMode::Paused)
    {
        mode_ = ReplayMode::Playing;
        step_ = false;
    }
}

uint32_t InputReplay::Duration() const noexcept
{
    // Both capture and decode bound the duration to kMaxTicks.
    return static_cast<uint32_t>(Timeline().Duration());
}

bool InputReplay::Seek(uint32_t offset) noexcept
{
    if (mode_ == ReplayMode::Recording || mode_ == ReplayMode::Idle) return false;
    const auto index = Timeline().LowerBound(offset);
    if (!index) return false;
    index_ = *index;
    cursor_ = offset;
    step_ = false;
    if (mode_ == ReplayMode::Finished) mode_ = ReplayMode::Paused;
    return true;
}

bool InputReplay::Step() noexcept
{
    if (mode_ != ReplayMode::Paused || step_) return false;
    step_ = true;
    return true;
}

bool InputReplay::Active() const noexcept
{
    return mode_ == ReplayMode::Playing || step_;
}

const InputCommand* InputReplay::Current() const noexcept
{
    if (!Active() || index_ >= commands_.size()) return nullptr;
    const auto& command = commands_[index_];
    return Timeline().OffsetAt(index_) == cursor_ ? &command : nullptr;
}

void InputReplay::Advance() noexcept
{
    if (Current()) ++index_;
    step_ = false;
    if (++cursor_ < Duration()) return;
    if (loop_)
    {
        cursor_ = 0;
        index_ = 0;
    }
    else mode_ = ReplayMode::Finished;
}

std::optional<InputCommand> InputReplay::Next() noexcept
{
    if (!Active()) return std::nullopt;
    std::optional<InputCommand> result;
    if (const auto* command = Current()) result = *command;
    Advance();
    return result;
}

ReplayResult InputReplay::CheckAppend(const InputCommand& command) const noexcept
{
    if (!commands_.empty() && command.sequence != commands_.back().sequence + 1)
        return ReplayResult::InvalidCommand;
    const auto status = Timeline().CheckAppend(command.simulationTick, limit_);
    if (status == Replay::AppendStatus::OutOfOrder) return ReplayResult::InvalidCommand;
    if (status == Replay::AppendStatus::LimitReached) return ReplayResult::LimitReached;
    return ReplayResult::Ok;
}

QueueInputResult InputReplay::QueueTick(InputCommandStream& stream, uint32_t tick,
                                        uint64_t timeUs, uint32_t hz)
{
    if (mode_ == ReplayMode::Idle) return stream.QueueTick(tick, timeUs);
    const auto status = Compatible(stream, hz);
    if (mode_ == ReplayMode::Recording)
    {
        // Capture failures must never stall the player's network stream.
        InputCommand command{};
        const auto result = stream.QueueLive(tick, timeUs, &command);
        if (result != QueueInputResult::Queued) return result;
        captureStatus_ = status == ReplayResult::Ok ? CheckAppend(command) : status;
        if (captureStatus_ == ReplayResult::Ok)
        {
            commands_.push_back(command);
            if (Duration() == limit_) captureStatus_ = ReplayResult::LimitReached;
        }
        if (captureStatus_ != ReplayResult::Ok) Stop();
        return result;
    }

    stream.CancelInput();
    auto command = MakeInputCommand(stream.sequence_ + 1, tick, timeUs);
    auto* trace = InputTraceScope::Current();
    if (status != ReplayResult::Ok)
    {
        if (trace) trace->Command(TraceReason::Incompatible, command);
        return QueueInputResult::IncompatibleReplay;
    }
    command.flags = kRequestInputAck;
    if (const auto* source = Current())
    {
        command.buttons = source->buttons;
        command.moveX = source->moveX;
        command.moveY = source->moveY;
        command.lookX = source->lookX;
        command.lookY = source->lookY;
    }
    if (trace) trace->SetReplay(true);
    const auto result = stream.Enqueue(command);
    if (trace) trace->SetReplay(false);
    if (result == QueueInputResult::Queued && Active()) Advance();
    return result;
}

namespace
{
// Little-endian header followed by canonical InputCommand wire records and CRC-32.
constexpr std::array<uint8_t, 8> kMagic{'S','A','G','A','I','N','P','T'};
constexpr uint32_t kVersion = 1;
constexpr size_t kHeader = 32, kTrailer = 4;
constexpr size_t kStride = InputCommandSerializer::kWireSize;
constexpr size_t kMaxBytes = kHeader + InputReplay::kMaxTicks * kStride + kTrailer;

using Replay::Detail::Checksum;
using Replay::Detail::Get32;
using Replay::Detail::Put32;

bool ValidPayload(const InputCommand& cmd, const InputCommandLayout& layout, uint32_t mask)
{
    if (!cmd.sequence || cmd.flags != kRequestInputAck || (cmd.buttons & ~mask)) return false;
    if (layout.move.empty() && !layout.digitalMove && (cmd.moveX || cmd.moveY)) return false;
    if (layout.look.empty() && (cmd.lookX || cmd.lookY)) return false;
    const auto unit = [](int32_t v) { return v >= -kFixedScale && v <= kFixedScale; };
    if (!unit(cmd.moveX) || !unit(cmd.moveY) || !unit(cmd.lookX) || !unit(cmd.lookY)) return false;
    // Normalization happens in float before truncation. Near a cardinal direction
    // (1, 0.0001) rounds to unit length but its exact Q16.16 length exceeds one.
    constexpr double tolerance = 4.0 * std::numeric_limits<float>::epsilon();
    const double x = FloatFromFixed(cmd.moveX);
    const double y = FloatFromFixed(cmd.moveY);
    return x * x + y * y <= 1.0 + tolerance;
}
}

std::vector<uint8_t> InputReplay::Encode() const
{
    if (commands_.empty()) return {};
    std::vector<uint8_t> bytes(kHeader + commands_.size() * kStride + kTrailer);
    std::copy(kMagic.begin(), kMagic.end(), bytes.begin());
    Put32(bytes, 8, kVersion);
    Put32(bytes, 12, static_cast<uint32_t>(kStride));
    Put32(bytes, 16, hz_);
    Put32(bytes, 20, static_cast<uint32_t>(commands_.size()));
    Put32(bytes, 24, static_cast<uint32_t>(layout_));
    Put32(bytes, 28, static_cast<uint32_t>(layout_ >> 32));
    InputCommandSerializer::SerializeBatch(commands_, std::span(bytes).subspan(kHeader));
    Put32(bytes, bytes.size() - kTrailer, Checksum(std::span(bytes).first(bytes.size() - kTrailer)));
    return bytes;
}

ReplayResult InputReplay::Decode(std::span<const uint8_t> bytes, const InputCommandStream& stream, uint32_t hz)
{
    if (mode_ != ReplayMode::Idle) return ReplayResult::Busy;
    if (bytes.size() < kHeader + kTrailer || !std::equal(kMagic.begin(), kMagic.end(), bytes.begin()))
        return ReplayResult::InvalidFormat;
    if (Get32(bytes, 8) != kVersion || Get32(bytes, 12) != kStride) return ReplayResult::UnsupportedVersion;
    const auto count = Get32(bytes, 20);
    if (count > kMaxTicks) return ReplayResult::LimitReached;
    if (!count || bytes.size() != kHeader + count * kStride + kTrailer) return ReplayResult::InvalidFormat;
    if (Checksum(bytes.first(bytes.size() - kTrailer)) != Get32(bytes, bytes.size() - kTrailer))
        return ReplayResult::ChecksumMismatch;

    InputReplay candidate;
    candidate.hz_ = Get32(bytes, 16);
    if (!Replay::Detail::ValidRate(candidate.hz_)) return ReplayResult::InvalidRate;
    candidate.layout_ = Get32(bytes, 24) | (uint64_t{Get32(bytes, 28)} << 32);
    const auto status = candidate.Compatible(stream, hz);
    if (status != ReplayResult::Ok) return status;
    uint32_t mask = 0;
    for (const auto& binding : stream.layout_.buttons) mask |= binding.bit;
    auto& records = candidate.commands_;
    records.reserve(count);
    for (size_t i = 0; i < count; ++i)
    {
        const auto wire = bytes.subspan(kHeader + i * kStride, kStride);
        InputCommand cmd{};
        if (InputCommandSerializer::Deserialize(wire, cmd) != InputCommandSerializer::DeserializeResult::Ok ||
            wire[kStride - 2] || wire[kStride - 1] || !ValidPayload(cmd, stream.layout_, mask))
            return ReplayResult::InvalidCommand;
        const auto append = candidate.CheckAppend(cmd);
        if (append != ReplayResult::Ok) return append;
        records.push_back(cmd);
    }
    candidate.loop_ = loop_;
    *this = std::move(candidate);
    return ReplayResult::Ok;
}

ReplayResult InputReplay::Save(const std::filesystem::path& file) const
{
    if (commands_.empty()) return ReplayResult::Empty;
    return Replay::Detail::WriteRecording(file, Encode()) ? ReplayResult::Ok : ReplayResult::IoError;
}

ReplayResult InputReplay::Load(const std::filesystem::path& file, const InputCommandStream& stream, uint32_t hz)
{
    if (mode_ != ReplayMode::Idle) return ReplayResult::Busy;
    std::vector<uint8_t> bytes;
    const auto read = Replay::Detail::ReadRecording(file, kMaxBytes, bytes);
    if (read == Replay::Detail::ReadResult::TooLarge) return ReplayResult::LimitReached;
    if (read != Replay::Detail::ReadResult::Ok) return ReplayResult::IoError;
    return Decode(bytes, stream, hz);
}
} // namespace SagaEngine::Input
