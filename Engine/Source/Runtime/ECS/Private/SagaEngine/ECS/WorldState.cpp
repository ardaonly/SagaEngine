// SPDX-License-Identifier: MPL-2.0
/// @file WorldState.cpp
/// @brief WorldState method implementations.

#include "SagaEngine/ECS/WorldState.h"
#include "SagaEngine/Core/Profiling/ProfilerMacros.h"
#include "SagaEngine/Core/Log/Log.h"

#include <algorithm>
#include <atomic>
#include <exception>
#include <utility>
#include <cstring>
#include <functional>
#include <stdexcept>

namespace SagaEngine::ECS {

// ─── Entity lifecycle ──────────────────────────────────────────────────────────

uint64_t WorldState::NextWorldId() noexcept
{
    static std::atomic<uint64_t> next{1};
    const auto id = next.fetch_add(1, std::memory_order_relaxed);
    if (id == 0)
        std::terminate();
    return id;
}

WorldState::WorldState(const WorldState& other)
    : m_revision(other.m_revision), m_recentWrites(other.m_recentWrites),
      m_parents(other.m_parents), m_children(other.m_children),
      m_alive(other.m_alive), m_versions(other.m_versions), m_freeList(other.m_freeList),
      m_nextId(other.m_nextId), m_blocks(other.m_blocks),
      m_hierarchyRevision(other.m_hierarchyRevision)
{
}

WorldState& WorldState::operator=(const WorldState& other)
{
    if (this != &other)
        *this = WorldState(other);
    return *this;
}

WorldState::WorldState(WorldState&& other) noexcept
{
    std::swap(m_worldId, other.m_worldId);
    m_observers = std::move(other.m_observers);
    SwapStorage(other);
}

WorldState& WorldState::operator=(WorldState&& other) noexcept
{
    if (this != &other)
    {
        WorldState incoming(std::move(other));
        std::swap(m_worldId, incoming.m_worldId);
        m_observers = std::move(incoming.m_observers);
        SwapStorage(incoming);
    }
    return *this;
}

void WorldState::SwapStorage(WorldState& other) noexcept
{
    std::swap(m_revision, other.m_revision);
    m_recentWrites.swap(other.m_recentWrites);
    m_parents.swap(other.m_parents);
    m_children.swap(other.m_children);
    m_alive.swap(other.m_alive);
    m_versions.swap(other.m_versions);
    m_freeList.swap(other.m_freeList);
    std::swap(m_nextId, other.m_nextId);
    m_blocks.swap(other.m_blocks);
    std::swap(m_hierarchyRevision, other.m_hierarchyRevision);
}

EntityHandle WorldState::CreateEntity()
{
    if (!m_freeList.empty())
    {
        const EntityId id = m_freeList.back();
        m_alive.insert(id);
        m_freeList.pop_back();
        return {id, static_cast<EntityVersion>(m_versions.at(id)), m_worldId};
    }

    // Imported IDs can be sparse. Only advance the local cursor past occupied or retired slots.
    while (m_nextId != INVALID_ENTITY_ID && (IsAlive(m_nextId) || m_versions.contains(m_nextId)))
        ++m_nextId;
    if (m_nextId == INVALID_ENTITY_ID)
        throw std::overflow_error("WorldState: entity IDs exhausted");
    m_alive.insert(m_nextId);
    return {m_nextId++, 0, m_worldId};
}

bool WorldState::EnsureEntity(EntityId id)
{
    if (id == INVALID_ENTITY_ID)
        return false;
    if (IsAlive(id))
        return true;
    const auto it = m_versions.find(id);
    if (it != m_versions.end() && it->second > UINT16_MAX)
        return false;
    m_alive.insert(id);
    if (it != m_versions.end())
        std::erase(m_freeList, id);
    return true;
}

bool WorldState::CanSpawn(EntityKey key) const noexcept
{
    if (key.id == INVALID_ENTITY_ID || IsAlive(key.id))
        return false;
    const auto it = m_versions.find(key.id);
    return it == m_versions.end() || it->second == key.version;
}

bool WorldState::SpawnEntity(EntityKey key)
{
    if (!CanSpawn(key))
        return false;
    if (key.version != 0)
        m_versions.try_emplace(key.id, key.version);
    return EnsureEntity(key.id);
}

bool WorldState::RestoreEntity(EntityKey key)
{
    if (key.id == INVALID_ENTITY_ID) return false;
    const auto current = Resolve(key.id);
    if (current.IsValid())
    {
        if (current.version == key.version) return true;
        if (current.version > key.version || !DestroyEntity(current)) return false;
    }
    // a client can miss a few lives of this id between snapshots
    auto it = m_versions.find(key.id);
    if (it != m_versions.end() && it->second > key.version) return false;
    if (key.version != 0) m_versions[key.id] = key.version;
    return EnsureEntity(key.id);
}

EntityHandle WorldState::Resolve(EntityId id) const noexcept
{
    if (!IsAlive(id))
        return {};
    const auto it = m_versions.find(id);
    return {id, it == m_versions.end() ? EntityVersion{} : static_cast<EntityVersion>(it->second), m_worldId};
}

bool WorldState::DestroyEntity(EntityHandle handle)
{
    if (!IsValid(handle))
        return false;
    DestroyEntity(handle.id);
    return true;
}

void WorldState::DestroyEntity(EntityId id)
{
    if (!IsAlive(id))
    {
        LOG_WARN("WorldState", "DestroyEntity called on non-alive entity %u.", id);
        return;
    }

    Unlink(id);
    if (const auto it = m_children.find(id); it != m_children.end())
    {
        for (auto child : it->second)
            m_parents.erase(child);
        m_children.erase(it);
        ++m_hierarchyRevision;
    }
    StripAllComponents(id);
    m_alive.erase(id);

    // Bump generation so stale handles become invalid.
    if (++m_versions[id] <= UINT16_MAX)
        m_freeList.push_back(id);
}

bool WorldState::IsAlive(EntityId id) const noexcept
{
    return m_alive.contains(id);
}

bool WorldState::IsValid(EntityHandle handle) const noexcept
{
    return handle.world == m_worldId && Resolve(handle.id) == handle;
}

// ─── Query ─────────────────────────────────────────────────────────────────────

std::vector<EntityId> WorldState::Query(const std::vector<ComponentTypeId>& required) const
{
    SAGA_PROFILE_BLOCK("ECS.World.Query");
    if (required.empty())
    {
        std::vector<EntityId> all(m_alive.begin(), m_alive.end());
        std::sort(all.begin(), all.end());
        return all;
    }

    const ComponentBlock* smallest = GetBlock(required.front());
    if (!smallest || smallest->entities.empty())
        return {};

    std::vector<const ComponentBlock*> others;
    others.reserve(required.size() - 1);
    for (std::size_t i = 1; i < required.size(); ++i)
    {
        const ComponentBlock* block = GetBlock(required[i]);
        if (!block || block->entities.empty())
            return {};
        if (block == smallest)
            continue;
        if (block->entities.size() < smallest->entities.size())
            std::swap(smallest, block);
        others.push_back(block);
    }

    std::vector<EntityId> result;
    result.reserve(smallest->entities.size());
    for (EntityId candidate : smallest->entities)
    {
        if (std::all_of(others.begin(), others.end(), [candidate](const ComponentBlock* block) {
                return block->entityToSlot.contains(candidate);
            }))
            result.push_back(candidate);
    }

    if (!std::is_sorted(result.begin(), result.end()))
        std::sort(result.begin(), result.end());
    return result;
}

const ComponentBlock* WorldState::GetBlock(ComponentTypeId id) const noexcept
{
    const auto it = m_blocks.find(id);
    return it != m_blocks.end() ? &it->second : nullptr;
}

ComponentBlock* WorldState::FindMutableBlock(ComponentTypeId id) noexcept
{
    const auto it = m_blocks.find(id);
    return it != m_blocks.end() ? &it->second : nullptr;
}

// ─── Serialization ─────────────────────────────────────────────────────────────

/// Binary format (all values little-endian):
///
///   [Header]
///     uint32  magic    = kMagic
///     uint16  version  = 1 (flat) or 2 (parent links after the component blocks)
///     uint32  entityCount
///     uint32  typeCount
///
///   [Entity section — entityCount entries, sorted by EntityId]
///     uint32  entityId
///     uint16  entityVersion
///
///   [Component section — typeCount blocks, sorted by ComponentTypeId]
///     uint32  typeId
///     uint32  stride          (sizeof the component struct)
///     uint32  instanceCount
///     [instanceCount entries, sorted by EntityId]
///       uint32  entityId
///       stride  bytes of raw component data
///
///   [Version 2 only, sorted by child ID]
///     uint32  linkCount
///     linkCount pairs of uint32 childId, uint32 parentId

std::vector<uint8_t> WorldState::Serialize() const
{
    // Gather sorted entity list.
    std::vector<EntityId> sortedEntities(m_alive.begin(), m_alive.end());
    std::sort(sortedEntities.begin(), sortedEntities.end());

    // Gather sorted type list.
    std::vector<ComponentTypeId> sortedTypes;
    sortedTypes.reserve(m_blocks.size());
    for (const auto& [tid, _] : m_blocks)
        sortedTypes.push_back(tid);
    std::sort(sortedTypes.begin(), sortedTypes.end());

    // Pre-compute output size to avoid reallocations.
    std::size_t size = 0;
    size += sizeof(uint32_t) + sizeof(uint16_t);   // magic + version
    size += sizeof(uint32_t) + sizeof(uint32_t);   // entityCount + typeCount
    size += sortedEntities.size() * (sizeof(uint32_t) + sizeof(uint16_t));

    for (ComponentTypeId tid : sortedTypes)
    {
        const ComponentBlock& block = m_blocks.at(tid);
        size += sizeof(uint32_t) * 3;              // typeId + stride + instanceCount
        size += block.entities.size() * (sizeof(uint32_t) + block.stride);
    }

    std::vector<EntityId> retired;
    for (const auto& [id, version] : m_versions)
        if (version > UINT16_MAX) retired.push_back(id);
    std::sort(retired.begin(), retired.end());
    const auto inactive = m_freeList.size() + retired.size();
    if (!m_parents.empty() || inactive)
        size += sizeof(uint32_t) * (1 + 2 * m_parents.size());
    if (inactive) size += sizeof(uint32_t) + inactive * (sizeof(uint32_t) + sizeof(uint16_t));

    std::vector<uint8_t> out;
    out.reserve(size);

    const auto writeU16 = [&](uint16_t v)
    {
        out.push_back(static_cast<uint8_t>(v));
        out.push_back(static_cast<uint8_t>(v >> 8));
    };
    const auto writeU32 = [&](uint32_t v)
    {
        out.push_back(static_cast<uint8_t>(v));
        out.push_back(static_cast<uint8_t>(v >> 8));
        out.push_back(static_cast<uint8_t>(v >> 16));
        out.push_back(static_cast<uint8_t>(v >> 24));
    };
    const auto writeBytes = [&](const uint8_t* src, std::size_t n)
    {
        out.insert(out.end(), src, src + n);
    };

    // Header.
    writeU32(kMagic);
    writeU16(inactive ? kLifetimeVersion : (m_parents.empty() ? kVersion : kHierarchyVersion));
    writeU32(static_cast<uint32_t>(sortedEntities.size()));
    writeU32(static_cast<uint32_t>(sortedTypes.size()));

    // Entity section.
    for (EntityId eid : sortedEntities)
    {
        writeU32(eid);
        const auto it = m_versions.find(eid);
        writeU16(it == m_versions.end() ? EntityVersion{} : static_cast<EntityVersion>(it->second));
    }

    // Component section.
    for (ComponentTypeId tid : sortedTypes)
    {
        const ComponentBlock& block = m_blocks.at(tid);

        // Sort instances by EntityId for determinism.
        std::vector<uint32_t> slots;
        slots.reserve(block.entities.size());
        for (uint32_t i = 0; i < static_cast<uint32_t>(block.entities.size()); ++i)
            slots.push_back(i);
        std::sort(slots.begin(), slots.end(),
            [&](uint32_t a, uint32_t b) { return block.entities[a] < block.entities[b]; });

        writeU32(tid);
        writeU32(static_cast<uint32_t>(block.stride));
        writeU32(static_cast<uint32_t>(slots.size()));

        for (uint32_t slot : slots)
        {
            writeU32(block.entities[slot]);
            writeBytes(block.data.data() + slot * block.stride, block.stride);
        }
    }

    if (!m_parents.empty() || inactive)
    {
        // both ends are in this save so no process local handles here
        writeU32(static_cast<uint32_t>(m_parents.size()));
        for (const auto child : sortedEntities)
        {
            if (const auto it = m_parents.find(child); it != m_parents.end())
            {
                writeU32(child);
                writeU32(it->second);
            }
        }
    }
    if (inactive)
    {
        // keep the reuse order too or the next spawn can get a different id after loading
        writeU32(static_cast<uint32_t>(inactive));
        for (const auto id : m_freeList)
        {
            writeU32(id);
            writeU16(static_cast<EntityVersion>(m_versions.at(id)));
        }
        for (const auto id : retired)
        {
            writeU32(id);
            writeU16(0); // a dead id never has generation zero unless it ran out
        }
    }
    return out;
}

WorldState WorldState::Deserialize(std::span<const uint8_t> bytes)
{
    std::size_t offset = 0;

    const auto checkRemaining = [&](std::size_t needed)
    {
        if (needed > bytes.size() - offset)
            throw std::runtime_error("WorldState::Deserialize: truncated input");
    };

    const auto readU16 = [&]() -> uint16_t
    {
        checkRemaining(2);
        uint16_t v = static_cast<uint16_t>(bytes[offset]) |
                     (static_cast<uint16_t>(bytes[offset + 1]) << 8);
        offset += 2;
        return v;
    };
    const auto readU32 = [&]() -> uint32_t
    {
        checkRemaining(4);
        uint32_t v = static_cast<uint32_t>(bytes[offset])       |
                     (static_cast<uint32_t>(bytes[offset + 1]) << 8)  |
                     (static_cast<uint32_t>(bytes[offset + 2]) << 16) |
                     (static_cast<uint32_t>(bytes[offset + 3]) << 24);
        offset += 4;
        return v;
    };

    // Header.
    const uint32_t magic = readU32();
    if (magic != kMagic)
        throw std::runtime_error("WorldState::Deserialize: bad magic");

    const uint16_t ver = readU16();
    if (ver != kVersion && ver != kHierarchyVersion && ver != kLifetimeVersion)
        throw std::runtime_error("WorldState::Deserialize: unsupported version");

    const uint32_t entityCount = readU32();
    const uint32_t typeCount   = readU32();

    WorldState state;

    // Entity section.
    for (uint32_t i = 0; i < entityCount; ++i)
    {
        const EntityId eid        = readU32();
        const EntityVersion eVer  = readU16();

        if (!state.SpawnEntity({eid, eVer}))
            throw std::runtime_error("WorldState::Deserialize: invalid entity ID");
    }

    // Component section.
    for (uint32_t t = 0; t < typeCount; ++t)
    {
        const ComponentTypeId tid      = readU32();
        const uint32_t        stride   = readU32();
        const uint32_t        instCount = readU32();

        if (state.GetBlock(tid))
            throw std::runtime_error("WorldState::Deserialize: duplicate component block");
        const auto* block = state.GetOrCreateBlock(tid, stride);
        if (!block)
            throw std::runtime_error("WorldState::Deserialize: invalid component block");

        for (uint32_t i = 0; i < instCount; ++i)
        {
            const EntityId eid = readU32();
            checkRemaining(stride);

            if (block->entityToSlot.contains(eid) ||
                !state.WriteComponentRaw(eid, tid, bytes.subspan(offset, stride)))
                throw std::runtime_error("WorldState::Deserialize: invalid component instance");

            offset += stride;
        }
    }

    if (ver >= kHierarchyVersion)
    {
        const auto links = readU32();
        if ((!links && ver == kHierarchyVersion) || (links && links >= entityCount))
            throw std::runtime_error("WorldState::Deserialize: invalid hierarchy size");
        for (uint32_t i = 0; i < links; ++i)
        {
            const auto child = readU32();
            const auto parent = readU32();
            if (!state.IsAlive(child) || !state.IsAlive(parent) ||
                !state.m_parents.emplace(child, parent).second)
                throw std::runtime_error("WorldState::Deserialize: invalid parent link");
            state.m_children[parent].insert(child);
        }

        // Each node has at most one parent. A cycle cannot be reached from a root.
        std::vector<EntityId> reachable;
        for (auto id : state.m_alive)
            if (!state.m_parents.contains(id)) reachable.push_back(id);
        for (std::size_t i = 0; i < reachable.size(); ++i)
        {
            const auto it = state.m_children.find(reachable[i]);
            if (it != state.m_children.end())
                reachable.insert(reachable.end(), it->second.begin(), it->second.end());
        }
        if (reachable.size() != entityCount)
            throw std::runtime_error("WorldState::Deserialize: malformed hierarchy");
    }
    if (ver == kLifetimeVersion)
    {
        const auto count = readU32();
        if (!count || count > (bytes.size() - offset) / 6)
            throw std::runtime_error("WorldState::Deserialize: invalid inactive entity count");
        for (uint32_t i = 0; i < count; ++i)
        {
            const auto id = readU32();
            const auto next = readU16();
            if (id == INVALID_ENTITY_ID || state.IsAlive(id) ||
                !state.m_versions.emplace(id, next ? next : UINT16_MAX + 1u).second)
                throw std::runtime_error("WorldState::Deserialize: invalid inactive entity");
            if (next) state.m_freeList.push_back(id);
        }
    }
    if (offset != bytes.size())
        throw std::runtime_error("WorldState::Deserialize: unexpected trailing bytes");
    return state;
}

// ─── Hashing ───────────────────────────────────────────────────────────────────

uint64_t WorldState::Hash() const noexcept
{
    // FNV-1a 64-bit over the serialized bytes.
    const std::vector<uint8_t> bytes = Serialize();

    constexpr uint64_t kFnvPrime  = 0x00000100000001B3ull;
    constexpr uint64_t kFnvOffset = 0xCBF29CE484222325ull;

    uint64_t hash = kFnvOffset;
    for (uint8_t b : bytes)
    {
        hash ^= static_cast<uint64_t>(b);
        hash *= kFnvPrime;
    }
    return hash;
}

// ─── Diagnostics ───────────────────────────────────────────────────────────────

DenseStorageStats WorldState::DenseStorage() const noexcept
{
    DenseStorageStats stats;
    for (const auto& [_, block] : m_blocks)
    {
        stats.payloadBytes += block.data.size();
        stats.metadataBytes += block.entities.size() * sizeof(EntityId) + block.revisions.size() * sizeof(uint64_t);
        stats.reservedBytes += block.data.capacity() + block.entities.capacity() * sizeof(EntityId)
                             + block.revisions.capacity() * sizeof(uint64_t);
    }
    return stats;
}

uint32_t WorldState::TotalComponents() const noexcept
{
    uint32_t total = 0;
    for (const auto& [_, block] : m_blocks)
        total += static_cast<uint32_t>(block.entities.size());
    return total;
}

// ─── Private helpers ───────────────────────────────────────────────────────────

std::size_t WorldState::ComponentSize(ComponentTypeId type) const noexcept
{
    const auto* info = ComponentRegistry::Instance().Find(type);
    const auto* block = GetBlock(type);
    if (!block) return info ? info->size : 0;
    return block->Matches(info) ? block->stride : 0;
}

ComponentBlock* WorldState::GetOrCreateBlock(ComponentTypeId id, std::size_t stride)
{
    if (!stride || stride > UINT32_MAX || id == INVALID_COMPONENT_TYPE)
        return nullptr;
    const auto* info = ComponentRegistry::Instance().Find(id);
    if (info && info->size != stride)
        return nullptr;
    if (auto* existing = FindMutableBlock(id))
        return existing->stride == stride && existing->Matches(info) ? existing : nullptr;

    return &m_blocks.try_emplace(id, id, stride, info).first->second;
}

bool WorldState::ChangedSince(EntityHandle entity, ComponentTypeId type, ChangeCursor since) const noexcept
{
    if (since.world != m_worldId || !IsValid(entity)) return false;
    const auto* block = GetBlock(type);
    if (!block) return false;
    const auto it = block->entityToSlot.find(entity.id);
    return it != block->entityToSlot.end() && block->revisions[it->second] > since.revision;
}

uint8_t* WorldState::ReplaceValue(ComponentBlock& block, uint32_t slot, std::span<const uint8_t> bytes)
{
    auto* dest = block.data.data() + slot * block.stride;
    if (std::memcmp(dest, bytes.data(), bytes.size()) == 0) return dest;
    std::memmove(dest, bytes.data(), bytes.size());
    RecordWrite(block, block.entities[slot], slot, ComponentEvent::Modified);
    return dest;
}

void WorldState::RecordWrite(ComponentBlock& block, EntityId id, uint32_t slot, ComponentEvent event)
{
    block.revisions[slot] = ++m_revision;
    m_recentWrites[m_revision % m_recentWrites.size()] = id;
    if (event == ComponentEvent::Added) block.membershipRevision = m_revision;
    if (m_observers.ObserverCount())
        m_observers.Queue(Resolve(id), block.typeId, event);
}

bool WorldState::PrepareReplacement(EntityHandle entity, ComponentTypeId type,
                                    std::span<const uint8_t> bytes, std::vector<Replacement>& writes)
{
    if (!IsValid(entity)) return false;
    auto* block = FindMutableBlock(type);
    if (!block || block->stride != bytes.size() || !block->Matches(ComponentRegistry::Instance().Find(type)))
        return false;
    const auto it = block->entityToSlot.find(entity.id);
    if (it == block->entityToSlot.end()) return false;
    writes.push_back({block, it->second, bytes});
    return true;
}

void WorldState::PublishReplacements(std::span<const Replacement> writes)
{
    // even the last event needs room before we touch the first value
    if (m_observers.ObserverCount())
    {
        auto& pending = m_observers.m_pending;
        auto required = pending.size();
        for (const auto& write : writes)
            for (const auto& observer : m_observers.m_observers)
                if (observer->Matches(write.block->typeId, ComponentEvent::Modified))
                {
                    if (required == pending.max_size()) throw std::length_error("Too many component events");
                    ++required;
                }
        if (required > pending.capacity())
            pending.reserve(std::max(required, pending.capacity() + pending.capacity() / 2));
    }
    for (const auto& write : writes)
        ReplaceValue(*write.block, write.slot, write.bytes);
}

void WorldState::StripAllComponents(EntityId id)
{
    if (!m_observers.ObserverCount())
    {
        for (auto& [type, block] : m_blocks)
            RemoveFromBlock(block, id);
        return;
    }

    // unordered storage shouldnt decide which remove event runs first
    std::vector<ComponentTypeId> types;
    for (const auto& [type, block] : m_blocks)
        if (block.entityToSlot.contains(id)) types.push_back(type);
    std::sort(types.begin(), types.end());
    for (auto type : types) RemoveComponentRaw(id, type);
}

uint8_t* WorldState::WriteComponentRaw(EntityId entity, ComponentTypeId type,
                                       std::span<const uint8_t> bytes)
{
    if (!IsAlive(entity) || bytes.empty())
        return nullptr;
    auto* storage = GetOrCreateBlock(type, bytes.size());
    if (!storage)
        return nullptr;
    auto& block = *storage;

    const auto existing = block.entityToSlot.find(entity);
    if (existing != block.entityToSlot.end())
        return ReplaceValue(block, existing->second, bytes);

    // The caller may be copying a component from another entity in this block.
    std::vector<uint8_t> copy;
    if (!block.data.empty() && !std::less<>{}(bytes.data(), block.data.data()) &&
        std::less<>{}(bytes.data(), block.data.data() + block.data.size()))
    {
        copy.assign(bytes.begin(), bytes.end());
        bytes = copy;
    }

    const auto slot = static_cast<uint32_t>(block.entities.size());
    const auto offset = block.data.size();
    block.entities.push_back(entity);
    try
    {
        block.data.insert(block.data.end(), bytes.begin(), bytes.end());
        block.revisions.push_back(0);
        block.entityToSlot.emplace(entity, slot);
    }
    catch (...)
    {
        block.revisions.resize(slot);
        block.data.resize(offset);
        block.entities.pop_back();
        throw;
    }
    RecordWrite(block, entity, slot, ComponentEvent::Added);
    return block.data.data() + offset;
}

void WorldState::RemoveComponentRaw(EntityId entity, ComponentTypeId type)
{
    if (auto* block = FindMutableBlock(type))
        RemoveFromBlock(*block, entity);
}

void WorldState::RemoveFromBlock(ComponentBlock& block, EntityId id)
{
    const auto it = block.entityToSlot.find(id);
    if (it == block.entityToSlot.end()) return;

    const uint32_t slot = it->second;
    const uint32_t last = static_cast<uint32_t>(block.entities.size()) - 1u;

    if (slot != last)
    {
        const EntityId movedEntity = block.entities[last];
        block.entities[slot] = movedEntity;
        block.revisions[slot] = block.revisions[last];

        uint8_t* dst = block.data.data() + slot * block.stride;
        const uint8_t* src = block.data.data() + last * block.stride;
        std::memcpy(dst, src, block.stride);

        block.entityToSlot[movedEntity] = slot;
    }

    block.entities.pop_back();
    block.data.resize(block.data.size() - block.stride);
    block.revisions.pop_back();
    block.entityToSlot.erase(it);
    block.membershipRevision = ++m_revision;
    m_recentWrites[m_revision % m_recentWrites.size()] = INVALID_ENTITY_ID;
    if (m_observers.ObserverCount())
        m_observers.Queue(Resolve(id), block.typeId, ComponentEvent::Removed);
}

} // namespace SagaEngine::ECS
