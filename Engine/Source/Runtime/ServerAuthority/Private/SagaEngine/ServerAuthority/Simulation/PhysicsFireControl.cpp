// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/ServerAuthority/Simulation/PhysicsFireControl.h"

#include <cmath>
#include <stdexcept>

namespace SagaEngine::ServerAuthority::Simulation
{
PhysicsFireControl::PhysicsFireControl(const PhysicsAuthority& authority, ClientId owner,
                                       PhysicsBinding actor, FirePolicy policy)
    : m_server(authority), m_owner(owner), m_actor(actor), m_policy(policy),
      m_start(authority.LastTick())
{
    if (!owner || !authority.QueryId(actor) || !(policy.range > 0) ||
        !std::isfinite(policy.range) || !policy.mask || !policy.intervalTicks ||
        policy.maxRewindTicks >= m_aim.size() || policy.maxInputAgeTicks >= m_aim.size())
        throw std::invalid_argument("Invalid fire binding or policy");
}

PhysicsFireControl::PhysicsFireControl(PhysicsAuthority& authority, ClientId owner,
                                       PhysicsBinding actor, FirePolicy policy, float impulse)
    : PhysicsFireControl(authority, owner, actor, policy)
{
    if (!(impulse > 0.f) || !std::isfinite(impulse))
        throw std::invalid_argument("Invalid fire impulse");
    m_impacts = &authority;
    m_impulse = impulse;
}

bool PhysicsFireControl::RecordAim(Math::Vec3 direction)
{
    const auto tick = m_server.LastTick();
    if (!tick || !m_server.QueryId(m_actor)) return false;
    auto& sample = m_aim[tick % m_aim.size()];
    if (sample.tick == tick) return false;
    const auto unit = direction.TryNormalize(1.e-8f);
    if (!unit || !unit->IsFinite()) return false;
    sample = {tick, *unit};
    return true;
}

FireResult PhysicsFireControl::Submit(ClientId sender, const Input::InputCommand& command,
                                       std::uint32_t viewDelayTicks)
{
    using Decision = FireDecision;
    if (sender != m_owner) return {Decision::WrongSender};
    if (command.version != Input::InputCommand::kCurrentVersion || !command.sequence ||
        command._reserved[0] || command._reserved[1])
        return {Decision::InvalidInput};
    if (!Input::HasButton(command, Input::kButtonFire)) return {Decision::NoAction};

    // Compare the low 32 bits carried by the input wire format, including wrap.
    const auto now = m_server.LastTick();
    const std::uint32_t age = static_cast<std::uint32_t>(now) - command.simulationTick;
    if (age > m_policy.maxInputAgeTicks || age >= now || now - age < m_start)
        return {Decision::InvalidTick};
    if (m_lastSequence && (command.sequence == m_lastSequence ||
        command.sequence - m_lastSequence >= 0x80000000u))
        return {Decision::StaleSequence};

    // A retry cannot convert a rejected press into a later shot. Authentication,
    // schema and freshness checks must succeed before advancing the sequence.
    m_lastSequence = command.sequence;
    if (viewDelayTicks > m_policy.maxRewindTicks || viewDelayTicks >= now)
        return {Decision::TooMuchDelay};
    const auto tick = now - viewDelayTicks;
    if (m_lastFire && now - m_lastFire < m_policy.intervalTicks)
        return {Decision::Cooldown, tick};
    if (now - age <= m_lastInputTick) return {Decision::InvalidTick, tick};
    if (tick <= m_lastView) return {Decision::OldView, tick};
    const auto& aim = m_aim[tick % m_aim.size()];
    if (aim.tick != tick) return {Decision::MissingAim, tick};

    const auto ray = m_server.RaycastAt(sender, m_actor, tick, aim.direction,
                                        m_policy.range, m_policy.mask);
    using Status = HistoricalRayStatus;
    if (ray.status != Status::Hit && ray.status != Status::Miss &&
        ray.status != Status::RetiredBlocker)
        return {Decision::QueryRejected, tick, ray};

    m_lastInputTick = now - age;
    m_lastFire = now;
    m_lastView = tick;
    FireResult result{Decision::Fired, tick, ray};
    if (m_impacts && ray.status == Status::Hit)
        result.impactPoint = m_impacts->ApplyImpact(ray.target, tick, ray.point,
                                                    aim.direction * m_impulse);
    return result;
}
} // namespace SagaEngine::ServerAuthority::Simulation
