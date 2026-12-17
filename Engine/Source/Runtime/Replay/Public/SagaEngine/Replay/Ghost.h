// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEngine/Replay/WorldRecording.h"

#include <chrono>
#include <limits>

namespace SagaEngine::Replay
{
class WorldPlayback;

enum class GhostResult { Ok, Empty, InvalidDistance, MissingSource, InvalidWorld, InvalidTransform };

// A compact, presentation-only track for one recorded entity lifetime.
// Extraction restores each checkpoint once. Sampling never decodes a world.
class GhostTrack
{
public:
    // Hold the previous pose across jumps larger than maxBlendDistance (world units).
    // A failed extraction leaves the previous run available.
    [[nodiscard]] GhostResult Extract(const WorldRecording& recording, ECS::EntityKey source,
                                      float maxBlendDistance = std::numeric_limits<float>::infinity());

    // Append one local or world pose on a millisecond clock. Keep the same
    // coordinate space for the whole track. This path needs no ECS snapshots.
    static constexpr std::size_t kMaxMotionKeys = 18'000;
    [[nodiscard]] bool AppendMilliseconds(std::uint32_t time, const Math::Transform& pose);

    // A missing pose hides the ghost. Tick coordinates are absolute and may be
    // fractional. Elapsed time is relative to the recording's first checkpoint.
    [[nodiscard]] std::optional<Math::Transform> Sample(double tick) const noexcept;
    // Use a player on the same absolute tick timeline and at the same rate.
    [[nodiscard]] std::optional<Math::Transform> Sample(const WorldPlayback& player) const noexcept;
    [[nodiscard]] std::optional<Math::Transform> SampleElapsed(std::chrono::nanoseconds elapsed) const noexcept;
    [[nodiscard]] std::uint32_t Rate() const noexcept { return rate_; }
    [[nodiscard]] std::uint64_t Duration() const noexcept;

private:
    struct Key
    {
        std::uint32_t tick;
        std::optional<Math::Transform> pose;
        bool blendFromPrevious = false;
    };

    static void AppendKey(std::vector<Key>& keys, Key key, float maxBlendDistance);
    [[nodiscard]] std::optional<Math::Transform> SampleOffset(std::uint32_t offset, double fraction) const noexcept;

    std::vector<Key> keys_;
    std::uint32_t rate_ = 0;
};

// A dedicated root entity in the caller's presentation world. The caller
// supplies the visual asset and explicitly despawns the actor after the run.
class GhostActor
{
public:
    [[nodiscard]] static GhostActor Spawn(ECS::WorldState& presentation);
    [[nodiscard]] ECS::EntityHandle Handle() const noexcept { return handle_; }
    [[nodiscard]] bool Present(ECS::WorldState& presentation, const std::optional<Math::Transform>& pose) const;
    [[nodiscard]] bool Despawn(ECS::WorldState& presentation) const;

private:
    explicit GhostActor(ECS::EntityHandle handle) noexcept : handle_(handle) {}
    ECS::EntityHandle handle_;
};
} // namespace SagaEngine::Replay
