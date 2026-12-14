// SPDX-License-Identifier: MPL-2.0
/// @file AuthoritativeMovementCore.cpp
/// @brief AuthoritativeMovementCore implementation.

#include "SagaEngine/ServerAuthority/Simulation/AuthoritativeMovementCore.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace SagaEngine::ServerAuthority::Simulation
{

namespace
{

[[nodiscard]] float InputMagnitudeSquared(const InputCommand& command) noexcept
{
    return command.moveX * command.moveX +
           command.moveY * command.moveY +
           command.moveZ * command.moveZ;
}

[[nodiscard]] bool IsMutatingValidatorDecision(MovementDecision decision) noexcept
{
    return decision == MovementDecision::Accept ||
           decision == MovementDecision::AcceptSoft ||
           decision == MovementDecision::Clamp;
}

[[nodiscard]] AuthoritativeMovementDecision ToAuthorityDecision(MovementDecision decision) noexcept
{
    if (decision == MovementDecision::Clamp)
        return AuthoritativeMovementDecision::Clamped;

    if (decision == MovementDecision::Accept ||
        decision == MovementDecision::AcceptSoft)
    {
        return AuthoritativeMovementDecision::Accepted;
    }

    return AuthoritativeMovementDecision::RejectedByValidator;
}

[[nodiscard]] bool PositionChanged(const Vector3& a, const Vector3& b) noexcept
{
    return a.x != b.x || a.y != b.y || a.z != b.z;
}

} // anonymous namespace

AuthoritativeMovementCore::AuthoritativeMovementCore(AuthoritativeMovementCoreConfig config)
    : m_Config(config)
    , m_InputRouter(m_Config.inputQueue)
    , m_MovementValidator(m_Config.movementValidator)
{
    if (!std::isfinite(m_Config.movementUnitsPerSecond) || m_Config.movementUnitsPerSecond < 0.0f)
        m_Config.movementUnitsPerSecond = 0.0f;

    if (!std::isfinite(m_Config.maxInputMagnitude) || m_Config.maxInputMagnitude < 0.0f)
        m_Config.maxInputMagnitude = 0.0f;

    if (m_Config.maxCommandsPerClientPerTick == 0)
        m_Config.maxCommandsPerClientPerTick = 1;
}

bool AuthoritativeMovementCore::RegisterActor(ClientId clientId,
                                              EntityId entityId,
                                              Vector3  initialPosition)
{
    std::lock_guard<std::mutex> lock(m_Mutex);

    if (const auto existing = m_Actors.find(entityId); existing != m_Actors.end())
        return existing->second.owner == clientId;

    auto& client = m_Clients[clientId];
    if (client.actor)
        DetachActorLocked(clientId, client);
    else
        m_ClientOrder.push_back(clientId);

    m_InputRouter.AddClient(clientId);
    client.actor = entityId;
    m_Actors.emplace(entityId, ActorState{clientId, initialPosition});
    m_MovementValidator.Track(entityId, initialPosition);
    return true;
}

void AuthoritativeMovementCore::DetachActorLocked(ClientId clientId, ClientState& client)
{
    const EntityId entityId = *client.actor;
    m_Actors.erase(entityId);
    m_MovementValidator.Untrack(entityId);
    if (m_DirtyEntitySet.erase(entityId))
        std::erase(m_DirtyEntities, entityId);

    // The queue contains action edges, look deltas and ACK requests, all
    // scoped to the actor that owned the client input at admission time.
    m_InputRouter.RemoveClient(clientId);
    client.actor.reset();
    client.retiredThrough = client.highestAccepted;
}

void AuthoritativeMovementCore::UnregisterActor(ClientId clientId, InputSession session)
{
    std::lock_guard<std::mutex> lock(m_Mutex);
    const auto it = m_Clients.find(clientId);
    if (it == m_Clients.end()) return;

    auto& client = it->second;
    if (client.actor)
    {
        DetachActorLocked(clientId, client);
        std::erase(m_ClientOrder, clientId);
    }
    if (session == InputSession::End || !client.retiredThrough)
        m_Clients.erase(it);
}

AuthoritativeMovementResult AuthoritativeMovementCore::EnqueueInput(
    ClientId            clientId,
    EntityId            entityId,
    const InputCommand& command)
{
    std::lock_guard<std::mutex> lock(m_Mutex);

    const auto clientIt = m_Clients.find(clientId);
    if (clientIt == m_Clients.end() || !clientIt->second.actor)
        return MakeResult(clientId, entityId, command,
                          AuthoritativeMovementDecision::RejectUnknownClient, {});

    const EntityId ownedEntity = *clientIt->second.actor;
    const auto actorIt = m_Actors.find(ownedEntity);
    const Vector3 current = actorIt != m_Actors.end() ? actorIt->second.position : Vector3{};

    if (ownedEntity != entityId || actorIt == m_Actors.end())
        return MakeResult(clientId, entityId, command,
                          AuthoritativeMovementDecision::RejectOwnership, current);

    if (!IsInputFinite(command) || !IsInputWithinMagnitude(command))
        return MakeResult(clientId, entityId, command,
                          AuthoritativeMovementDecision::RejectInput, current);

    auto& client = clientIt->second;
    if ((client.retiredThrough && command.sequence <= *client.retiredThrough) ||
        !m_InputRouter.Enqueue(clientId, command))
        return MakeResult(clientId, entityId, command,
                          AuthoritativeMovementDecision::RejectQueue, current);

    if (!client.highestAccepted || command.sequence > *client.highestAccepted)
        client.highestAccepted = command.sequence;
    return MakeResult(clientId, entityId, command,
                      AuthoritativeMovementDecision::Queued, current);
}

AuthoritativeMovementTickReport AuthoritativeMovementCore::Tick(std::uint64_t serverTick,
                                                                 float         dtSeconds)
{
    std::lock_guard<std::mutex> lock(m_Mutex);

    AuthoritativeMovementTickReport report;
    if (m_LastProcessedTick && serverTick <= *m_LastProcessedTick) return report;
    m_LastProcessedTick = serverTick;
    std::vector<InputCommand> batch;

    for (ClientId clientId : m_ClientOrder)
    {
        const auto clientIt = m_Clients.find(clientId);
        if (clientIt == m_Clients.end() || !clientIt->second.actor)
            continue;

        const EntityId entityId = *clientIt->second.actor;

        batch.clear();
        // Delayed packets for distinct client ticks must retain their own time slices.
        std::optional<std::uint64_t> clientTick;
        for (std::size_t i = 0; i < m_Config.maxCommandsPerClientPerTick; ++i)
        {
            std::optional<InputCommand> command = m_InputRouter.Dequeue(clientId, serverTick, clientTick);
            if (!command) break;
            clientTick = command->clientTick;
            batch.push_back(*command);
        }
        if (batch.empty())
        {
            // Without a command the server does not integrate motion. Do not
            // let the next packet inherit velocity from before the gap.
            if (auto actor = m_Actors.find(entityId); actor != m_Actors.end())
                actor->second.velocity = {};
            continue;
        }
        // Preserve every ordered input edge, but spend only one tick per actor.
        const float step = dtSeconds / static_cast<float>(batch.size());
        for (const auto& command : batch)
        {
            auto actorIt = m_Actors.find(entityId);
            if (actorIt == m_Actors.end())
            {
                report.results.push_back(MakeResult(
                    clientId, entityId, command,
                    AuthoritativeMovementDecision::RejectOwnership, {}));
                continue;
            }

            const Vector3 previous = actorIt->second.position;
            Vector3 nextVelocity{};
            const Vector3 proposed = ProposeMovement(
                m_Config, previous, actorIt->second.velocity, command, step, nextVelocity);

            AuthoritativeMovementResult result;
            result.clientId = clientId;
            result.entityId = entityId;
            result.inputSequence = command.sequence;
            result.requestAck = command.requestAck;
            result.serverTick = serverTick;
            result.previousPosition = previous;
            result.proposedPosition = proposed;
            result.finalPosition = previous;

            MovementVerdict verdict;
            if (step <= 0.0f || !std::isfinite(step))
            {
                verdict.decision = MovementDecision::RejectStale;
                verdict.correctedPosition = previous;
            }
            else
            {
                verdict = m_MovementValidator.EvaluateStep(
                    entityId, proposed, serverTick, step, MovementValidator::Source::IntegratedCommand);
            }

            result.validatorDecision = verdict.decision;
            result.decision = ToAuthorityDecision(verdict.decision);

            if (IsMutatingValidatorDecision(verdict.decision))
            {
                result.buttonMask = command.buttonMask;
                result.lookYaw = command.lookYaw;
                result.lookPitch = command.lookPitch;
                if (m_Config.response == MovementResponse::AccelerationLimited)
                {
                    if (verdict.decision == MovementDecision::Clamp)
                    {
                        nextVelocity.x = (verdict.correctedPosition.x - previous.x) / step;
                        nextVelocity.z = (verdict.correctedPosition.z - previous.z) / step;
                    }
                    actorIt->second.velocity = nextVelocity;
                }
                actorIt->second.position = verdict.correctedPosition;
                result.finalPosition = verdict.correctedPosition;
                result.mutated = PositionChanged(previous, verdict.correctedPosition);
                result.dirty = result.mutated;
                if (result.dirty)
                    MarkDirtyLocked(entityId, report);
            }

            result.finalVelocity = actorIt->second.velocity;
            report.results.push_back(result);
        }
    }

    return report;
}

bool AuthoritativeMovementCore::CommitPhysicsPosition(
    ClientId clientId, EntityId entityId, Vector3 position, std::uint64_t serverTick)
{
    if (!std::isfinite(position.x) || !std::isfinite(position.y) || !std::isfinite(position.z))
        return false;

    std::lock_guard<std::mutex> lock(m_Mutex);
    auto it = m_Actors.find(entityId);
    if (it == m_Actors.end() || it->second.owner != clientId) return false;
    if (!m_MovementValidator.CommitSolvedPosition(entityId, position, serverTick)) return false;
    if (!PositionChanged(it->second.position, position)) return true;
    // The solver can stop one component against a wall while the other slides.
    if (position.x != it->second.position.x) it->second.velocity.x = 0;
    if (position.z != it->second.position.z) it->second.velocity.z = 0;
    it->second.position = position;
    if (m_DirtyEntitySet.insert(entityId).second) m_DirtyEntities.push_back(entityId);
    return true;
}

std::optional<Vector3> AuthoritativeMovementCore::GetActorPosition(EntityId entityId) const
{
    std::lock_guard<std::mutex> lock(m_Mutex);
    const auto it = m_Actors.find(entityId);
    if (it == m_Actors.end())
        return std::nullopt;

    return it->second.position;
}

std::vector<EntityId> AuthoritativeMovementCore::ConsumeDirtyEntities()
{
    std::lock_guard<std::mutex> lock(m_Mutex);

    std::vector<EntityId> out = std::move(m_DirtyEntities);
    m_DirtyEntities.clear();
    m_DirtyEntitySet.clear();
    return out;
}

AuthoritativeMovementResult AuthoritativeMovementCore::MakeResult(
    ClientId                      clientId,
    EntityId                      entityId,
    const InputCommand&           command,
    AuthoritativeMovementDecision decision,
    const Vector3&                position) const
{
    AuthoritativeMovementResult result;
    result.clientId = clientId;
    result.entityId = entityId;
    result.inputSequence = command.sequence;
    result.serverTick = command.serverRecvTick;
    result.decision = decision;
    result.previousPosition = position;
    result.proposedPosition = position;
    result.finalPosition = position;
    return result;
}

bool AuthoritativeMovementCore::IsInputFinite(const InputCommand& command) const noexcept
{
    return std::isfinite(command.moveX) &&
           std::isfinite(command.moveY) &&
           std::isfinite(command.moveZ) &&
           std::isfinite(command.lookYaw) &&
           std::isfinite(command.lookPitch);
}

bool AuthoritativeMovementCore::IsInputWithinMagnitude(const InputCommand& command) const noexcept
{
    const float maxMagnitude = m_Config.maxInputMagnitude;
    const float magnitudeSquared = InputMagnitudeSquared(command);
    // Match the Q16.16 replay decoder at the unit circle. Integration still
    // normalizes the accepted vector, and custom lower limits remain exact.
    constexpr float roundoff = 4.f * std::numeric_limits<float>::epsilon();
    return std::isfinite(magnitudeSquared) &&
        magnitudeSquared <= maxMagnitude * maxMagnitude + (maxMagnitude == 1.f ? roundoff : 0.f);
}

Vector3 ProposeMovement(const AuthoritativeMovementCoreConfig& config,
                        const Vector3& current, const Vector3& velocity,
                        const InputCommand& command, float step, Vector3& nextVelocity) noexcept
{
    nextVelocity = {};
    if (!(step > 0.f) || !std::isfinite(step)) return current;

    const float squared = InputMagnitudeSquared(command);
    const float scale = squared <= 0.000001f ? 0.f : (squared > 1.f ? 1.f / std::sqrt(squared) : 1.f);
    const float speed = config.movementUnitsPerSecond;
    const float distance = speed * step;
    if (config.response == MovementResponse::Immediate)
    {
        // Keep the original operation order for existing replay hashes.
        return {current.x + command.moveX * scale * distance,
                current.y + command.moveY * scale * distance,
                current.z + command.moveZ * scale * distance};
    }

    // Limit the vector change, not the two axes independently. A diagonal
    // start, turn or reversal consumes the same acceleration budget.
    const float acceleration = config.movementValidator.maxAcceleration;
    const float budget = std::isfinite(acceleration) && acceleration > 0.f ? acceleration * step : 0.f;
    const float targetX = command.moveX * scale * speed;
    const float targetZ = command.moveZ * scale * speed;
    const float dx = targetX - velocity.x;
    const float dz = targetZ - velocity.z;
    const float delta = std::hypot(dx, dz);
    if (delta > budget)
    {
        const float fraction = budget / delta;
        nextVelocity.x = velocity.x + dx * fraction;
        nextVelocity.z = velocity.z + dz * fraction;
    }
    else
    {
        nextVelocity.x = targetX;
        nextVelocity.z = targetZ;
    }
    return {current.x + nextVelocity.x * step, current.y + command.moveY * scale * distance,
            current.z + nextVelocity.z * step};
}

void AuthoritativeMovementCore::MarkDirtyLocked(EntityId entityId,
                                                AuthoritativeMovementTickReport& report)
{
    report.dirtyEntityIds.push_back(entityId);

    if (m_DirtyEntitySet.insert(entityId).second)
        m_DirtyEntities.push_back(entityId);
}

} // namespace SagaEngine::ServerAuthority::Simulation
