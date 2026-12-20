// SPDX-License-Identifier: MPL-2.0
/// @file WorldNode.cpp
/// @brief World simulation, relevance and per-session ECS snapshot generation.

#include "SagaEngine/World/WorldNode.h"
#include <cmath>
#include "SagaEngine/Core/Time/Time.h"
#include "SagaEngine/Core/Log/Log.h"
#include "SagaEngine/Math/Vec3.h"
#include "SagaEngine/Replication/EcsSnapshotCodec.h"
#include "SagaEngine/ECS/Components/TransformComponent.h"

#include <algorithm>
#include <map>
#include <chrono>
#include <cfloat>
#include <exception>

namespace SagaEngine::World {

using namespace std::chrono;

static constexpr const char* kTag = "WorldNode";

// ─── Bandwidth constants ────────────────────────────────────────────────────

/// Distance threshold for spatial interest (world units).
static constexpr float kSpatialInterestRadius = 128.0f;

struct WorldNode::SnapshotBuildState
{
    using Baseline = std::map<EntityId, Replication::EntityDelta>;
    std::unordered_map<uint64_t, Baseline> clients;
};

WorldNode::WorldNode() = default;

WorldNode::~WorldNode() = default;

// ─── Lifecycle ──────────────────────────────────────────────────────────────

bool WorldNode::Init(const WorldNodeConfig& config) noexcept
{
    if (!std::isfinite(config.worldTickHz) || config.worldTickHz < 1 ||
        config.worldTickHz > 1000000 || std::floor(config.worldTickHz) != config.worldTickHz)
        return false;
    if (!m_eventStream.Close()) return false;
    if (m_snapshotBuilder) Shutdown();
    m_scheduler.Reset(static_cast<uint32_t>(config.worldTickHz));
    m_eventStream.ResetHistory();
    m_world = std::make_unique<WorldState>();
    m_config = config;
    m_worldTick = 0;
    m_stats = WorldNodeStats{};
    m_nextSessionId = 1;

    // Register default simulation domains.
    RegisterDomain(SimDomainType::Combat,   "Combat",   60);
    RegisterDomain(SimDomainType::Movement, "Movement", 20);
    RegisterDomain(SimDomainType::Economy,  "Economy",   1);
    RegisterDomain(SimDomainType::Politics, "Politics",  0);  // Event-driven
    RegisterDomain(SimDomainType::Ecology,  "Ecology",   0);  // Event-driven
    RegisterDomain(SimDomainType::Narrative,"Narrative",  0);  // Event-driven

    m_snapshotBuilder = std::make_unique<SnapshotBuildState>();

    LOG_INFO(kTag, "WorldNode '%s' initialized. Tick rate: %.0f Hz, max clients: %u",
             m_config.nodeId.c_str(), m_config.worldTickHz, m_config.maxClients);
    return true;
}

void WorldNode::Shutdown() noexcept
{
    LOG_INFO(kTag, "WorldNode shutting down. Ticks completed: %llu",
             static_cast<unsigned long long>(m_stats.ticksCompleted));

    m_clients.clear();
    m_cells.clear();
    m_entityCells.clear();
    m_entityDirtyStates.clear();
    m_snapshotBuilder.reset();
}

void WorldNode::Tick() noexcept
{
    const auto tickStart = steady_clock::now();
    m_worldTick++;

    // Step 1: Drain client input.
    DrainInput();

    // Step 2: Step the simulation (ECS systems run here).
    StepSimulation();

    // Step 3: Fire domains at their scheduled rates.
    FireDomains();

    // Step 4: Update the relevance graph.
    UpdateRelevance();

    // Step 5: Replicate state to clients.
    ReplicateToClients();

    // Step 6: Flush cell events to the event stream.
    FlushEvents();
    if (!m_eventStream.FlushPending()) LOG_ERROR(kTag, "Event journal flush failed");

    const auto tickEnd = steady_clock::now();
    m_stats.tickDurationMs = static_cast<float>(
        duration_cast<microseconds>(tickEnd - tickStart).count()) / 1000.0f;
    m_stats.lastTickWorldTick = m_worldTick;
    m_stats.ticksCompleted++;
}

SimCell* WorldNode::GetOrCreateCell(SimCellId id) noexcept
{
    const auto key = PackCellCoord(id);
    auto it = m_cells.find(key);
    if (it != m_cells.end())
        return &it->second;

    // Create new cell.
    SimCellFootprint fp;
    fp.centre = Vec3(
        (static_cast<float>(id.worldX) + 0.5f) * m_config.cellSize,
        0.0f,
        (static_cast<float>(id.worldZ) + 0.5f) * m_config.cellSize);
    fp.halfExtents = Vec3(m_config.cellSize * 0.5f, 256.0f, m_config.cellSize * 0.5f);

    auto [newIt, inserted] = m_cells.emplace(key, SimCell(id, std::move(fp)));
    if (inserted)
    {
        m_stats.cellsActive = m_cells.size();
        newIt->second.SetState(SimCellState::Loading);

        // Append cell creation event.
        WorldEvent evt;
        evt.type      = WorldEventType::CellCreated;
        evt.cellId    = id;
        evt.worldTick = m_worldTick;
        evt.timestampUs = static_cast<uint64_t>(
            duration_cast<microseconds>(steady_clock::now().time_since_epoch()).count());
        m_eventStream.Append(std::move(evt));
    }

    return &newIt->second;
}

SimCell* WorldNode::GetCell(SimCellId id) noexcept
{
    const auto key = PackCellCoord(id);
    auto it = m_cells.find(key);
    return it != m_cells.end() ? &it->second : nullptr;
}

const SimCell* WorldNode::GetCell(SimCellId id) const noexcept
{
    const auto key = PackCellCoord(id);
    auto it = m_cells.find(key);
    return it != m_cells.end() ? &it->second : nullptr;
}

void WorldNode::RemoveCell(SimCellId id) noexcept
{
    const auto key = PackCellCoord(id);

    // Remove all entities in this cell.
    auto it = m_cells.find(key);
    if (it != m_cells.end())
    {
        for (EntityId eid : it->second.Entities())
        {
            m_entityCells.erase(eid);
            m_entityDirtyStates.erase(eid);
        }
        m_stats.entitiesTotal = m_entityCells.size();

        m_cells.erase(it);
        m_stats.cellsActive = m_cells.size();

        m_scheduler.UnregisterCellAll(id);
    }
}

void WorldNode::SpawnEntity(EntityId id, SimCellId cellId) noexcept
{
    if (m_entityCells.contains(id)) return;
    SimCell* cell = GetOrCreateCell(cellId);
    if (!cell)
        return;

    cell->AddEntity(id, SimCell::Kind::Other, false);
    m_entityCells[id] = PackCellCoord(cellId);
    m_stats.entitiesTotal = m_entityCells.size();

    WorldEvent evt;
    evt.type      = WorldEventType::EntitySpawned;
    evt.cellId    = cellId;
    evt.entityId  = id;
    evt.worldTick = m_worldTick;
    evt.timestampUs = static_cast<uint64_t>(
        duration_cast<microseconds>(steady_clock::now().time_since_epoch()).count());
    m_eventStream.Append(std::move(evt));
}

void WorldNode::DespawnEntity(EntityId id) noexcept
{
    auto it = m_entityCells.find(id);
    if (it == m_entityCells.end())
        return;

    const SimCellId cellId = UnpackCellCoord(it->second);
    SimCell* cell = GetCell(cellId);
    if (cell)
        cell->RemoveEntity(id, false);

    m_entityCells.erase(it);
    m_entityDirtyStates.erase(id);
    m_stats.entitiesTotal = m_entityCells.size();

    WorldEvent evt;
    evt.type      = WorldEventType::EntityDespawned;
    evt.cellId    = cellId;
    evt.entityId  = id;
    evt.worldTick = m_worldTick;
    evt.timestampUs = static_cast<uint64_t>(
        duration_cast<microseconds>(steady_clock::now().time_since_epoch()).count());
    m_eventStream.Append(std::move(evt));
}

void WorldNode::MoveEntity(EntityId id, SimCellId fromCell, SimCellId toCell) noexcept
{
    auto it = m_entityCells.find(id);
    if (it == m_entityCells.end())
        return;

    if (it->second != PackCellCoord(fromCell) || fromCell == toCell) return;
    auto* oldCell = GetCell(fromCell);
    if (!oldCell || !oldCell->HasEntity(id)) return;
    auto* newCell = GetOrCreateCell(toCell);
    if (!newCell) return;
    newCell->AddEntity(id, oldCell->KindOf(id), false);
    oldCell->RemoveEntity(id, false);
    it->second = PackCellCoord(toCell);

    WorldEvent evt;
    evt.type      = WorldEventType::EntityMoved;
    evt.cellId    = toCell;
    evt.entityId  = id;
    evt.worldTick = m_worldTick;
    evt.timestampUs = static_cast<uint64_t>(
        duration_cast<microseconds>(steady_clock::now().time_since_epoch()).count());
    m_eventStream.Append(std::move(evt));
}

SimCell* WorldNode::GetEntityCell(EntityId id) noexcept
{
    auto it = m_entityCells.find(id);
    if (it == m_entityCells.end())
        return nullptr;
    return GetCell(UnpackCellCoord(it->second));
}

uint64_t WorldNode::AddClientSession(EntityId controlledEntity) noexcept
{
    if (m_clients.size() >= m_config.maxClients) return 0;
    const uint64_t sid = m_nextSessionId++;
    ClientSession session;
    session.sessionId        = sid;
    session.controlledEntity = controlledEntity;
    session.needsFullSnapshot = true;
    m_clients[sid] = std::move(session);
    m_stats.clientsConnected = m_clients.size();

    WorldEvent evt;
    evt.type      = WorldEventType::PlayerConnected;
    evt.entityId  = controlledEntity;
    evt.worldTick = m_worldTick;
    evt.timestampUs = static_cast<uint64_t>(
        duration_cast<microseconds>(steady_clock::now().time_since_epoch()).count());
    m_eventStream.Append(std::move(evt));

    return sid;
}

void WorldNode::RemoveClientSession(uint64_t sessionId) noexcept
{
    auto it = m_clients.find(sessionId);
    if (it != m_clients.end())
    {
        WorldEvent evt;
        evt.type      = WorldEventType::PlayerDisconnected;
        evt.entityId  = it->second.controlledEntity;
        evt.worldTick = m_worldTick;
        evt.timestampUs = static_cast<uint64_t>(
            duration_cast<microseconds>(steady_clock::now().time_since_epoch()).count());
        m_eventStream.Append(std::move(evt));

        if (m_snapshotBuilder) m_snapshotBuilder->clients.erase(sessionId);
        m_clients.erase(it);
        m_stats.clientsConnected = m_clients.size();
    }
}

ClientSession* WorldNode::GetClientSession(uint64_t id) noexcept
{
    auto it = m_clients.find(id);
    return it != m_clients.end() ? &it->second : nullptr;
}

bool WorldNode::ReplicateToClient(uint64_t sessionId) noexcept
{
    auto* session = GetClientSession(sessionId);
    if (!session)
        return false;

    const auto player = session->controlledEntity;
    if (!m_snapshotBuilder || player == ECS::INVALID_ENTITY_ID) return false;
    try
    {
        return BuildSnapshot(*session, FilterByDistance(player, m_relevanceGraph.Query(player, 0.01f)));
    }
    catch (const std::exception& error)
    {
        LOG_ERROR(kTag, "Snapshot failed: %s", error.what());
        return false;
    }
}

void WorldNode::AppendEvent(WorldEvent evt) noexcept
{
    evt.worldTick = m_worldTick;
    m_eventStream.Append(std::move(evt));
    m_stats.eventsAppended = m_eventStream.EventCount();
}

void WorldNode::RegisterDomain(SimDomainType type, const char* name,
                                  uint32_t ticksPerSecond) noexcept
{
    m_scheduler.RegisterDomain(type, name, ticksPerSecond);
}

// ─── Input drain ────────────────────────────────────────────────────────────

/// Pull pending InputCommand packets from client sessions and queue them
/// for ECS system processing. Commands are validated and attached to the
/// controlled entity for the current tick.
///
/// External API mapping: SagaEngine::Input::InputCommand → ECS command buffer
void WorldNode::DrainInput() noexcept
{
    // For the vertical slice, client input is applied directly in the test
    // server's HandleInputPacket. This function serves as the integration
    // point for production networking where InputCommand packets arrive via
    // the transport layer and must be validated before ECS dispatch.
    //
    // Production implementation steps:
    // 1. Poll each ClientSession's input queue (populated by NetworkTransport)
    // 2. Validate command sequence numbers against last-acked tick
    // 3. Attach validated commands to the controlled entity's command buffer
    // 4. Discard stale/duplicate commands to prevent replay attacks
    //
    // For now, this is a no-op placeholder that maintains the tick-stage
    // structure while the networking integration is finalized.
    for (auto& [sid, session] : m_clients)
    {
        // Suppress unused warning; actual input polling happens via
        // NetworkTransport callbacks in production builds.
        (void)session;
    }
}

// ─── Simulation step ────────────────────────────────────────────────────────

/// Execute registered ECS systems on the world state.
/// For the vertical slice, simulation is driven by Authority::Tick() externally.
/// This stub maintains the tick-stage structure; production integration wires
/// Authority into the WorldNode lifecycle.
///
/// External API mapping: SagaEngine::Simulation::Authority::Tick() → system dispatch
void WorldNode::StepSimulation() noexcept
{
    // Vertical slice: simulation systems are executed by the test server's
    // Authority instance (not owned by WorldNode yet). This function serves
    // as the integration hook for production where WorldNode will own an
    // Authority member and call:
    //
    //   const float dt = 1.0f / m_config.worldTickHz;
    //   m_authority.Tick(m_worldTick, dt, m_inputProcessor.GetEntries());
    //
    // For now, entity state mutations happen in HandleInputPacket (test server)
    // and via direct WorldState access in integration tests.
    //
    // Production checklist:
    //   1. Add `std::unique_ptr<Authority> m_authority;` to WorldNode private members
    //   2. Instantiate in Init(): m_authority = std::make_unique<Authority>();
    //   3. Register systems: m_authority->RegisterSystem(std::make_unique<MovementSystem>());
    //   4. Wire ServerInputProcessor to supply ClientTickEntry span
    //   5. Call m_authority->Tick() here with validated inputs
    //
    // Until then, this is a documented no-op that preserves determinism
    // by not mutating state unexpectedly.
    (void)m_world; // Suppress unused warning; state is driven externally in vertical slice.
}

void WorldNode::FireDomains() noexcept
{
    std::vector<SimDomainType> firing;
    m_scheduler.Tick(m_worldTick, firing);

    if (firing.empty() || !m_domainDispatcher)
        return;

    for (SimDomainType domain : firing)
    {
        const auto& cells = m_scheduler.GetDomainCells(domain);
        for (const auto& cellId : cells)
        {
            SimCell* cell = GetCell(cellId);
            if (!cell || cell->State() != SimCellState::Active)
                continue;

            const auto* desc = m_scheduler.GetDomain(domain);
            float subTick = 0.0f;
            if (desc)
            {
                const auto& stats = m_scheduler.GetDomainStats(domain);
                subTick = stats.subTickAccumulator;
            }

            m_domainDispatcher(domain, *cell, subTick);
        }
    }
}

void WorldNode::UpdateRelevance() noexcept
{
    // Collect all entities and hand them to the relevance graph.
    std::vector<EntityId> entities;
    entities.reserve(m_entityCells.size());
    for (const auto& [id, _] : m_entityCells)
        entities.push_back(id);

    m_relevanceGraph.SetEntityList(std::move(entities));

    // Full rebuild every tick for now — in production this would use
    // IncrementalUpdate() for large worlds or run at a lower frequency.
    m_relevanceGraph.Rebuild();

    m_stats.relevanceQueries += 1;
}

void WorldNode::ReplicateToClients() noexcept
{
    for (const auto& [sid, _] : m_clients)
        ReplicateToClient(sid);
}

void WorldNode::FlushEvents() noexcept
{
    // Drain cell events to the global event stream.
    for (auto& [key, cell] : m_cells)
    {
        auto events = cell.DrainEvents();
        const SimCellId cellId = UnpackCellCoord(key);
        for (auto& evt : events)
        {
            WorldEvent we;
            switch (evt.type)
            {
                case SimCellEventType::Created: we.type = WorldEventType::CellCreated; break;
                case SimCellEventType::EntitiesLoaded: we.type = WorldEventType::CellLoaded; break;
                case SimCellEventType::Activated: we.type = WorldEventType::CellActive; break;
                case SimCellEventType::Dormant: we.type = WorldEventType::CellDormant; break;
                case SimCellEventType::EntitySpawned: we.type = WorldEventType::EntitySpawned; break;
                case SimCellEventType::EntityDespawned: we.type = WorldEventType::EntityDespawned; break;
                case SimCellEventType::SplitInitiated:
                case SimCellEventType::SplitCompleted: we.type = WorldEventType::CellSplit; break;
                case SimCellEventType::MergeInitiated:
                case SimCellEventType::MergeCompleted: we.type = WorldEventType::CellMerge; break;
                case SimCellEventType::MigrateStarted:
                case SimCellEventType::MigrateComplete: we.type = WorldEventType::CellMigrate; break;
                case SimCellEventType::TickDomain: we.type = WorldEventType::DomainTick; break;
            }
            we.cellId    = cellId;
            we.entityId  = evt.entityId;
            we.worldTick = m_worldTick;
            we.timestampUs = evt.timestamp;
            we.data      = evt.data;
            m_eventStream.Append(std::move(we));
        }
    }
    m_stats.eventsAppended = m_eventStream.EventCount();
}

// ─── Full snapshot generation ───────────────────────────────────────────────

bool WorldNode::BuildSnapshot(ClientSession& session, std::vector<EntityId> entities)
{
    auto& previous = m_snapshotBuilder->clients[session.sessionId];
    SnapshotBuildState::Baseline current;
    const auto tick = std::max(m_worldTick, session.lastSentTick + 1);
    Replication::DeltaSnapshotBuilder builder;
    builder.BeginSnapshot(session.sessionId, tick, tick, session.lastSentTick);
    bool full = session.needsFullSnapshot;
    std::sort(entities.begin(), entities.end());
    entities.erase(std::unique(entities.begin(), entities.end()), entities.end());

    // each client saw a different last tick so one send cant clear changes for everyone
    for (const auto id : entities)
    {
        const auto handle = m_world->Resolve(id);
        if (!handle.IsValid() || !m_entityCells.contains(id)) continue;
        Replication::EntityDelta image;
        if (!Replication::CaptureEntity(*m_world, handle, image)) return false;
        const auto old = previous.find(id);
        if (image.components.empty() && old == previous.end()) continue;
        current.emplace(id, std::move(image));
    }

    if (!full)
    {
        for (const auto& [id, old] : previous)
        {
            if (current.contains(id)) continue;
            const auto handle = m_world->Resolve(id);
            if (!handle.IsValid() || !m_entityCells.contains(id) || handle.version != old.generation)
                builder.AddTombstone(id, old.generation);
            else
            {
                // leaving interest isnt a despawn the same id can come back
                auto& hidden = current[id];
                hidden.entityId = id;
                hidden.generation = old.generation;
                hidden.isNew = true;
            }
        }
        for (const auto& [id, image] : current)
        {
            const auto old = previous.find(id);
            auto patch = Replication::CompareImage(image, old == previous.end() ? nullptr : &old->second);
            if (patch.isNew || !patch.components.empty()) builder.AddEntity(patch);
        }
    }

    std::vector<uint8_t> packet;
    if (!full)
    {
        auto chunks = builder.Finalize();
        if (chunks.empty()) return false;
        // the apply pipeline accepts one packet per tick
        if (chunks.size() == 1 && chunks.front().size() <= Replication::kMaxSnapshotBytes)
            packet = std::move(chunks.front());
        else
            full = true;
    }
    if (full)
    {
        if (current.empty() && previous.empty()) return false;
        builder.BeginSnapshot(session.sessionId, tick, tick, 0);
        for (const auto& [id, image] : current) builder.AddEntity(image);
        packet = builder.FinalizeFull();
        if (packet.empty()) return false;
    }

    previous.swap(current);
    session.snapshotBytes = std::move(packet);
    session.snapshotIsDelta = !full;
    session.needsFullSnapshot = false;
    session.lastSentTick = tick;
    if (full) ++m_stats.snapshotsSent;
    else ++m_stats.deltasSent;
    return true;
}

float WorldNode::GetEntityDistanceSq(EntityId a, EntityId b) const noexcept
{
    const auto from = m_world->WorldTransform(m_world->Resolve(a));
    const auto to = m_world->WorldTransform(m_world->Resolve(b));
    if (!from || !to || !m_world->HasComponent<ECS::TransformComponent>(a) ||
        !m_world->HasComponent<ECS::TransformComponent>(b)) return FLT_MAX;
    const auto offset = from->position - to->position;
    return offset.x * offset.x + offset.z * offset.z;
}

/// Filter a relevance result set by distance from the source entity.
///
/// Interest management is not just "what's relevant" but "what's close enough
/// to matter."  Entities beyond kSpatialInterestRadius are excluded unless
/// they have a non-spatial relevance reason (CombatTarget, RaidMember, etc.).
///
/// @param source    The player entity doing the observing.
/// @param relevant  Entities from the relevance graph query (sorted by weight).
/// @return Entity IDs within spatial or contextual interest range.
std::vector<uint32_t> WorldNode::FilterByDistance(
    EntityId source, const std::vector<RelevanceResult>& relevant) const noexcept
{
    std::vector<uint32_t> result;
    result.reserve(relevant.size());

    for (const auto& rel : relevant)
    {
        // Always include non-spatial relevance (combat targets, raid members, etc.).
        if (rel.topReason != RelevanceReason::Spatial)
        {
            result.push_back(static_cast<uint32_t>(rel.entityId));
            continue;
        }

        // For spatial edges, apply distance threshold.
        const float distSq = GetEntityDistanceSq(source, rel.entityId);
        if (distSq <= kSpatialInterestRadius * kSpatialInterestRadius)
        {
            result.push_back(static_cast<uint32_t>(rel.entityId));
        }
    }

    return result;
}

// ─── Entity component serialization ─────────────────────────────────────────

// legacy mask users can still mark components here each session compares its own bytes
void WorldNode::MarkEntityDirty(EntityId id, ComponentMask mask) noexcept
{
    auto& dirtyState = m_entityDirtyStates[id];
    dirtyState.dirtyComponents |= mask;
    dirtyState.activeComponents |= mask;
    dirtyState.lastUpdateTick = static_cast<uint32_t>(m_worldTick);
    dirtyState.deleted = false;
}

void WorldNode::ClearEntityDirty(EntityId id) noexcept
{
    auto it = m_entityDirtyStates.find(id);
    if (it != m_entityDirtyStates.end())
    {
        it->second.dirtyComponents = 0;
    }
}

std::vector<std::pair<uint32_t, ComponentMask>>
    WorldNode::EnumerateEntities() const noexcept
{
    std::vector<std::pair<uint32_t, ComponentMask>> result;
    result.reserve(m_entityDirtyStates.size());

    for (const auto& [eid, state] : m_entityDirtyStates)
    {
        if (!state.deleted && state.activeComponents != 0)
        {
            result.emplace_back(static_cast<uint32_t>(eid), state.activeComponents);
        }
    }

    return result;
}

} // namespace SagaEngine::World
