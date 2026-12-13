// SPDX-License-Identifier: MPL-2.0
/// @file WorldPartitionSystem.cpp
/// @brief World partition system implementation with zone callbacks and spatial indexing.

#include "SagaEngine/Simulation/WorldPartitionSystem.h"
#include "SagaEngine/Core/Log/Log.h"
#include "SagaEngine/Math/SpatialGrid3.h"
#include "SagaEngine/Math/DeterministicVectors.h"

#include <algorithm>
#include <cmath>
#include <optional>
#include <limits>

namespace SagaEngine::Simulation {

static constexpr const char* kTag = "WorldPartitionSystem";

// ─── Configuration ─────────────────────────────────────────────────────────────

namespace
{
using Index = std::int64_t;

// floor division: global cell -1 is the final local cell in zone -1.
bool SplitIndex(Index index, Index count, std::int32_t& zone, std::int16_t& local) noexcept
{
    Index remainder = index % count;
    if (remainder < 0) remainder += count;
    const Index quotient = (index - remainder) / count;
    if (quotient < std::numeric_limits<std::int32_t>::min() ||
        quotient > std::numeric_limits<std::int32_t>::max()) return false;
    zone = static_cast<std::int32_t>(quotient);
    local = static_cast<std::int16_t>(remainder);
    return true;
}

std::optional<GlobalCellId> JoinAxes(std::optional<Index> x, std::optional<Index> z, Index count) noexcept
{
    GlobalCellId cell;
    if (!x || !z || !SplitIndex(*x, count, cell.zone.worldX, cell.local.localX) ||
        !SplitIndex(*z, count, cell.zone.worldZ, cell.local.localZ)) return {};
    return cell;
}
} // namespace

bool WorldPartitionSystem::TryConfigure(ZoneConfig config) noexcept
{
    if (!entityCells_.empty() || !std::isfinite(config.zoneSize) || config.zoneSize <= 0 ||
        config.cellsPerZoneAxis == 0 || config.cellsPerZoneAxis > 32768) return false;
    config_ = config;
    return true;
}

void WorldPartitionSystem::Configure(ZoneConfig config) noexcept
{
    if (!TryConfigure(config))
        LOG_WARN(kTag, "Cannot configure a populated partition or use invalid dimensions.");
}

// ─── Entity tracking ──────────────────────────────────────────────────────────

void WorldPartitionSystem::RegisterEntity(ECS::EntityId entityId, const Math::Vec3& position)
{
    if (!RegisterWorldEntity(entityId, Math::Vec3d::From(position)))
        LOG_WARN(kTag, "Entity %u already registered or position out of range.", entityId);
}

bool WorldPartitionSystem::RegisterWorldEntity(ECS::EntityId entityId, Math::Vec3d position)
{
    return RegisterCell(entityId, TryWorldToGlobalCell(position));
}

bool WorldPartitionSystem::RegisterFixedEntity(
    ECS::EntityId id, const Math::Deterministic::FixedPosition3& p)
{
    return RegisterCell(id, TryFixedToGlobalCell(p));
}

bool WorldPartitionSystem::RegisterCell(ECS::EntityId entityId, std::optional<GlobalCellId> cell)
{
    if (!cell || !entityCells_.emplace(entityId, *cell).second) return false;
    Attach(entityId, *cell);
    return true;
}

void WorldPartitionSystem::UnregisterEntity(ECS::EntityId entityId)
{
    auto it = entityCells_.find(entityId);
    if (it == entityCells_.end())
        return;

    Detach(entityId, it->second, true);
    entityCells_.erase(it);
}

void WorldPartitionSystem::UpdateEntityPosition(ECS::EntityId entityId, const Math::Vec3& position)
{
    if (!UpdateWorldPosition(entityId, Math::Vec3d::From(position)))
        LOG_WARN(kTag, "Entity %u unregistered or position out of range.", entityId);
}

bool WorldPartitionSystem::UpdateWorldPosition(ECS::EntityId entityId, Math::Vec3d position)
{
    return UpdateCell(entityId, TryWorldToGlobalCell(position));
}

bool WorldPartitionSystem::UpdateFixedPosition(
    ECS::EntityId id, const Math::Deterministic::FixedPosition3& p)
{
    return UpdateCell(id, TryFixedToGlobalCell(p));
}

bool WorldPartitionSystem::StepFixedMotion(ECS::EntityId id, FixedMotion& motion,
    Math::Deterministic::FixedVec3 input, Math::Deterministic::Fixed16 speed, std::uint32_t hz)
{
    const auto previous = GetEntityCell(id);
    if (!previous || previous != TryFixedToGlobalCell(motion.position)) return false;
    auto next = motion;
    if (!next.Step(input, speed, hz)) return false;
    const auto cell = TryFixedToGlobalCell(next.position);
    if (!cell) return false;

    // No callbacks or mutations occur before both checks above succeed.
    motion = next;
    return previous == cell || UpdateCell(id, cell);
}

bool WorldPartitionSystem::UpdateCell(ECS::EntityId entityId, std::optional<GlobalCellId> next)
{
    auto it = entityCells_.find(entityId);
    if (it == entityCells_.end() || !next) return false;
    const GlobalCellId previous = it->second;
    if (previous == *next) return true;

    const bool crossed = previous.zone != next->zone;
    Attach(entityId, *next);
    const bool unloaded = Detach(entityId, previous, crossed);
    it->second = *next;

    // Both indices must agree before callbacks can query the new position.
    if (unloaded)
        for (const auto& cb : zoneExitCallbacks_) cb(entityId, previous.zone);
    if (crossed)
        for (const auto& cb : zoneEnterCallbacks_) cb(entityId, next->zone);
    return true;
}

std::optional<GlobalCellId> WorldPartitionSystem::GetEntityCell(
    ECS::EntityId entityId) const noexcept
{
    auto it = entityCells_.find(entityId);
    if (it != entityCells_.end())
        return it->second;
    return std::nullopt;
}

std::optional<ZoneId> WorldPartitionSystem::GetEntityZone(
    ECS::EntityId entityId) const noexcept
{
    auto it = entityCells_.find(entityId);
    if (it != entityCells_.end())
        return it->second.zone;
    return std::nullopt;
}

// ─── Spatial queries ──────────────────────────────────────────────────────────

std::vector<ECS::EntityId> WorldPartitionSystem::GetEntitiesInSameCell(
    ECS::EntityId entityId) const
{
    auto it = entityCells_.find(entityId);
    if (it == entityCells_.end())
        return {};

    const GlobalCellId& cellId = it->second;
    return GetEntitiesInCell(cellId);
}

std::vector<ECS::EntityId> WorldPartitionSystem::GetEntitiesInInterestRange(
    ECS::EntityId entityId) const
{
    auto it = entityCells_.find(entityId);
    if (it == entityCells_.end())
        return {};

    return CollectEntitiesInCellRange(it->second, config_.interestRadiusCells);
}

std::vector<ECS::EntityId> WorldPartitionSystem::GetEntitiesInCell(
    const GlobalCellId& cellId) const
{
    auto zoneIt = zones_.find(cellId.zone);
    if (zoneIt == zones_.end())
        return {};

    auto cellIt = zoneIt->second.cells.find(cellId.local);
    if (cellIt == zoneIt->second.cells.end())
        return {};

    return std::vector<ECS::EntityId>(
        cellIt->second.entities.begin(),
        cellIt->second.entities.end());
}

std::vector<ECS::EntityId> WorldPartitionSystem::GetEntitiesInRadius(
    const Math::Vec3& center, float radius) const
{
    return GetEntitiesInWorldRadius(Math::Vec3d::From(center), radius);
}

std::vector<ECS::EntityId> WorldPartitionSystem::GetEntitiesInWorldRadius(
    Math::Vec3d center, double radius) const
{
    if (!std::isfinite(radius) || radius < 0) return {};
    const auto cell = TryWorldToGlobalCell(center);
    if (!cell) return {};
    // The entire addressable grid spans at most 2^32 zones * 2^15 cells.
    constexpr Index full = Index{1} << 47;
    // ceil(r / cellSize) = -floor(-r / cellSize), including rounded edges.
    const auto cells = Math::SubcellAt(-radius, config_.zoneSize, config_.cellsPerZoneAxis);
    const Index extent = cells ? std::min(full, -*cells) : full;
    return CollectEntitiesInCellRange(*cell, extent);
}

std::optional<GlobalCellId> WorldPartitionSystem::TryWorldToGlobalCell(
    Math::Vec3d position) const noexcept
{
    if (!position.IsFinite()) return {};
    const auto count = config_.cellsPerZoneAxis;
    const auto x = Math::SubcellAt(position.x, config_.zoneSize, count);
    const auto z = Math::SubcellAt(position.z, config_.zoneSize, count);
    return JoinAxes(x, z, count);
}

std::optional<GlobalCellId> WorldPartitionSystem::TryFixedToGlobalCell(
    const Math::Deterministic::FixedPosition3& p) const noexcept
{
    const auto count = config_.cellsPerZoneAxis;
    return JoinAxes(FixedSubcellAt(p.x, config_.zoneSize, count),
                    FixedSubcellAt(p.z, config_.zoneSize, count), count);
}

ZoneId WorldPartitionSystem::WorldToZone(const Math::Vec3& position) const noexcept
{
    return WorldToGlobalCell(position).zone;
}

CellCoord WorldPartitionSystem::WorldToCellLocal(const Math::Vec3& position) const noexcept
{
    return WorldToGlobalCell(position).local;
}

GlobalCellId WorldPartitionSystem::WorldToGlobalCell(const Math::Vec3& position) const noexcept
{
    return TryWorldToGlobalCell(Math::Vec3d::From(position)).value_or(GlobalCellId{});
}

// ─── Zone transition triggers ─────────────────────────────────────────────────

void WorldPartitionSystem::OnZoneEnter(ZoneEnterFn fn)
{
    zoneEnterCallbacks_.push_back(std::move(fn));
}

void WorldPartitionSystem::OnZoneExit(ZoneExitFn fn)
{
    zoneExitCallbacks_.push_back(std::move(fn));
}

// ─── Diagnostics ──────────────────────────────────────────────────────────────

std::size_t WorldPartitionSystem::RegisteredEntityCount() const noexcept
{
    return entityCells_.size();
}

std::size_t WorldPartitionSystem::LoadedZoneCount() const noexcept
{
    return zones_.size();
}

std::size_t WorldPartitionSystem::LoadedCellCount() const noexcept
{
    std::size_t count = 0;
    for (const auto& [_, zone] : zones_)
        count += zone.cells.size();
    return count;
}

// ─── Internal helpers ─────────────────────────────────────────────────────────

void WorldPartitionSystem::Attach(ECS::EntityId id, const GlobalCellId& cell)
{
    auto& zone = zones_[cell.zone];
    zone.id = cell.zone;
    zone.cells[cell.local].entities.insert(id);
    zone.allEntitiesInZone.insert(id);
}

bool WorldPartitionSystem::Detach(ECS::EntityId id, const GlobalCellId& cell, bool leavesZone)
{
    const auto zone = zones_.find(cell.zone);
    if (zone == zones_.end()) return false;
    auto& cells = zone->second.cells;
    const auto entry = cells.find(cell.local);
    if (entry != cells.end())
    {
        entry->second.entities.erase(id);
        if (entry->second.entities.empty()) cells.erase(entry);
    }
    if (!leavesZone) return false;
    zone->second.allEntitiesInZone.erase(id);
    if (!cells.empty()) return false;
    zones_.erase(zone);
    return true;
}

std::vector<ECS::EntityId> WorldPartitionSystem::CollectEntitiesInCellRange(
    const GlobalCellId& center, Index radius) const
{
    std::vector<ECS::EntityId> result;
    if (zones_.empty()) return result;
    const Index count = config_.cellsPerZoneAxis;
    const Index x = center.zone.worldX * count + center.local.localX;
    const Index z = center.zone.worldZ * count + center.local.localZ;
    const auto append = [&](const PartitionCell& cell) {
        result.insert(result.end(), cell.entities.begin(), cell.entities.end());
    };

    // Probe nearby cells directly. Switch to occupied cells for huge or sparse
    // queries instead of walking an unbounded rectangle of empty coordinates.
    const auto side = static_cast<std::uint64_t>(2 * radius + 1);
    if (radius <= 4 || side <= entityCells_.size() / side)
    {
        GlobalCellId key;
        for (Index cx = x-radius; cx <= x+radius; ++cx)
        {
            if (!SplitIndex(cx, count, key.zone.worldX, key.local.localX)) continue;
            for (Index cz = z-radius; cz <= z+radius; ++cz)
            {
                if (!SplitIndex(cz, count, key.zone.worldZ, key.local.localZ)) continue;
                const auto zone = zones_.find(key.zone);
                if (zone == zones_.end()) continue;
                const auto cell = zone->second.cells.find(key.local);
                if (cell != zone->second.cells.end()) append(cell->second);
            }
        }
    }
    else
    {
        for (const auto& [id, zone] : zones_)
        {
            const Index dx = id.worldX * count - x, dz = id.worldZ * count - z;
            if (dx > radius || dz > radius || dx + count <= -radius || dz + count <= -radius)
                continue;
            for (const auto& [coord, cell] : zone.cells)
                if (std::abs(dx + coord.localX) <= radius && std::abs(dz + coord.localZ) <= radius)
                    append(cell);
        }
    }

    // Each entity belongs to exactly one cell.
    std::sort(result.begin(), result.end());
    return result;
}

} // namespace SagaEngine::Simulation
