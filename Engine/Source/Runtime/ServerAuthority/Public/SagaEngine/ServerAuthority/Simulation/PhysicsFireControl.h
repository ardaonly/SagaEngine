// SPDX-License-Identifier: MPL-2.0
#pragma once
#include "SagaEngine/Input/Commands/InputCommand.h"
#include "SagaEngine/ServerAuthority/Simulation/PhysicsAuthority.h"

#include <array>
#include <cstdint>
#include <optional>

namespace SagaEngine::ServerAuthority::Simulation
{
struct FirePolicy
{
    float range = 100.f;
    std::uint32_t mask = ~0u;
    std::uint32_t intervalTicks = 6;
    std::uint32_t maxRewindTicks = 16;
    std::uint32_t maxInputAgeTicks = 16;
};

enum class FireDecision
{
    NoAction, InvalidInput, WrongSender, StaleSequence, InvalidTick, TooMuchDelay,
    Cooldown, OldView, MissingAim, QueryRejected, Fired
};

struct FireResult
{
    FireDecision decision{};
    std::uint64_t viewTick{};
    HistoricalRayResult ray{};
    /// Live world point only when an impulse was applied. ray.point stays historical.
    std::optional<Math::Vec3> impactPoint{};
    /// A miss and a retired blocker consume the same cooldown as a hit.
    [[nodiscard]] bool Fired() const noexcept { return decision == FireDecision::Fired; }
};

/// One instance per authenticated actor binding, on the simulation thread.
/// Retain it across packets. Route only input for the current session generation.
/// The authority outlives this object. No network IO or damage is applied here.
class PhysicsFireControl final
{
public:
    PhysicsFireControl(const PhysicsAuthority& authority, ClientId owner,
                       PhysicsBinding actor, FirePolicy policy = {});
    /// Opt in to impulses on server-controlled dynamic bodies. Magnitude in N s
    /// comes from the host, direction from the recorded aim at the viewed tick.
    PhysicsFireControl(PhysicsAuthority& authority, ClientId owner,
                       PhysicsBinding actor, FirePolicy policy, float impulse);
    PhysicsFireControl(const PhysicsFireControl&) = delete;
    PhysicsFireControl& operator=(const PhysicsFireControl&) = delete;

    /// Record a validated world direction once per completed tick. Input look
    /// values are deltas, never an absolute world direction.
    [[nodiscard]] bool RecordAim(Math::Vec3 direction);

    /// Pass the authenticated connection and a server-measured view delay.
    /// simulationTick bounds command freshness only. It cannot select a pose.
    [[nodiscard]] FireResult Submit(ClientId sender, const Input::InputCommand& command,
                                    std::uint32_t viewDelayTicks);
private:
    struct Aim { std::uint64_t tick{}; Math::Vec3 direction{}; };
    const PhysicsAuthority& m_server;
    PhysicsAuthority* m_impacts{};
    float m_impulse{};
    const ClientId m_owner;
    const PhysicsBinding m_actor;
    const FirePolicy m_policy;
    const std::uint64_t m_start;
    std::array<Aim, 64> m_aim{};
    std::uint64_t m_lastFire{}, m_lastView{}, m_lastInputTick{};
    std::uint32_t m_lastSequence{};
};
} // namespace SagaEngine::ServerAuthority::Simulation
