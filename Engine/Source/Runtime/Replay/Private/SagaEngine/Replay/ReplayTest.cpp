// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/Replay/ReplayTest.h"

#include "SagaEngine/ECS/Components/EntityStateComponent.h"
#include "SagaEngine/ECS/Components/TransformComponent.h"
#include "SagaEngine/Replay/Detail/RecordingIO.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>

namespace SagaEngine::Replay
{
namespace
{
using Result = WorldRecordResult;
using Status = ReplayTestStatus;
using Detail::Get32;
using Detail::Put32;

// SAGATEST | version | first client tick | tolerance (binary64) | SAGANETR | CRC-32
constexpr std::array<std::uint8_t, 8> Magic{'S','A','G','A','T','E','S','T'};
constexpr std::size_t Header = 24, Trailer = 4;
constexpr std::size_t MaxBytes = Header + WorldRecording::kMaxBytes +
    MultiplayerRecording::kMaxMetadata + 20 + Trailer;

bool Exact(const WorldRecording& worlds, std::uint32_t tick)
{
    const auto index = worlds.CheckpointAtOrBefore(tick);
    return index && worlds.TickAt(*index) == tick;
}

// Only persist fields the comparator can inspect. Keep stable scene handles,
// remap process-local ECS keys and exclude traffic and unrelated components.
Result CaptureExpected(MultiplayerRecording& expected, const MultiplayerRecording& server,
                       std::uint32_t tick)
{
    auto frame = *server.At(tick);
    ECS::WorldState projected;
    if (!frame.owners.empty())
    {
        const auto source = server.Worlds().Restore(tick);
        if (!source) return Result::InvalidWorld;
        for (auto& owner : frame.owners)
        {
            const auto original = source->Resolve(owner.key.id);
            if (!original.IsValid() || original.version != owner.key.version) return Result::InvalidWorld;
            const auto copy = projected.CreateEntity();
            if (const auto* transform = source->GetComponent<ECS::TransformComponent>(original))
                projected.AddComponent<ECS::TransformComponent>(copy).transform = transform->transform;
            if (const auto* state = source->GetComponent<ECS::EntityStateComponent>(original))
            {
                auto& flags = projected.AddComponent<ECS::EntityStateComponent>(copy);
                flags.active = state->active;
                flags.visible = state->visible;
            }
            owner.key = {copy.id, copy.version};
        }
    }
    return expected.Capture(tick, projected, std::move(frame));
}

bool ClientTick(std::uint32_t firstServer, std::uint32_t firstClient, std::uint32_t tick,
                std::uint32_t& result)
{
    const auto mapped = std::int64_t{tick} - firstServer + firstClient;
    if (mapped < 0 || mapped > UINT32_MAX) return false;
    result = static_cast<std::uint32_t>(mapped);
    return true;
}
} // namespace

WorldRecordResult ExportReplayTest(const std::filesystem::path& file, const MultiplayerRecording& a,
    const MultiplayerRecording& b, ReplayAlignment alignment, std::optional<std::uint32_t> onlyTickA)
{
    // Validate the pair, including duplicate identities, before publishing a case.
    if (CompareRecordings(a, b, alignment).status != ComparisonStatus::Ok)
        return Result::InvalidFormat;
    const bool reverse = a.At(*a.Worlds().TickAt(0))->localPlayer != 0;
    const auto& server = reverse ? b : a;
    const auto& client = reverse ? a : b;
    const auto anchorServer = reverse ? alignment.tickB : alignment.tickA;
    const auto anchorClient = reverse ? alignment.tickA : alignment.tickB;
    MultiplayerRecording expected(server.GameIdentity(), server.Worlds().Rate());
    std::optional<std::uint32_t> start;
    for (std::size_t i = 0; i < server.Worlds().FrameCount(); ++i)
    {
        const auto tick = *server.Worlds().TickAt(i);
        std::uint32_t mapped;
        if (!ClientTick(anchorServer, anchorClient, tick, mapped) || !Exact(client.Worlds(), mapped))
            continue;
        if (onlyTickA && *onlyTickA != (reverse ? mapped : tick)) continue;
        const auto result = CaptureExpected(expected, server, tick);
        if (result != Result::Ok) return result;
        if (!start) start = mapped;
    }
    if (!start) return Result::Empty;

    const auto payload = expected.Encode();
    if (payload.empty() || payload.size() > MaxBytes - Header - Trailer) return Result::LimitReached;
    std::vector<std::uint8_t> bytes(Header + payload.size() + Trailer);
    std::copy(Magic.begin(), Magic.end(), bytes.begin());
    Put32(bytes, 8, 1);
    Put32(bytes, 12, *start);
    const auto bits = std::bit_cast<std::uint64_t>(alignment.transformTolerance);
    Put32(bytes, 16, static_cast<std::uint32_t>(bits));
    Put32(bytes, 20, static_cast<std::uint32_t>(bits >> 32));
    std::copy(payload.begin(), payload.end(), bytes.begin() + Header);
    Put32(bytes, bytes.size() - Trailer,
          Detail::Checksum(std::span<const std::uint8_t>(bytes).first(bytes.size() - Trailer)));
    return Detail::WriteRecording(file, bytes, false) ? Result::Ok : Result::IoError;
}

ReplayTestResult CheckReplayTest(const std::filesystem::path& file, const MultiplayerRecording& client)
{
    ReplayTestResult result;
    std::vector<std::uint8_t> bytes;
    if (Detail::ReadRecording(file, MaxBytes, bytes) != Detail::ReadResult::Ok) return result;
    const std::span<const std::uint8_t> data(bytes);
    if (data.size() <= Header + Trailer || !std::equal(Magic.begin(), Magic.end(), data.begin()) ||
        Get32(data, 8) != 1 || Detail::Checksum(data.first(data.size() - Trailer)) != Get32(data, data.size() - Trailer))
        return result;

    const auto start = Get32(data, 12);
    const auto tolerance = std::bit_cast<double>(std::uint64_t{Get32(data, 16)} |
                                                 (std::uint64_t{Get32(data, 20)} << 32));
    MultiplayerRecording expected;
    if (!std::isfinite(tolerance) || tolerance < 0 ||
        expected.Decode(data.subspan(Header, data.size() - Header - Trailer)) != Result::Ok)
        return result;
    const auto first = expected.Worlds().TickAt(0);
    if (!first || expected.At(*first)->localPlayer != 0) return result;
    result.required = expected.Worlds().FrameCount();
    const auto candidate = client.Worlds().TickAt(0);
    if (!candidate || !client.At(*candidate)->localPlayer || expected.GameIdentity() != client.GameIdentity() ||
        expected.Worlds().Rate() != client.Worlds().Rate())
    {
        result.status = Status::InvalidClient;
        return result;
    }

    // Never let a shorter recording pass on the strength of its common prefix.
    for (std::size_t i = 0; i < result.required; ++i)
    {
        std::uint32_t tick;
        if (!ClientTick(*first, start, *expected.Worlds().TickAt(i), tick)) return result;
        if (!Exact(client.Worlds(), tick))
        {
            result.status = Status::MissingCheckpoint;
            result.missingClientTick = tick;
            return result;
        }
    }

    result.comparison = CompareRecordings(expected, client, {*first, start, tolerance});
    if (result.comparison.status != ComparisonStatus::Ok || result.comparison.paired != result.required)
        result.status = Status::InvalidClient;
    else
        result.status = result.comparison.differences ? Status::Mismatch : Status::Passed;
    return result;
}
} // namespace SagaEngine::Replay
