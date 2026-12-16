// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEngine/Replay/WorldRecording.h"

#include <string>
#include <variant>

namespace SagaEngine::Replay
{
// One process's view. Peer zero denotes the server. Messages contain metadata
// only and must never be delivered back to the live network or script queues.
enum class NetEventKind : std::uint32_t { Joined, Left, OwnerChanged, Received, Sent, Disconnected };
struct NetEvent
{
    std::uint32_t tick = 0;
    NetEventKind kind{};
    std::uint32_t peer = 0;
    std::uint64_t entity = 0; // scene handle for OwnerChanged
    std::uint32_t channel = 0;
    std::uint32_t bytes = 0;
    bool reliable = false;
};

struct NetOwner
{
    std::uint64_t entity = 0;
    ECS::EntityKey key; // use with GhostTrack, never a process-local world handle
    std::uint32_t player = 0;
};

struct NetValue
{
    std::uint64_t entity = 0;
    std::string behavior;
    std::string key;
    std::variant<bool, std::int32_t, double, std::string> value;
};

struct NetCheckpoint
{
    std::uint32_t localPlayer = 0; // zero for the authoritative recording
    std::vector<std::uint32_t> players;
    std::vector<NetOwner> owners;
    std::vector<NetValue> state;
};

// A trusted same-build world recording plus aligned session metadata.
// Each capture commits a complete checkpoint and all events since the last one.
class MultiplayerRecording
{
public:
    static constexpr std::size_t kMaxEvents = 262144;
    static constexpr std::size_t kMaxMetadata = 16 * 1024 * 1024;

    explicit MultiplayerRecording(std::string gameIdentity = {}, std::uint32_t rate = 60);
    [[nodiscard]] WorldRecordResult Capture(std::uint32_t tick, const ECS::WorldState& world,
        NetCheckpoint frame, std::span<const NetEvent> events = {});
    [[nodiscard]] const std::string& GameIdentity() const noexcept { return gameIdentity_; }
    [[nodiscard]] const WorldRecording& Worlds() const noexcept { return worlds_; }
    [[nodiscard]] const NetCheckpoint* At(std::uint32_t tick) const noexcept;
    // Inclusive interval. Events retain their original ticks even between snapshots.
    [[nodiscard]] std::span<const NetEvent> Events(std::uint32_t first, std::uint32_t last) const noexcept;
    [[nodiscard]] std::vector<std::uint8_t> Encode() const;
    [[nodiscard]] WorldRecordResult Decode(std::span<const std::uint8_t> bytes);
    // Publishes a new file only. Existing captures are never replaced.
    [[nodiscard]] WorldRecordResult Save(const std::filesystem::path& path) const;
    [[nodiscard]] WorldRecordResult Load(const std::filesystem::path& path);

private:
    std::string gameIdentity_;
    WorldRecording worlds_;
    std::vector<NetCheckpoint> frames_;
    std::vector<NetEvent> events_;
    std::size_t metadataBytes_ = 0;
};
} // namespace SagaEngine::Replay
