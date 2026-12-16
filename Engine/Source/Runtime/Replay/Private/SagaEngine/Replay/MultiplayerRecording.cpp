// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/Replay/MultiplayerRecording.h"

#include "SagaEngine/Replay/Detail/RecordingIO.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <utility>

namespace SagaEngine::Replay
{
namespace
{
using Result = WorldRecordResult;
using Bytes = std::vector<std::uint8_t>;
using View = std::span<const std::uint8_t>;
constexpr std::array<std::uint8_t, 8> Magic{'S','A','G','A','N','E','T','R'};
constexpr std::size_t Header = 16, Trailer = 4, EventSize = 32;
constexpr std::size_t MaxFile = Header + WorldRecording::kMaxBytes + MultiplayerRecording::kMaxMetadata + Trailer;
constexpr std::uint32_t Version = 1, MaxString = 65535, MaxItems = 65536;

// Fixed-width little endian. Strings are byte counted, never nul terminated.
struct Writer
{
    Bytes data;
    void Word(std::uint32_t value)
    {
        const auto at = data.size();
        data.resize(at + 4);
        Detail::Put32(data, at, value);
    }
    void Wide(std::uint64_t value)
    {
        Word(static_cast<std::uint32_t>(value));
        Word(static_cast<std::uint32_t>(value >> 32));
    }
    void Text(const std::string& value)
    {
        Word(static_cast<std::uint32_t>(value.size()));
        data.insert(data.end(), value.begin(), value.end());
    }
};

struct Invalid {};
struct Reader
{
    View rest;
    std::uint32_t Word(std::uint32_t limit = UINT32_MAX)
    {
        if (rest.size() < 4) throw Invalid{};
        const auto n = Detail::Get32(rest, 0);
        if (n > limit) throw Invalid{};
        rest = rest.subspan(4);
        return n;
    }
    std::uint64_t Wide()
    {
        const auto low = Word();
        return low | (std::uint64_t{Word()} << 32);
    }
    std::string Text()
    {
        const auto n = Word(MaxString);
        if (n > rest.size()) throw Invalid{};
        std::string value(reinterpret_cast<const char*>(rest.data()), n);
        rest = rest.subspan(n);
        return value;
    }
};

bool Valid(const NetEvent& e)
{
    if (e.kind == NetEventKind::Received || e.kind == NetEventKind::Sent)
        return !e.entity && e.channel < 1024 && e.bytes <= 1100;
    if (e.channel || e.bytes || e.reliable) return false;
    if (e.kind == NetEventKind::OwnerChanged) return e.entity != 0;
    if (e.entity) return false;
    if (e.kind == NetEventKind::Disconnected) return true;
    return (e.kind == NetEventKind::Joined || e.kind == NetEventKind::Left) && e.peer;
}

// Size on disk, used to bound capture before serializing another world.
std::optional<std::size_t> Measure(const NetCheckpoint& frame)
{
    if (frame.players.size() > 64 || frame.owners.size() > MaxItems || frame.state.size() > MaxItems)
        return std::nullopt;
    for (auto it = frame.players.begin(); it != frame.players.end(); ++it)
        if (!*it || std::find(frame.players.begin(), it, *it) != it) return std::nullopt;
    std::size_t size = 16 + 4 * frame.players.size() + 20 * frame.owners.size();
    for (const auto& owner : frame.owners)
        if (!owner.entity || !owner.player || owner.key.id == ECS::INVALID_ENTITY_ID) return std::nullopt;
    for (const auto& item : frame.state)
    {
        if (!item.entity || item.behavior.size() > MaxString || item.key.size() > MaxString) return std::nullopt;
        size += 20 + item.behavior.size() + item.key.size();
        if (const auto* text = std::get_if<std::string>(&item.value))
        {
            if (text->size() > MaxString) return std::nullopt;
            size += 4 + text->size();
        }
        else if (const auto* number = std::get_if<double>(&item.value))
        {
            if (!std::isfinite(*number)) return std::nullopt;
            size += 8;
        }
        else size += 4;
    }
    return size;
}

void WriteFrame(Writer& out, const NetCheckpoint& frame)
{
    out.Word(frame.localPlayer);
    out.Word(static_cast<std::uint32_t>(frame.players.size()));
    for (auto id : frame.players) out.Word(id);
    out.Word(static_cast<std::uint32_t>(frame.owners.size()));
    for (const auto& owner : frame.owners)
    {
        out.Wide(owner.entity);
        out.Word(owner.key.id);
        out.Word(owner.key.version);
        out.Word(owner.player);
    }
    out.Word(static_cast<std::uint32_t>(frame.state.size()));
    for (const auto& item : frame.state)
    {
        out.Wide(item.entity);
        out.Text(item.behavior);
        out.Text(item.key);
        out.Word(static_cast<std::uint32_t>(item.value.index()));
        switch (item.value.index())
        {
        case 0: out.Word(std::get<bool>(item.value)); break;
        case 1: out.Word(std::bit_cast<std::uint32_t>(std::get<std::int32_t>(item.value))); break;
        case 2: out.Wide(std::bit_cast<std::uint64_t>(std::get<double>(item.value))); break;
        case 3: out.Text(std::get<std::string>(item.value)); break;
        }
    }
}

NetCheckpoint ReadFrame(Reader& in)
{
    NetCheckpoint frame;
    frame.localPlayer = in.Word();
    for (auto n = in.Word(64); n; --n) frame.players.push_back(in.Word());
    for (auto n = in.Word(MaxItems); n; --n)
        frame.owners.push_back({in.Wide(), {in.Word(), static_cast<std::uint16_t>(in.Word(UINT16_MAX))}, in.Word()});
    for (auto n = in.Word(MaxItems); n; --n)
    {
        NetValue item{in.Wide(), in.Text(), in.Text(), {}};
        switch (in.Word(3))
        {
        case 0: item.value = (in.Word(1) != 0); break;
        case 1: item.value = std::bit_cast<std::int32_t>(in.Word()); break;
        case 2: item.value = std::bit_cast<double>(in.Wide()); break;
        case 3: item.value = in.Text(); break;
        }
        frame.state.push_back(std::move(item));
    }
    if (!Measure(frame)) throw Invalid{};
    return frame;
}
} // namespace

MultiplayerRecording::MultiplayerRecording(std::string gameIdentity, std::uint32_t rate)
    : gameIdentity_(std::move(gameIdentity)), worlds_(rate), metadataBytes_(8 + gameIdentity_.size())
{
}

WorldRecordResult MultiplayerRecording::Capture(std::uint32_t tick, const ECS::WorldState& world,
    NetCheckpoint frame, std::span<const NetEvent> events)
{
    const auto size = Measure(frame);
    if (!size || gameIdentity_.empty() || gameIdentity_.size() > MaxString ||
        (!frames_.empty() && frame.localPlayer != frames_.front().localPlayer))
        return Result::InvalidFormat;
    if (events.size() > kMaxEvents - events_.size()) return Result::LimitReached;
    const auto total = metadataBytes_ + *size + EventSize * events.size();
    if (total > kMaxMetadata) return Result::LimitReached;
    const auto previous = frames_.empty() ? std::nullopt : worlds_.TickAt(frames_.size() - 1);
    auto lower = previous.value_or(tick);
    for (const auto& e : events)
    {
        if (!Valid(e)) return Result::InvalidFormat;
        if (e.tick < lower || e.tick > tick || previous == e.tick) return Result::OutOfOrder;
        lower = e.tick;
    }
    for (const auto& owner : frame.owners)
    {
        const auto handle = world.Resolve(owner.key.id);
        if (!handle.IsValid() || handle.version != owner.key.version) return Result::InvalidWorld;
    }
    const auto status = worlds_.Capture(tick, world);
    if (status != Result::Ok) return status;
    frames_.push_back(std::move(frame));
    events_.insert(events_.end(), events.begin(), events.end());
    metadataBytes_ = total;
    return Result::Ok;
}

const NetCheckpoint* MultiplayerRecording::At(std::uint32_t tick) const noexcept
{
    const auto index = worlds_.CheckpointAtOrBefore(tick);
    return index ? &frames_[*index] : nullptr;
}

std::span<const NetEvent> MultiplayerRecording::Events(std::uint32_t first, std::uint32_t last) const noexcept
{
    if (last < first) return {};
    const auto start = std::lower_bound(events_.begin(), events_.end(), first,
        [](const NetEvent& e, std::uint32_t tick) { return e.tick < tick; });
    const auto end = std::upper_bound(start, events_.end(), last,
        [](std::uint32_t tick, const NetEvent& e) { return tick < e.tick; });
    return {start, end};
}

Bytes MultiplayerRecording::Encode() const
{
    if (frames_.empty()) return {};
    const auto world = worlds_.Encode();
    Writer out;
    out.data.reserve(Header + world.size() + metadataBytes_ + Trailer);
    out.data.insert(out.data.end(), Magic.begin(), Magic.end());
    out.Word(Version);
    out.Word(static_cast<std::uint32_t>(world.size()));
    out.data.insert(out.data.end(), world.begin(), world.end());
    out.Text(gameIdentity_);
    for (const auto& frame : frames_) WriteFrame(out, frame);
    out.Word(static_cast<std::uint32_t>(events_.size()));
    for (const auto& e : events_)
    {
        out.Word(e.tick);
        out.Word(static_cast<std::uint32_t>(e.kind));
        out.Word(e.peer);
        out.Wide(e.entity);
        out.Word(e.channel);
        out.Word(e.bytes);
        out.Word(e.reliable);
    }
    out.Word(Detail::Checksum(out.data));
    return std::move(out.data);
}

WorldRecordResult MultiplayerRecording::Decode(View bytes)
{
    if (bytes.size() > MaxFile) return Result::LimitReached;
    if (bytes.size() < Header + Trailer || !std::equal(Magic.begin(), Magic.end(), bytes.begin()))
        return Result::InvalidFormat;
    if (Detail::Get32(bytes, 8) != Version) return Result::UnsupportedVersion;
    const auto end = bytes.size() - Trailer;
    if (Detail::Get32(bytes, end) != Detail::Checksum(bytes.first(end))) return Result::ChecksumMismatch;
    const auto length = Detail::Get32(bytes, 12);
    if (length > end - Header) return Result::InvalidFormat;
    Reader in{bytes.subspan(Header + length, end - Header - length)};
    if (in.rest.size() > kMaxMetadata) return Result::LimitReached;
    MultiplayerRecording next;
    const auto status = next.worlds_.Decode(bytes.subspan(Header, length));
    if (status != Result::Ok) return status;
    next.metadataBytes_ = in.rest.size();
    try
    {
        next.gameIdentity_ = in.Text();
        if (next.gameIdentity_.empty()) return Result::InvalidFormat;
        const auto count = next.worlds_.FrameCount();
        for (std::size_t i = 0; i < count; ++i)
        {
            auto frame = ReadFrame(in);
            if (i && frame.localPlayer != next.frames_.front().localPlayer) return Result::InvalidFormat;
            next.frames_.push_back(std::move(frame));
        }
        auto tick = *next.worlds_.TickAt(0);
        const auto last = *next.worlds_.TickAt(count - 1);
        const auto events = in.Word(kMaxEvents);
        if (events * EventSize != in.rest.size()) return Result::InvalidFormat;
        for (std::uint32_t i = 0; i < events; ++i)
        {
            NetEvent e{in.Word(), static_cast<NetEventKind>(in.Word()), in.Word(), in.Wide(),
                       in.Word(), in.Word(), in.Word(1) != 0};
            if (!Valid(e) || e.tick < tick || e.tick > last) return Result::InvalidFormat;
            next.events_.push_back(e);
            tick = e.tick;
        }
    }
    catch (Invalid) { return Result::InvalidFormat; }
    *this = std::move(next);
    return Result::Ok;
}

WorldRecordResult MultiplayerRecording::Save(const std::filesystem::path& path) const
{
    if (frames_.empty()) return Result::Empty;
    return Detail::WriteRecording(path, Encode(), false) ? Result::Ok : Result::IoError;
}

WorldRecordResult MultiplayerRecording::Load(const std::filesystem::path& path)
{
    Bytes data;
    const auto result = Detail::ReadRecording(path, MaxFile, data);
    if (result == Detail::ReadResult::TooLarge) return Result::LimitReached;
    if (result != Detail::ReadResult::Ok) return Result::IoError;
    return Decode(data);
}
} // namespace SagaEngine::Replay
