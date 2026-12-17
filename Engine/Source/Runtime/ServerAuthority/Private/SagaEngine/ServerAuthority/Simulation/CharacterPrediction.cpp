// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/ServerAuthority/Simulation/CharacterPrediction.h"
#include "SagaEngine/Input/Commands/InputCommand.h"

#include <cmath>
#include <limits>
#include <stdexcept>

namespace SagaEngine::ServerAuthority::Simulation
{
namespace
{
bool Valid(const CharacterCheckpoint& state)
{
    return state.binding.entity.IsValid() && state.binding.generation &&
        state.position.IsFinite() && state.velocity.IsFinite() &&
        state.inheritedVelocity.IsFinite() && std::isfinite(state.vertical) &&
        (!state.movingSupport || state.grounded);
}

Physics::RigidBodyWorldConfig QueryConfig(Physics::RigidBodyWorldConfig world)
{
    world.collectContactEvents = false;
    world.workers = 0;
    return world;
}
} // namespace

CharacterPrediction::CharacterPrediction(Physics::RigidBodyWorldConfig world,
    CharacterConfig character, std::size_t history)
    : m_queries(QueryConfig(world)), m_config(character), m_gravity(world.gravity), m_capacity(history)
{
    if (!PhysicsAuthority::ValidCharacter(character) || !history || history > 256)
        throw std::invalid_argument("Invalid character or prediction history (1..256 ticks)");
    m_shape = Physics::CollisionShape::Capsule(character.radius, character.halfHeight);
}

bool CharacterPrediction::AddStatic(const Physics::RigidBodyDesc& body)
{
    return !m_current.binding.generation && body.type == Physics::BodyType::Static &&
        !body.isTrigger && m_queries.AddBody(body) != Physics::BodyId::kInvalid;
}

bool CharacterPrediction::AddStatic(const Physics::RigidBodyDesc& body,
    const Physics::ColliderAsset& asset, Physics::ColliderVersion expected)
{
    return !m_current.binding.generation && body.type == Physics::BodyType::Static &&
        !body.isTrigger && m_queries.AddAsset(body, asset, expected) != Physics::BodyId::kInvalid;
}

bool CharacterPrediction::Reset(const CharacterCheckpoint& start)
{
    if (!Valid(start)) return false;
    m_history.clear();
    m_current = start;
    m_confirmedTick = start.tick;
    m_confirmedSequence = start.lastInputSequence;
    return true;
}

void CharacterPrediction::Advance(const InputCommand& input)
{
    const float dt = float(m_queries.StepSeconds());
    const auto p = m_current.position;
    Vector3 unused{};
    const auto q = ProposeMovement(PhysicsAuthority::MovementConfig(), {p.x, p.y, p.z},
                                   {}, input, dt, unused);
    const bool jump = (input.buttonMask & Input::kButtonJump) != 0;
    PhysicsAuthority::Rider rider;
    rider.config = m_config;
    rider.vertical = m_current.vertical;
    rider.firstMove = m_current.firstMove;
    rider.jumpRequested = jump && !m_current.jumpHeld;
    rider.state.inheritedVelocity = m_current.inheritedVelocity;
    PhysicsAuthority::IntegrateRider(rider, m_queries, Physics::BodyId::kInvalid, m_shape,
        p, Math::Vec3{q.x - p.x, 0, q.z - p.z} / dt, m_current.grounded, m_gravity, dt);

    m_current.tick = input.clientTick;
    m_current.lastInputSequence = input.sequence;
    m_current.position = rider.state.move.position;
    m_current.velocity = rider.state.velocity;
    m_current.inheritedVelocity = rider.state.inheritedVelocity;
    m_current.vertical = rider.vertical;
    m_current.grounded = rider.state.move.grounded;
    m_current.jumpHeld = jump;
    m_current.firstMove = rider.firstMove;
}

bool CharacterPrediction::Predict(const InputCommand& command)
{
    if (!m_current.binding.generation || m_current.movingSupport || !command.clientTick ||
        command.clientTick != m_current.tick + 1 || command.sequence <= m_current.lastInputSequence ||
        command.moveY != 0 || !std::isfinite(command.lookYaw) || !std::isfinite(command.lookPitch))
        return false;
    // Same unit-circle tolerance as AuthoritativeMovementCore for Q16.16 input.
    const float sq = command.moveX * command.moveX + command.moveZ * command.moveZ;
    if (!std::isfinite(sq) || sq > 1.f + 4 * std::numeric_limits<float>::epsilon()) return false;
    Advance(command);
    if (m_history.size() == m_capacity) m_history.pop_front();
    m_history.push_back({command, m_current});
    return true;
}

CharacterCorrection CharacterPrediction::Reconcile(const CharacterCheckpoint& server)
{
    if (!Valid(server) || server.binding != m_current.binding || server.tick <= m_confirmedTick ||
        server.lastInputSequence < m_confirmedSequence) return {};

    const auto before = m_current.position;
    // The server only queues input for the exact next tick. A dropped input
    // expires with its tick even when lastInputSequence has not advanced.
    const bool missing = !m_history.empty() && server.tick + 1 < m_history.front().end.tick;
    if (server.teleportSerial != m_current.teleportSerial || server.movingSupport ||
        missing || server.tick > m_current.tick)
    {
        (void)Reset(server);
        return {Correction::Snapped, 0, m_current.position - before};
    }

    bool match = false;
    while (!m_history.empty() && m_history.front().end.tick <= server.tick)
    {
        match = m_history.front().end == server;
        m_history.pop_front();
    }
    m_confirmedTick = server.tick;
    m_confirmedSequence = server.lastInputSequence;
    if (match) return {Correction::Confirmed};

    // An acknowledgement that overlaps future local input breaks the timeline.
    if (!m_history.empty() && m_history.front().input.sequence <= server.lastInputSequence)
    {
        (void)Reset(server);
        return {Correction::Snapped, 0, m_current.position - before};
    }
    m_current = server;
    for (auto& frame : m_history)
    {
        Advance(frame.input);
        frame.end = m_current;
    }
    return {Correction::Replayed, m_history.size(), m_current.position - before};
}
} // namespace SagaEngine::ServerAuthority::Simulation
