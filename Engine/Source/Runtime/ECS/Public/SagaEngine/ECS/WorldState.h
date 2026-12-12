// SPDX-License-Identifier: MPL-2.0
/// @file WorldState.h
/// @brief Authoritative, serializable entity-component state for one simulation tick.
///
/// WorldState is the single source of truth for what exists in the simulation
/// at a given tick. It owns all entity lifecycle and all component data.
///
/// Design constraints (non-negotiable for a deterministic networked simulation):
///   1. Components must be trivially copyable — raw memcpy serialization.
///   2. Component type IDs must be stable across binaries — use ComponentRegistry.
///   3. Serialization is deterministic: entities sorted by ID, types by TypeId.
///   4. No heap-allocated component fields — pointer stability is not guaranteed
///      after entity creation/destruction.
///
/// Typical server-side per-tick flow:
///   1. Authority::Tick() calls ISimulationSystem::Update(worldState, dt)
///   2. Systems read/write components via worldState.GetComponent<T>()
///   3. Deterministic::Hash(worldState) produces a checksum for divergence detection
///   4. ReplicationManager::Broadcast() calls worldState.Serialize() for delta
///   5. EventLog appends the serialized bytes for persistence / replay
///
/// Thread safety: NOT thread-safe. All access must be from the simulation thread.

#pragma once

#include "SagaEngine/ECS/ComponentRegistry.h"
#include "SagaEngine/ECS/Entity.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <memory>
#include <span>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace SagaEngine::ECS {

/// Flat, contiguous storage for one component type.
///
/// Data layout: parallel arrays — data[] and entities[] share the same index.
/// Removal uses swap-and-pop for O(1) amortised cost and cache-friendliness.
struct ComponentBlock
{
    ComponentTypeId          typeId{0};     ///< Stable registered ID.
    std::size_t              stride{0};     ///< sizeof(component T).
    std::vector<uint8_t>     data;          ///< Raw component bytes, stride-aligned.
    std::vector<EntityId>    entities;      ///< Parallel owner entity per slot.
    std::unordered_map<EntityId, uint32_t>  entityToSlot; ///< EntityId → slot index.
};

/// Authoritative entity-component world snapshot for one simulation tick.
class WorldState
{
public:
    WorldState() = default;
    ~WorldState() = default;

    /// Copies own a separate world. Moves transfer existing handles.
    WorldState(const WorldState& other);
    WorldState& operator=(const WorldState& other);
    WorldState(WorldState&& other) noexcept;
    WorldState& operator=(WorldState&& other) noexcept;

    /// Publish an update to this world only if the draft was accepted.
    template<typename Update>
    [[nodiscard]] bool TryUpdate(Update&& update)
    {
        WorldState draft(*this);
        const auto draftId = draft.m_worldId;
        if (!update(draft) || draft.m_worldId != draftId)
            return false;
        SwapStorage(draft);
        return true;
    }

    // ─── Entity lifecycle ──────────────────────────────────────────────────────

    /// Create a new entity. Returns a versioned handle for stale-reference detection.
    [[nodiscard]] EntityHandle CreateEntity();

    /// Import an authoritative ID, retaining the local generation if it was recycled.
    [[nodiscard]] bool EnsureEntity(EntityId id);

    /// A first observation may start at any generation. Reuse must match the local generation.
    [[nodiscard]] bool CanSpawn(EntityKey key) const noexcept;
    [[nodiscard]] bool SpawnEntity(EntityKey key);

    /// Resolve the current occupant of an ID. Returns an empty handle if absent.
    [[nodiscard]] EntityHandle Resolve(EntityId id) const noexcept;

    /// Destroy only the entity this handle refers to.
    [[nodiscard]] bool DestroyEntity(EntityHandle handle);

    /// For immediate operations on a known local ID.
    void DestroyEntity(EntityId id);

    /// Return true if the entity exists in this state.
    [[nodiscard]] bool IsAlive(EntityId id) const noexcept;

    /// Check world identity, liveness and generation.
    [[nodiscard]] bool IsValid(EntityHandle handle) const noexcept;

    // ─── Component access ──────────────────────────────────────────────────────

    /// Add component T to entity. Replaces any existing component of the same type.
    ///
    /// @returns Reference to the stored component. Valid until the next structural
    ///          change (add/remove component or entity destruction).
    template<typename T>
    T& AddComponent(EntityId id, T component = {});

    /// Return pointer to component T on entity, or nullptr if absent.
    template<typename T>
    [[nodiscard]] T* GetComponent(EntityId id) noexcept;

    template<typename T>
    [[nodiscard]] const T* GetComponent(EntityId id) const noexcept;

    /// Return true if entity has component T.
    template<typename T>
    [[nodiscard]] bool HasComponent(EntityId id) const noexcept;

    /// Remove component T from entity. No-op if entity lacks the component.
    template<typename T>
    void RemoveComponent(EntityId id);

    template<typename T>
    T& AddComponent(EntityHandle handle, T component = {})
    {
        if (!IsValid(handle))
            throw std::logic_error("WorldState::AddComponent: invalid entity handle");
        return AddComponent<T>(handle.id, component);
    }

    template<typename T>
    [[nodiscard]] T* GetComponent(EntityHandle handle) noexcept
    {
        return IsValid(handle) ? GetComponent<T>(handle.id) : nullptr;
    }

    template<typename T>
    [[nodiscard]] const T* GetComponent(EntityHandle handle) const noexcept
    {
        return IsValid(handle) ? GetComponent<T>(handle.id) : nullptr;
    }

    template<typename T>
    [[nodiscard]] bool HasComponent(EntityHandle handle) const noexcept
    {
        return IsValid(handle) && HasComponent<T>(handle.id);
    }

    template<typename T>
    void RemoveComponent(EntityHandle handle)
    {
        if (IsValid(handle))
            RemoveComponent<T>(handle.id);
    }

    // ─── Query ─────────────────────────────────────────────────────────────────

    /// Return all alive entities that possess every listed component type.
    ///
    /// Results are sorted by entity ID regardless of storage order.
    [[nodiscard]] std::vector<EntityId> Query(
        const std::vector<ComponentTypeId>& required) const;

    /// Low-level: return the raw block for a component type, or nullptr.
    [[nodiscard]] const ComponentBlock* GetBlock(ComponentTypeId id) const noexcept;

    /// Existing block stride or registered size before the first write. Zero means unknown.
    [[nodiscard]] std::size_t ComponentSize(ComponentTypeId type) const noexcept;

    /// Write a live entity component. New opaque block types take their stride from the payload.
    /// Returns the stored bytes, or nullptr for a dead entity or incompatible size.
    [[nodiscard]] uint8_t* WriteComponentRaw(EntityId entity, ComponentTypeId type, std::span<const uint8_t> bytes);
    void RemoveComponentRaw(EntityId entity, ComponentTypeId type);

    /// Return the set of all alive entity IDs (for ECS::Query integration).
    [[nodiscard]] const std::unordered_set<EntityId>& GetAliveEntities() const noexcept
    {
        return m_alive;
    }

    // ─── Serialization ─────────────────────────────────────────────────────────

    /// Serialize the full state to a flat byte buffer.
    ///
    /// Format is deterministic: entities sorted by ID, component types by TypeId.
    /// The output is suitable for hash comparison, persistence, and replication.
    [[nodiscard]] std::vector<uint8_t> Serialize() const;

    /// Deserialize a WorldState from bytes produced by Serialize().
    ///
    /// @throws std::runtime_error on malformed or truncated input.
    [[nodiscard]] static WorldState Deserialize(std::span<const uint8_t> bytes);

    // ─── Hashing ───────────────────────────────────────────────────────────────

    /// Compute a deterministic FNV-1a hash of the serialized state.
    ///
    /// Equal states always produce the same hash. This is the divergence
    /// detection signal used by Deterministic::Verify().
    [[nodiscard]] uint64_t Hash() const noexcept;

    // ─── Diagnostics ───────────────────────────────────────────────────────────

    [[nodiscard]] uint32_t EntityCount()    const noexcept { return static_cast<uint32_t>(m_alive.size()); }
    [[nodiscard]] uint32_t ComponentTypes() const noexcept { return static_cast<uint32_t>(m_blocks.size()); }

    /// Count of total component instances across all types.
    [[nodiscard]] uint32_t TotalComponents() const noexcept;

private:
    // ─── Entity storage ────────────────────────────────────────────────────────

    static uint64_t NextWorldId() noexcept;
    void SwapStorage(WorldState& other) noexcept;

    // two worlds can have the same door with the same id
    // keep this local so both still get the same save and hash - arda
    uint64_t m_worldId{NextWorldId()};
    std::unordered_set<EntityId>   m_alive;    ///< Fast alive-check.
    // Values beyond UINT16_MAX retire a slot instead of reviving generation zero.
    std::unordered_map<EntityId, uint32_t> m_versions;
    std::vector<EntityId>          m_freeList; ///< Recycled IDs not yet reused.
    EntityId                       m_nextId{1};///< Next ID to issue if free list empty.

    // ─── Component storage ─────────────────────────────────────────────────────

    std::unordered_map<ComponentTypeId, ComponentBlock> m_blocks; ///< One block per type.

    // ─── Helpers ───────────────────────────────────────────────────────────────

    ComponentBlock* GetOrCreateBlock(ComponentTypeId id, std::size_t stride);

    ComponentBlock* FindMutableBlock(ComponentTypeId id) noexcept;

    static void RemoveFromBlock(ComponentBlock& block, EntityId entity);

    /// Remove entity from every component block.
    void StripAllComponents(EntityId id);

    // ─── Serialization constants ───────────────────────────────────────────────

    static constexpr uint32_t kMagic   = 0x47415357u; ///< "WSAG" little-endian.
    static constexpr uint16_t kVersion = 1u;
};

// ─── Template implementations ─────────────────────────────────────────────────

template<typename T>
T& WorldState::AddComponent(EntityId id, T component)
{
    static_assert(std::is_trivially_copyable_v<T>,
        "WorldState components must be trivially copyable.");

    const auto type = ECS::ComponentRegistry::Instance().GetId<T>();
    auto* stored = WriteComponentRaw(id, type, {reinterpret_cast<const uint8_t*>(&component), sizeof(T)});
    if (!stored)
        throw std::logic_error("WorldState::AddComponent: dead entity or incompatible component size");
    return *reinterpret_cast<T*>(stored);
}

template<typename T>
T* WorldState::GetComponent(EntityId id) noexcept
{
    const ComponentTypeId typeId = ECS::ComponentRegistry::Instance().GetId<T>();
    ComponentBlock* block = FindMutableBlock(typeId);
    if (!block || block->stride != sizeof(T)) return nullptr;

    const auto it = block->entityToSlot.find(id);
    if (it == block->entityToSlot.end()) return nullptr;

    return reinterpret_cast<T*>(block->data.data() + it->second * sizeof(T));
}

template<typename T>
const T* WorldState::GetComponent(EntityId id) const noexcept
{
    const ComponentTypeId typeId = ECS::ComponentRegistry::Instance().GetId<T>();
    const ComponentBlock* block = GetBlock(typeId);
    if (!block || block->stride != sizeof(T)) return nullptr;

    const auto it = block->entityToSlot.find(id);
    if (it == block->entityToSlot.end()) return nullptr;

    return reinterpret_cast<const T*>(block->data.data() + it->second * sizeof(T));
}

template<typename T>
bool WorldState::HasComponent(EntityId id) const noexcept
{
    const ComponentTypeId typeId = ECS::ComponentRegistry::Instance().GetId<T>();
    const ComponentBlock* block = GetBlock(typeId);
    if (!block || block->stride != sizeof(T)) return false;
    return block->entityToSlot.contains(id);
}

template<typename T>
void WorldState::RemoveComponent(EntityId id)
{
    RemoveComponentRaw(id, ECS::ComponentRegistry::Instance().GetId<T>());
}

} // namespace SagaEngine::ECS
