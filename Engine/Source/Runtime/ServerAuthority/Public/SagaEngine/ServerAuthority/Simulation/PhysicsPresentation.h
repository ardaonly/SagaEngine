// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEngine/ECS/Entity.h"
#include "SagaEngine/Math/Transform.h"
#include "SagaEngine/ServerAuthority/Simulation/PhysicsReplication.h"

#include <array>
#include <optional>
#include <unordered_map>

namespace SagaEngine::ServerAuthority::Simulation
{
// Times are measured in server ticks, including fractional render ticks.
struct PresentationConfig
{
    std::uint32_t tickRateHz = 64;
    double delayTicks = 6;
    double extrapolateTicks = 3;
    double correctionTicks = 5;
    float snapDistance = 4.f;
};

enum class PoseMode { Held, Interpolated, Extrapolated, Capped };

struct PresentedPose
{
    Math::Transform transform;
    PoseMode mode = PoseMode::Held;
    double renderTick{};
    float correction{}; // Remaining translation offset, in world units.
};

/// One render timeline per client. Never writes to the simulation or ECS.
class PhysicsPresentation final
{
public:
    explicit PhysicsPresentation(PresentationConfig config = {});
    /// Submit only authoritative samples in increasing tick order.
    bool Push(ECS::EntityKey entity, std::uint64_t tick, const Math::Transform& transform,
              const ReplicatedBody& body, const ReplicatedMotion& motion);
    /// The caller supplies a synchronized server clock, not the last received tick.
    /// Sample in chronological order. Repeated calls at the same instant are stable.
    [[nodiscard]] std::optional<PresentedPose> Sample(ECS::EntityId id, double serverTick);
    void Remove(ECS::EntityId id) { m_tracks.erase(id); }
    template<class Visible>
    void Retain(Visible visible)
    {
        std::erase_if(m_tracks, [&](const auto& pair) { return !visible(pair.first); });
    }
    void Clear() { m_tracks.clear(); }
    [[nodiscard]] std::size_t Size() const noexcept { return m_tracks.size(); }

private:
    struct Keyframe
    {
        double tick{};
        Math::Transform pose;
        bool stationary{};
    };
    struct Track
    {
        std::array<Keyframe, 32> frames{};
        std::size_t head{}, count{};
        ECS::EntityVersion version{};
        std::uint64_t generation{};
        Physics::BodyType type{};
        ReplicatedMotion motion;
        std::optional<PresentedPose> shown;
        Math::Vec3 offset{};
        Math::Quat rotationOffset = Math::Quat::Identity();
        double correctionStart{};
        bool correcting{};
        const Keyframe& Back(std::size_t n = 0) const noexcept
        {
            return frames[(head + frames.size() - 1 - n) % frames.size()];
        }
    };

    [[nodiscard]] PresentedPose Evaluate(const Track& track, double tick) const;
    PresentationConfig m_config;
    std::unordered_map<ECS::EntityId, Track> m_tracks;
};
} // namespace SagaEngine::ServerAuthority::Simulation
