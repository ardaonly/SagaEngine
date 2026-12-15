// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/Replay/WorldRecording.h"

#include "SagaEngine/Replay/Detail/RecordingIO.h"
#include "SagaEngine/Replay/SparseTimeline.h"

#include <algorithm>
#include <array>
#include <stdexcept>
#include <utility>

namespace SagaEngine::Replay
{
namespace
{
using Result = WorldRecordResult;
using Detail::Get32;
using Detail::Put32;

// SAGAWREC | version, rate, count | (absolute tick, length, ECS bytes)* | CRC-32
constexpr std::array<std::uint8_t, 8> Magic{'S','A','G','A','W','R','E','C'};
constexpr std::uint32_t Version = 1;
constexpr std::size_t Header = 20, FrameHeader = 8, Trailer = 4;

std::optional<ECS::WorldState> ReadWorld(std::span<const std::uint8_t> bytes)
{
    try
    {
        return ECS::WorldState::Deserialize(bytes);
    }
    catch (const std::runtime_error&)
    {
        return std::nullopt;
    }
}
} // namespace

WorldRecordResult WorldRecording::CheckTick(std::uint32_t tick) const noexcept
{
    if (!Detail::ValidRate(rate_)) return Result::InvalidRate;
    if (frames_.size() >= kMaxFrames) return Result::LimitReached;
    const SparseTimeline<Frame, &Frame::tick> track{frames_};
    const auto status = track.CheckAppend(tick, std::uint64_t{1} << 32);
    if (status == AppendStatus::OutOfOrder) return Result::OutOfOrder;
    if (status == AppendStatus::LimitReached) return Result::LimitReached;
    return Result::Ok;
}

WorldRecordResult WorldRecording::Capture(std::uint32_t tick, const ECS::WorldState& world)
{
    const auto status = CheckTick(tick);
    if (status != Result::Ok) return status;
    auto bytes = world.Serialize();
    const auto used = frames_.empty() ? 0 : payloadBytes_;
    const auto overhead = Header + (frames_.size() + 1) * FrameHeader + Trailer;
    if (used > kMaxBytes - overhead || bytes.size() > kMaxBytes - overhead - used)
        return Result::LimitReached;
    frames_.push_back({tick, std::move(bytes)});
    payloadBytes_ = used + frames_.back().bytes.size();
    return Result::Ok;
}

std::optional<ECS::WorldState> WorldRecording::Restore(std::uint32_t tick) const
{
    const auto index = CheckpointAtOrBefore(tick);
    if (!index || frames_[*index].tick != tick) return std::nullopt;
    return RestoreCheckpoint(*index);
}

std::optional<std::size_t> WorldRecording::CheckpointAtOrBefore(std::uint32_t tick) const noexcept
{
    if (frames_.empty() || tick < frames_.front().tick) return std::nullopt;
    const SparseTimeline<Frame, &Frame::tick> track{frames_};
    return track.AtOrBefore(tick - frames_.front().tick);
}

std::optional<ECS::WorldState> WorldRecording::RestoreCheckpoint(std::size_t index) const
{
    if (index >= frames_.size()) return std::nullopt;
    return ReadWorld(frames_[index].bytes);
}

std::optional<std::uint32_t> WorldRecording::TickAt(std::size_t index) const noexcept
{
    if (index >= frames_.size()) return std::nullopt;
    return frames_[index].tick;
}

std::uint64_t WorldRecording::Duration() const noexcept
{
    return SparseTimeline<Frame, &Frame::tick>{frames_}.Duration();
}

void WorldRecording::Clear() noexcept
{
    frames_.clear();
    payloadBytes_ = 0;
}

std::vector<std::uint8_t> WorldRecording::Encode() const
{
    if (frames_.empty()) return {};
    std::vector<std::uint8_t> bytes(Header + frames_.size() * FrameHeader + payloadBytes_ + Trailer);
    std::copy(Magic.begin(), Magic.end(), bytes.begin());
    Put32(bytes, 8, Version);
    Put32(bytes, 12, rate_);
    Put32(bytes, 16, static_cast<std::uint32_t>(frames_.size()));
    std::size_t pos = Header;
    for (const auto& frame : frames_)
    {
        Put32(bytes, pos, frame.tick);
        Put32(bytes, pos + 4, static_cast<std::uint32_t>(frame.bytes.size()));
        pos += FrameHeader;
        std::copy(frame.bytes.begin(), frame.bytes.end(), bytes.data() + pos);
        pos += frame.bytes.size();
    }
    Put32(bytes, pos, Detail::Checksum(std::span(bytes).first(pos)));
    return bytes;
}

WorldRecordResult WorldRecording::Decode(std::span<const std::uint8_t> bytes)
{
    if (bytes.size() > kMaxBytes) return Result::LimitReached;
    if (bytes.size() < Header + Trailer || !std::equal(Magic.begin(), Magic.end(), bytes.begin()))
        return Result::InvalidFormat;
    if (Get32(bytes, 8) != Version) return Result::UnsupportedVersion;
    const auto end = bytes.size() - Trailer;
    if (Get32(bytes, end) != Detail::Checksum(bytes.first(end))) return Result::ChecksumMismatch;

    WorldRecording candidate(Get32(bytes, 12));
    const auto count = Get32(bytes, 16);
    if (count > kMaxFrames) return Result::LimitReached;
    if (!count || count > (end - Header) / FrameHeader) return Result::InvalidFormat;
    candidate.frames_.reserve(count);
    std::size_t pos = Header;
    for (std::uint32_t i = 0; i < count; ++i)
    {
        if (end - pos < FrameHeader) return Result::InvalidFormat;
        const auto tick = Get32(bytes, pos);
        const auto length = Get32(bytes, pos + 4);
        pos += FrameHeader;
        if (!length || length > end - pos) return Result::InvalidFormat;
        const auto status = candidate.CheckTick(tick);
        if (status != Result::Ok) return status;
        const auto payload = bytes.subspan(pos, length);
        if (!ReadWorld(payload)) return Result::InvalidWorld;
        candidate.frames_.push_back({tick, {payload.begin(), payload.end()}});
        candidate.payloadBytes_ += length;
        pos += length;
    }
    if (pos != end) return Result::InvalidFormat;
    *this = std::move(candidate);
    return Result::Ok;
}

WorldRecordResult WorldRecording::Save(const std::filesystem::path& file) const
{
    if (frames_.empty()) return Result::Empty;
    return Detail::WriteRecording(file, Encode()) ? Result::Ok : Result::IoError;
}

WorldRecordResult WorldRecording::Load(const std::filesystem::path& file)
{
    std::vector<std::uint8_t> bytes;
    const auto read = Detail::ReadRecording(file, kMaxBytes, bytes);
    if (read == Detail::ReadResult::TooLarge) return Result::LimitReached;
    if (read != Detail::ReadResult::Ok) return Result::IoError;
    return Decode(bytes);
}
} // namespace SagaEngine::Replay
