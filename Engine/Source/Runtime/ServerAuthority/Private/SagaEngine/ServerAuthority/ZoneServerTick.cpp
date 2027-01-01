// SPDX-License-Identifier: MPL-2.0
/// @file ZoneServerTick.cpp
/// @brief The zone server's tick: the loop, stepping the simulation, raw
///        inbound packets, moving the world and the tick statistics.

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

// ─── Tick loop ────────────────────────────────────────────────────────────────

void ZoneServer::TickLoop()
{
    LOG_INFO(kTag, "Tick loop started — %u Hz on zone %u", m_config.tickRateHz, m_config.zoneId);

    m_simTick->Reset();
    auto previous = std::chrono::steady_clock::now();

    while (!m_shutdownRequested.load(std::memory_order_acquire))
    {

        // ── Advance time accumulator ─────────────────────────────────────────

        const auto deadline = m_simTick->NextTickDeadline();
        std::this_thread::sleep_until(deadline);

        const auto wakeTime = std::chrono::steady_clock::now();
        const double wallDelta = std::chrono::duration<double>(wakeTime - previous).count();
        previous = wakeTime;

        const uint32_t ticksToRun = m_simTick->Advance(wallDelta);

        for (uint32_t t = 0; t < ticksToRun; ++t)
        {
            const uint64_t tickIndex = m_simTick->CurrentTick() - (ticksToRun - 1 - t);
            ExecuteTick(tickIndex, m_simTick->FixedDelta());
        }

        // ── Stats & logging ───────────────────────────────────────────────────

        const auto now = std::chrono::steady_clock::now();
        const auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
            now - m_lastStatsLog).count();

        if (static_cast<uint32_t>(elapsedMs) >= m_config.statsIntervalMs)
        {
            LogPeriodicStats();
            m_lastStatsLog = now;
        }
    }

    LOG_INFO(kTag, "Tick loop exiting — zone %u", m_config.zoneId);
}

void ZoneServer::ExecuteTick(uint64_t tickIndex, double fixedDelta)
{
    const auto tickStart = std::chrono::steady_clock::now();

    // ── Step 1: drain inbound input packets ─────────────────────────────────
    DrainInputPackets(tickIndex);

    // ── Step 2: step authoritative simulation ────────────────────────────────
    StepSimulation(tickIndex, fixedDelta);

    // ── Step 3: flush replication to all connected clients ──────────────────
    FlushReplication(tickIndex);

    // ── Step 4: pump pending Asio I/O without blocking ─────────────────────
    PumpNetworkIO();

    // ── Step 5: tick accounting ──────────────────────────────────────────────
    m_stats.totalTicksProcessed.fetch_add(1, std::memory_order_relaxed);

    const uint64_t durationUs = static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now() - tickStart).count());

    UpdateTickStats(durationUs);
    RecordTickReliabilityDiagnostics(tickIndex, durationUs);

    if (durationUs > m_config.maxTickBudgetUs)
    {
        m_stats.totalTickBudgetOverruns.fetch_add(1, std::memory_order_relaxed);
        ForEachListener([&](auto* listener) { listener->OnTickBudgetOverrun(tickIndex, durationUs); });
        NotifyTickCompleted(tickIndex, durationUs);
        LOG_WARN(kTag, "Tick %llu budget overrun: %llu µs (budget %u µs)",
                 static_cast<unsigned long long>(tickIndex),
                 static_cast<unsigned long long>(durationUs),
                 m_config.maxTickBudgetUs);
    }
    else
    {
        NotifyTickCompleted(tickIndex, durationUs);
    }
}

::SagaEngine::Networking::ServerPacketNormalizationStatus
ZoneServer::ProcessRawInboundPacket(
    ClientId clientId, const std::uint8_t* data, std::size_t size, uint64_t tickIndex)
{
    const auto result = ::SagaEngine::Networking::NormalizeServerPacketFrame(
        clientId, data, size);
    if (!result.Succeeded())
    {
        m_stats.totalPacketsRejected.fetch_add(1, std::memory_order_relaxed);
        RecordDiagnosticCounter("server.packets.rejected");
        if (m_config.enableDetailedPacketLog)
        {
            LOG_WARN(kTag,
                     "Rejected inbound frame from client %llu: status=%u, bytes=%zu",
                     static_cast<unsigned long long>(clientId),
                     static_cast<unsigned>(result.status),
                     size);
        }
        return result.status;
    }

    m_stats.totalPacketsNormalized.fetch_add(1, std::memory_order_relaxed);
    HandleNormalizedInboundPacket(result.packet, tickIndex);
    return result.status;
}

void ZoneServer::StepSimulation(uint64_t tickIndex, double fixedDelta)
{
    (void)TickMovementAuthority(tickIndex, fixedDelta);

    if (!m_worldState)
        return;

    SyncMovementToWorld();
    CommitInteractions(fixedDelta);
}

void ZoneServer::SyncMovementToWorld()
{
    // Disconnect and reassignment may run on an I/O thread.
    std::lock_guard lock(m_movementAuthorityMutex);
    for (const auto& intent : m_movementDirtyReplicationBridge->ConsumeDirtyMovementIntents())
    {
        const auto owner = m_actorOwnershipRegistry->FindByEntity(intent.entityId);
        if (!owner || (owner->actor.IsValid() && !m_worldState->IsValid(owner->actor))) continue;
        const auto pos = m_movementCommandIntake->GetActorPosition(intent.entityId);
        if (!pos) continue;
        const Math::Vec3 current{pos->x, pos->y, pos->z};
        if (owner->actor.IsValid() &&
            ECS::ComponentRegistry::Instance().IsRegistered<ECS::TransformComponent>())
        {
            auto* transform = m_worldState->GetComponent<ECS::TransformComponent>(intent.entityId);
            if (transform)
            {
                transform->transform.position = current;
                transform->MarkPositionDirty();
                m_worldState->MarkModified<ECS::TransformComponent>(owner->actor);
            }
        }
        m_interestManager->UpdateEntityPosition(intent.entityId, {current.x, current.y, current.z});
        m_replicationManager->MarkComponentDirty(intent.entityId, ECS::TransformComponent::kTypeId);
    }
}

// ─── Stats ────────────────────────────────────────────────────────────────────

void ZoneServer::UpdateTickStats(uint64_t durationUs)
{
    m_stats.lastTickDurationUs.store(durationUs, std::memory_order_relaxed);

    if (durationUs > m_stats.peakTickDurationUs.load(std::memory_order_relaxed))
        m_stats.peakTickDurationUs.store(durationUs, std::memory_order_relaxed);

    m_tickDurationAccumUs += durationUs;
    ++m_tickDurationSampleCount;

    if (m_tickDurationSampleCount >= kTickDurationWindowSize)
    {
        m_stats.averageTickDurationUs.store(
            m_tickDurationAccumUs / m_tickDurationSampleCount,
            std::memory_order_relaxed);
        m_tickDurationAccumUs      = 0;
        m_tickDurationSampleCount  = 0;
    }
}

void ZoneServer::LogPeriodicStats()
{
    LOG_INFO(kTag,
        "Zone %u stats — tick: %llu | clients: %u | pkts tx: %llu | pkts rx: %llu "
        "| pkts normalized: %llu | pkts rejected: %llu | bytes tx: %llu | bytes rx: %llu "
        "| avg tick: %llu µs | peak tick: %llu µs | budget overruns: %llu",
        m_config.zoneId,
        static_cast<unsigned long long>(m_stats.totalTicksProcessed.load()),
        m_stats.currentClientCount.load(),
        static_cast<unsigned long long>(m_stats.totalPacketsSent.load()),
        static_cast<unsigned long long>(m_stats.totalPacketsReceived.load()),
        static_cast<unsigned long long>(m_stats.totalPacketsNormalized.load()),
        static_cast<unsigned long long>(m_stats.totalPacketsRejected.load()),
        static_cast<unsigned long long>(m_stats.totalBytesSent.load()),
        static_cast<unsigned long long>(m_stats.totalBytesReceived.load()),
        static_cast<unsigned long long>(m_stats.averageTickDurationUs.load()),
        static_cast<unsigned long long>(m_stats.peakTickDurationUs.load()),
        static_cast<unsigned long long>(m_stats.totalTickBudgetOverruns.load()));
}

} // namespace SagaEngine::ServerAuthority
