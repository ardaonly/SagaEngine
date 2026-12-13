// SPDX-License-Identifier: MPL-2.0
/// @file AuthoritativeMovementInputAdapter.cpp
/// @brief AuthoritativeMovementInputAdapter implementation.

#include "SagaEngine/ServerAuthority/Simulation/AuthoritativeMovementInputAdapter.h"

namespace SagaEngine::ServerAuthority::Simulation
{

AuthoritativeMovementInputAdapter::AuthoritativeMovementInputAdapter(
    AuthoritativeMovementInputAdapterConfig config)
    : m_Config(config)
    , m_Core(m_Config.movementCore)
{
}

bool AuthoritativeMovementInputAdapter::RegisterActor(ClientId clientId,
                                                      EntityId entityId,
                                                      Vector3  initialPosition)
{
    std::lock_guard<std::mutex> lock(m_Mutex);

    const auto current = m_ClientActors.find(clientId);
    if (current != m_ClientActors.end() && current->second.entity == entityId) return true;
    if (m_Config.requireInputBinding && m_LastGeneration == UINT64_MAX) return false;
    if (!m_Core.RegisterActor(clientId, entityId, initialPosition)) return false;

    m_ClientActors[clientId] = Binding{entityId, m_Config.requireInputBinding ? ++m_LastGeneration : 0};
    return true;
}

void AuthoritativeMovementInputAdapter::UnregisterActor(ClientId clientId, InputSession session)
{
    std::lock_guard<std::mutex> lock(m_Mutex);
    m_ClientActors.erase(clientId);
    m_Core.UnregisterActor(clientId, session);
}

std::uint64_t AuthoritativeMovementInputAdapter::InputGeneration(ClientId clientId) const
{
    std::lock_guard<std::mutex> lock(m_Mutex);
    const auto it = m_ClientActors.find(clientId);
    return it == m_ClientActors.end() ? 0 : it->second.generation;
}

AuthoritativeMovementResult AuthoritativeMovementInputAdapter::EnqueueNetworkInput(
    ClientId                                  clientId,
    const ::SagaEngine::Input::InputCommand& command,
    std::uint64_t                            serverRecvTick,
    std::uint64_t                            recvTimeUnixMs,
    std::uint64_t                            generation)
{
    std::lock_guard<std::mutex> lock(m_Mutex);

    EntityId entityId{0};
    const auto it = m_ClientActors.find(clientId);
    if (it == m_ClientActors.end())
    {
        return MakeRejectedInputResult(
            clientId,
            entityId,
            command,
            serverRecvTick,
            AuthoritativeMovementDecision::RejectUnknownClient);
    }

    entityId = it->second.entity;
    if (generation != it->second.generation)
        return MakeRejectedInputResult(clientId, entityId, command, serverRecvTick,
                                       AuthoritativeMovementDecision::RejectBinding);

    const auto maxLook = ::SagaEngine::Input::FixedFromFloat(m_Config.maxLookDelta);
    if (command.version != m_Config.expectedInputVersion ||
        (command.buttons & ~m_Config.allowedButtons) != 0 || maxLook < 0 ||
        command.lookX < -maxLook || command.lookX > maxLook ||
        command.lookY < -maxLook || command.lookY > maxLook)
    {
        return MakeRejectedInputResult(
            clientId,
            entityId,
            command,
            serverRecvTick,
            AuthoritativeMovementDecision::RejectInput);
    }

    return m_Core.EnqueueInput(
        clientId,
        entityId,
        ConvertInput(command, serverRecvTick, recvTimeUnixMs));
}

AuthoritativeMovementTickReport AuthoritativeMovementInputAdapter::Tick(
    std::uint64_t serverTick,
    float         dtSeconds)
{
    std::lock_guard<std::mutex> lock(m_Mutex);
    auto report = m_Core.Tick(serverTick, dtSeconds);
    // Capture the binding before releasing the lock. ACK delivery can race a handoff.
    if (m_Config.requireInputBinding)
        for (auto& result : report.results)
            result.inputGeneration = m_ClientActors.at(result.clientId).generation;
    return report;
}

std::optional<Vector3> AuthoritativeMovementInputAdapter::GetActorPosition(
    EntityId entityId) const
{
    std::lock_guard<std::mutex> lock(m_Mutex);
    return m_Core.GetActorPosition(entityId);
}

std::vector<EntityId> AuthoritativeMovementInputAdapter::ConsumeDirtyEntities()
{
    std::lock_guard<std::mutex> lock(m_Mutex);
    return m_Core.ConsumeDirtyEntities();
}

InputCommand AuthoritativeMovementInputAdapter::ConvertInput(
    const ::SagaEngine::Input::InputCommand& command,
    std::uint64_t                            serverRecvTick,
    std::uint64_t                            recvTimeUnixMs) const noexcept
{
    InputCommand out;
    out.sequence = command.sequence;
    out.clientTick = command.simulationTick;
    out.serverRecvTick = serverRecvTick;
    out.recvTimeUnixMs = recvTimeUnixMs;
    out.moveX = ::SagaEngine::Input::FloatFromFixed(command.moveX);
    out.moveY = 0.0f;
    out.moveZ = ::SagaEngine::Input::FloatFromFixed(command.moveY);
    out.lookYaw = ::SagaEngine::Input::FloatFromFixed(command.lookX);
    out.lookPitch = ::SagaEngine::Input::FloatFromFixed(command.lookY);
    out.buttonMask = command.buttons;
    out.requestAck = (command.flags & ::SagaEngine::Input::kRequestInputAck) != 0;
    return out;
}

AuthoritativeMovementResult
AuthoritativeMovementInputAdapter::MakeRejectedInputResult(
    ClientId                                  clientId,
    EntityId                                  entityId,
    const ::SagaEngine::Input::InputCommand& command,
    std::uint64_t                            serverRecvTick,
    AuthoritativeMovementDecision            decision) const
{
    AuthoritativeMovementResult result;
    result.clientId = clientId;
    result.entityId = entityId;
    result.inputSequence = command.sequence;
    result.serverTick = serverRecvTick;
    result.decision = decision;
    return result;
}

} // namespace SagaEngine::ServerAuthority::Simulation
