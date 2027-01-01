// SPDX-License-Identifier: MPL-2.0
/// @file ZoneServerDiagnostics.cpp
/// @brief The zone server's read-outs, diagnostics, lifecycle records and test
///        hooks.

#include "SagaEngine/ServerAuthority/ZoneServer.h"
#include "SagaEngine/Gameplay/GameplayBinding.h"
#include "SagaEngine/Input/Networking/InputCommandStream.h"
#include "SagaEngine/ServerAuthority/ConnectionManager.h"
#include "SagaEngine/Networking/NetworkTypes.h"
#include "SagaEngine/Simulation/SimulationTick.h"
#include "SagaEngine/Simulation/WorldState.h"
#include "SagaEngine/Core/Log/Log.h"
#include "SagaEngine/Diagnostics/DiagnosticSystem.hpp"

#include "SagaEngine/ECS/Components/TransformComponent.h"
#include "SagaEngine/ECS/ParallelSystemExecutor.h"
#include "SagaEngine/ServerAuthority/Gameplay/GameplayCommandDispatcher.h"
#include <map>


#include <algorithm>
#include <cassert>
#include <chrono>
#include <cmath>
#include <thread>
#include <unordered_set>
namespace SagaEngine::ServerAuthority
{

using namespace std::chrono_literals;

static constexpr const char* kTag = "ZoneServer";

// ─── Queries ──────────────────────────────────────────────────────────────────

bool ZoneServer::IsRunning() const noexcept
{
    return m_running.load(std::memory_order_acquire);
}

uint32_t ZoneServer::GetZoneId() const noexcept
{
    return m_config.zoneId;
}

uint16_t ZoneServer::GetBoundPort() const noexcept
{
    return m_boundPort.load(std::memory_order_relaxed);
}

uint32_t ZoneServer::GetCurrentClientCount() const noexcept
{
    return m_stats.currentClientCount.load(std::memory_order_relaxed);
}

const ZoneServerStats& ZoneServer::GetStats() const noexcept
{
    return m_stats;
}

const ZoneServerConfig& ZoneServer::GetConfig() const noexcept
{
    return m_config;
}

SagaEngine::Simulation::WorldState* ZoneServer::GetWorldState() noexcept
{
    return m_worldState.get();
}

SagaEngine::Replication::ReplicationManager*
ZoneServer::GetReplicationManager() noexcept
{
    return m_replicationManager.get();
}

std::optional<SagaEngine::ServerAuthority::Simulation::ControlledActor>
ZoneServer::FindControlledActor(ClientId clientId) const
{
    if (!m_actorOwnershipRegistry)
        return std::nullopt;

    return m_actorOwnershipRegistry->FindByClient(clientId);
}

// ─── Observer ─────────────────────────────────────────────────────────────────

void ZoneServer::RecordDiagnosticCounter(const char* name, double amount)
{
    if (!m_diagnostics)
        return;

    m_diagnostics->Health().IncrementCounter(name, amount);
}

void ZoneServer::RecordDiagnosticGauge(const char* name, double value)
{
    if (!m_diagnostics)
        return;

    m_diagnostics->Health().SetGauge(name, value);
}

void ZoneServer::RecordDiagnosticTiming(const char* name, double milliseconds)
{
    if (!m_diagnostics)
        return;

    m_diagnostics->Health().RecordTiming(name, milliseconds);
}

void ZoneServer::RecordActiveControlledActorCount()
{
    if (!m_actorOwnershipRegistry)
        return;

    RecordDiagnosticGauge(
        "world.entities.active",
        static_cast<double>(m_actorOwnershipRegistry->Count()));
}

void ZoneServer::RecordMovementIntakeDiagnostics(
    const SagaEngine::ServerAuthority::Simulation::AuthoritativeMovementCommandIntakeResult& result)
{
    using SagaEngine::ServerAuthority::Simulation::AuthoritativeMovementCommandIntakeDecision;
    using SagaEngine::ServerAuthority::Simulation::AuthoritativeMovementDecision;

    if (result.decision ==
        AuthoritativeMovementCommandIntakeDecision::MalformedInput)
    {
        RecordDiagnosticCounter("server.movement.rejected_inputs");
        return;
    }

    if (result.decision !=
        AuthoritativeMovementCommandIntakeDecision::Forwarded)
    {
        return;
    }

    if (result.movementResult.has_value() &&
        result.movementResult->decision == AuthoritativeMovementDecision::Queued)
    {
        RecordDiagnosticCounter("server.movement.accepted_inputs");
        return;
    }

    RecordDiagnosticCounter("server.movement.rejected_inputs");
}

void ZoneServer::RecordTickReliabilityDiagnostics(
    uint64_t tickIndex,
    uint64_t durationUs)
{
    if (!m_diagnostics)
        return;

    RecordDiagnosticTiming(
        "server.tick.ms",
        static_cast<double>(durationUs) / 1000.0);

    if (durationUs <= m_config.maxTickBudgetUs)
        return;

    RecordDiagnosticCounter("server.tick.budget_overruns");
    RecordLifecycleEvent(
        "TickSlow",
        "tick",
        "warning",
        "Server tick exceeded configured budget",
        tickIndex,
        {{"budget_us", std::to_string(m_config.maxTickBudgetUs)},
         {"duration_us", std::to_string(durationUs)}});
    m_diagnostics->Log().Log(
        SagaEngine::Core::Log::Level::Warn,
        kTag,
        "Tick budget overrun",
        {{"zone_id", std::to_string(m_config.zoneId)},
         {"tick", std::to_string(tickIndex)},
         {"duration_us", std::to_string(durationUs)},
         {"budget_us", std::to_string(m_config.maxTickBudgetUs)}});
}

void ZoneServer::RecordLifecycleEvent(
    std::string eventName,
    std::string category,
    std::string severity,
    std::string message,
    uint64_t tick,
    std::vector<std::pair<std::string, std::string>> payload)
{
    if (!m_diagnostics)
        return;

    (void)m_diagnostics->ServerLifecycle().RecordEvent(
        std::move(eventName),
        std::move(category),
        std::move(severity),
        std::move(message),
        m_config.zoneId,
        tick,
        std::move(payload));
}

void ZoneServer::RecordServerStartedLifecycle(uint64_t tick)
{
    if (!m_diagnostics)
        return;

    uint64_t recordId = 0;
    {
        std::lock_guard<std::mutex> lock(m_lifecycleRecordMutex);
        recordId = m_serverLifecycleRecordId;
    }

    if (recordId == 0)
    {
        recordId = m_diagnostics->ServerLifecycle().CreateRecord(
            "Server",
            m_config.zoneId,
            m_config.zoneId,
            0,
            tick,
            "running",
            m_config.zoneName);
        if (recordId != 0)
        {
            std::lock_guard<std::mutex> lock(m_lifecycleRecordMutex);
            m_serverLifecycleRecordId = recordId;
        }
    }

    RecordLifecycleEvent(
        "ServerStarted",
        "server",
        "info",
        "Zone server started",
        tick,
        {{"bound_port", std::to_string(m_boundPort.load())},
         {"record_id", std::to_string(recordId)},
         {"zone_name", m_config.zoneName}});
}

void ZoneServer::RecordServerStoppedLifecycle(uint64_t tick)
{
    if (!m_diagnostics)
        return;

    uint64_t recordId = 0;
    {
        std::lock_guard<std::mutex> lock(m_lifecycleRecordMutex);
        recordId = m_serverLifecycleRecordId;
        m_serverLifecycleRecordId = 0;
    }

    if (recordId != 0)
    {
        (void)m_diagnostics->ServerLifecycle().DestroyRecord(
            recordId,
            tick,
            "stopped");
    }

    RecordLifecycleEvent(
        "ServerStopped",
        "server",
        "info",
        "Zone server stopped",
        tick,
        {{"record_id", std::to_string(recordId)}});
}

void ZoneServer::RecordShutdownRequestedLifecycle(uint64_t tick)
{
    if (!m_diagnostics)
        return;

    RecordLifecycleEvent(
        "ServerShutdownRequested",
        "server",
        "info",
        "Zone server shutdown requested",
        tick,
        {{"zone_name", m_config.zoneName}});
    (void)m_diagnostics->ServerLifecycle().EmitLifetimeLeakEventsForActiveRecords(
        m_config.zoneId,
        tick);
}

void ZoneServer::RecordSessionConnectedLifecycle(ClientId clientId, uint64_t tick)
{
    if (!m_diagnostics)
        return;

    uint64_t recordId = 0;
    {
        std::lock_guard<std::mutex> lock(m_lifecycleRecordMutex);
        const auto it = m_sessionLifecycleRecordIds.find(clientId);
        if (it != m_sessionLifecycleRecordIds.end())
        {
            recordId = it->second;
        }
    }

    if (recordId == 0)
    {
        recordId = m_diagnostics->ServerLifecycle().CreateRecord(
            "SessionConnection",
            m_config.zoneId,
            clientId,
            FindSessionLifecycleRecordId(0),
            tick,
            "connected",
            "client:" + std::to_string(clientId));
        if (recordId != 0)
        {
            std::lock_guard<std::mutex> lock(m_lifecycleRecordMutex);
            m_sessionLifecycleRecordIds[clientId] = recordId;
        }
    }

    RecordLifecycleEvent(
        "SessionConnected",
        "session",
        "info",
        "Client session connected",
        tick,
        {{"client_id", std::to_string(clientId)},
         {"record_id", std::to_string(recordId)}});
}

void ZoneServer::RecordSessionDisconnectedLifecycle(ClientId clientId, uint64_t tick)
{
    if (!m_diagnostics)
        return;

    uint64_t recordId = 0;
    {
        std::lock_guard<std::mutex> lock(m_lifecycleRecordMutex);
        const auto it = m_sessionLifecycleRecordIds.find(clientId);
        if (it != m_sessionLifecycleRecordIds.end())
        {
            recordId = it->second;
            m_sessionLifecycleRecordIds.erase(it);
        }
    }

    if (recordId != 0)
    {
        (void)m_diagnostics->ServerLifecycle().DestroyRecord(
            recordId,
            tick,
            "disconnected");
    }
    else
    {
        (void)m_diagnostics->ServerLifecycle().DestroyActiveRecordByExternalId(
            "SessionConnection",
            m_config.zoneId,
            clientId,
            tick,
            "disconnected");
    }

    RecordLifecycleEvent(
        "SessionDisconnected",
        "session",
        "info",
        "Client session disconnected",
        tick,
        {{"client_id", std::to_string(clientId)},
         {"record_id", std::to_string(recordId)}});
}

void ZoneServer::RecordEntityCreatedLifecycle(
    ClientId clientId,
    SagaEngine::ServerAuthority::Simulation::EntityId entityId,
    uint64_t tick)
{
    if (!m_diagnostics)
        return;

    const uint64_t ownerRecordId = FindSessionLifecycleRecordId(clientId);
    const uint64_t recordId = m_diagnostics->ServerLifecycle().CreateRecord(
        "Entity",
        m_config.zoneId,
        entityId,
        ownerRecordId,
        tick,
        "active",
        "entity:" + std::to_string(entityId));
    if (recordId != 0)
    {
        std::lock_guard<std::mutex> lock(m_lifecycleRecordMutex);
        m_entityLifecycleRecordIdsByClient[clientId] = recordId;
    }

    RecordLifecycleEvent(
        "EntityCreated",
        "entity",
        "info",
        "Controlled entity created",
        tick,
        {{"client_id", std::to_string(clientId)},
         {"entity_id", std::to_string(entityId)},
         {"owner_record_id", std::to_string(ownerRecordId)},
         {"record_id", std::to_string(recordId)}});
}

void ZoneServer::RecordEntityDestroyedLifecycle(
    ClientId clientId,
    SagaEngine::ServerAuthority::Simulation::EntityId entityId,
    uint64_t tick)
{
    if (!m_diagnostics)
        return;

    uint64_t recordId = 0;
    {
        std::lock_guard<std::mutex> lock(m_lifecycleRecordMutex);
        const auto it = m_entityLifecycleRecordIdsByClient.find(clientId);
        if (it != m_entityLifecycleRecordIdsByClient.end())
        {
            recordId = it->second;
            m_entityLifecycleRecordIdsByClient.erase(it);
        }
    }

    if (recordId != 0)
    {
        (void)m_diagnostics->ServerLifecycle().DestroyRecord(
            recordId,
            tick,
            "destroyed");
    }
    else
    {
        (void)m_diagnostics->ServerLifecycle().DestroyActiveRecordByExternalId(
            "Entity",
            m_config.zoneId,
            entityId,
            tick,
            "destroyed");
    }

    RecordLifecycleEvent(
        "EntityDestroyed",
        "entity",
        "info",
        "Controlled entity destroyed",
        tick,
        {{"client_id", std::to_string(clientId)},
         {"entity_id", std::to_string(entityId)},
         {"record_id", std::to_string(recordId)}});
}

uint64_t ZoneServer::FindSessionLifecycleRecordId(ClientId clientId) const
{
    if (clientId == 0)
    {
        std::lock_guard<std::mutex> lock(m_lifecycleRecordMutex);
        return m_serverLifecycleRecordId;
    }

    std::lock_guard<std::mutex> lock(m_lifecycleRecordMutex);
    const auto it = m_sessionLifecycleRecordIds.find(clientId);
    return it == m_sessionLifecycleRecordIds.end() ? 0 : it->second;
}

// ─── Tick injection (tests) ───────────────────────────────────────────────────

void ZoneServer::ForceTick(double wallDeltaSeconds)
{
    assert(!m_running.load(std::memory_order_relaxed) &&
           "ForceTick must not be called while Run() is active");

    const uint32_t ticks = m_simTick->Advance(wallDeltaSeconds);
    for (uint32_t t = 0; t < ticks; ++t)
        ExecuteTick(m_simTick->CurrentTick() - (ticks - 1 - t),
                    m_simTick->FixedDelta());
}

::SagaEngine::Networking::ServerPacketNormalizationStatus
ZoneServer::ProcessRawInboundPacketForTesting(
    ClientId clientId, const std::uint8_t* data, std::size_t size)
{
    return ProcessRawInboundPacket(clientId, data, size, m_simTick ? m_simTick->CurrentTick() : 0);
}

SagaEngine::ServerAuthority::Simulation::AuthoritativeMovementTickReport
ZoneServer::TickMovementForTesting(uint64_t tickIndex, double fixedDelta)
{
    return TickMovementAuthority(tickIndex, fixedDelta);
}

std::optional<SagaEngine::ServerAuthority::Simulation::Vector3>
ZoneServer::GetControlledActorPositionForTesting(
    SagaEngine::ServerAuthority::Simulation::EntityId entityId) const
{
    if (!m_movementCommandIntake)
        return std::nullopt;

    return m_movementCommandIntake->GetActorPosition(entityId);
}

std::optional<
    SagaEngine::ServerAuthority::Simulation::AuthoritativeMovementCommandIntakeResult>
ZoneServer::GetLastMovementIntakeResultForTesting() const
{
    std::lock_guard<std::mutex> lock(m_movementAuthorityMutex);
    return m_lastMovementIntakeResult;
}

std::vector<SagaEngine::Replication::MovementDirtyReplicationIntent>
ZoneServer::ConsumeMovementDirtyReplicationIntentsForTesting()
{
    if (!m_movementDirtyReplicationBridge)
        return {};

    return m_movementDirtyReplicationBridge->ConsumeDirtyMovementIntents();
}

std::size_t
ZoneServer::GetPendingMovementDirtyReplicationIntentCountForTesting() const
{
    if (!m_movementDirtyReplicationBridge)
        return 0;

    return m_movementDirtyReplicationBridge->PendingCount();
}

void ZoneServer::RecordTickDurationForTesting(uint64_t tickIndex, uint64_t durationUs)
{
    RecordTickReliabilityDiagnostics(tickIndex, durationUs);
}

void ZoneServer::RecordServerStartedForTesting()
{
    RecordServerStartedLifecycle();
}

void ZoneServer::RecordSessionConnectedForTesting(ClientId clientId)
{
    RecordSessionConnectedLifecycle(clientId);
}

void ZoneServer::RecordSessionDisconnectedForTesting(ClientId clientId)
{
    RecordSessionDisconnectedLifecycle(clientId);
}

} // namespace SagaEngine::ServerAuthority
