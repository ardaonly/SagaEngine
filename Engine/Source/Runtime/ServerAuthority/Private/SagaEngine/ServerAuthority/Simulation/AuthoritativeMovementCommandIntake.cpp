// SPDX-License-Identifier: MPL-2.0
/// @file AuthoritativeMovementCommandIntake.cpp
/// @brief AuthoritativeMovementCommandIntake implementation.

#include "SagaEngine/ServerAuthority/Simulation/AuthoritativeMovementCommandIntake.h"

#include "SagaEngine/Input/Networking/InputCommandStream.h"

#include <span>

namespace SagaEngine::ServerAuthority::Simulation
{

AuthoritativeMovementCommandIntake::AuthoritativeMovementCommandIntake(
    AuthoritativeMovementCommandIntakeConfig config)
    : m_InputAdapter(config.inputAdapter)
{
}

bool AuthoritativeMovementCommandIntake::RegisterActor(ClientId clientId,
                                                       EntityId entityId,
                                                       Vector3  initialPosition)
{
    return m_InputAdapter.RegisterActor(clientId, entityId, initialPosition);
}

void AuthoritativeMovementCommandIntake::UnregisterActor(ClientId clientId, InputSession session)
{
    m_InputAdapter.UnregisterActor(clientId, session);
}

AuthoritativeMovementCommandIntakeResult
AuthoritativeMovementCommandIntake::HandlePacket(
    const AuthoritativeMovementCommandPacketView& packet)
{
    AuthoritativeMovementCommandIntakeResult result;

    if (packet.packetType != ::SagaEngine::Networking::PacketType::InputCommand)
    {
        result.decision = AuthoritativeMovementCommandIntakeDecision::IgnoredNonInput;
        return result;
    }

    ::SagaEngine::Input::InputCommand command{};
    std::uint64_t generation = 0;
    if (!packet.payload || !::SagaEngine::Input::ZoneInputFrames::Decode(
            std::span<const std::uint8_t>(packet.payload, packet.payloadSize), command, generation))
    {
        result.decision = AuthoritativeMovementCommandIntakeDecision::MalformedInput;
        return result;
    }

    result.decision = AuthoritativeMovementCommandIntakeDecision::Forwarded;
    result.decodedSequence = command.sequence;
    result.movementResult = m_InputAdapter.EnqueueNetworkInput(
        packet.clientId,
        command,
        packet.serverTick,
        packet.recvTimeUnixMs,
        generation);
    return result;
}

AuthoritativeMovementTickReport AuthoritativeMovementCommandIntake::Tick(
    std::uint64_t serverTick,
    float         dtSeconds)
{
    return m_InputAdapter.Tick(serverTick, dtSeconds);
}

std::optional<Vector3> AuthoritativeMovementCommandIntake::GetActorPosition(
    EntityId entityId) const
{
    return m_InputAdapter.GetActorPosition(entityId);
}

std::vector<EntityId> AuthoritativeMovementCommandIntake::ConsumeDirtyEntities()
{
    return m_InputAdapter.ConsumeDirtyEntities();
}

} // namespace SagaEngine::ServerAuthority::Simulation
