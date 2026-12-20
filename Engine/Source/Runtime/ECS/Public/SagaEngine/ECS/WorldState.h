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
/// The simulation thread owns all mutations. Worker reads must finish before the next write.

#pragma once

#include "SagaEngine/ECS/Archetype.h"
#include "SagaEngine/ECS/ComponentObserver.h"
#include "SagaEngine/ECS/ComponentRegistry.h"
#include "SagaEngine/ECS/Entity.h"
#include "SagaEngine/Math/Transform.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <memory>
#include <new>
#include <optional>
#include <utility>
#include <set>
#include <span>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace SagaEngine::Core { class JobSystem; }

namespace SagaEngine::ECS {

namespace detail {

template<typename T>
struct ComponentAllocator
{
    using value_type = T;
    using propagate_on_container_copy_assignment = std::true_type;
    using propagate_on_container_move_assignment = std::true_type;
    using propagate_on_container_swap = std::true_type;

    std::size_t alignment;

    explicit ComponentAllocator(std::size_t align = __STDCPP_DEFAULT_NEW_ALIGNMENT__) noexcept
        : alignment(std::max(align, std::size_t{__STDCPP_DEFAULT_NEW_ALIGNMENT__})) {}

    template<typename U>
    ComponentAllocator(const ComponentAllocator<U>& other) noexcept : alignment(other.alignment) {}

    [[nodiscard]] T* allocate(std::size_t count)
    {
        if (count > SIZE_MAX / sizeof(T))
            throw std::bad_array_new_length();
        if (alignment <= __STDCPP_DEFAULT_NEW_ALIGNMENT__)
            return std::allocator<T>{}.allocate(count);
        return static_cast<T*>(::operator new(count * sizeof(T), std::align_val_t{alignment}));
    }

    void deallocate(T* ptr, std::size_t count) noexcept
    {
        if (alignment <= __STDCPP_DEFAULT_NEW_ALIGNMENT__)
            std::allocator<T>{}.deallocate(ptr, count);
        else
            ::operator delete(ptr, std::align_val_t{alignment});
    }

    bool operator==(const ComponentAllocator&) const = default;
};

} // namespace detail

/// Flat, contiguous storage for one component type.
///
/// Data layout: parallel arrays — data[] and entities[] share the same index.
/// Removal uses swap-and-pop for O(1) amortised cost and cache-friendliness.
struct ComponentBlock
{
    ComponentBlock(ComponentTypeId id, std::size_t size, const ComponentMetadata* info)
        : typeId(id), stride(size), type(info ? info->type : std::type_index(typeid(void))),
          data(detail::ComponentAllocator<uint8_t>{info ? info->alignment : 1}) {}

    [[nodiscard]] bool Matches(const ComponentMetadata* info) const noexcept
    {
        // same size doesnt mean its the same component
        return info ? type == info->type && stride == info->size : type == typeid(void);
    }

    template<typename T>
    [[nodiscard]] const T* Find(EntityId id) const noexcept
    {
        if (type != typeid(T) || stride != sizeof(T)) return nullptr;
        const auto it = entityToSlot.find(id);
        if (it == entityToSlot.end()) return nullptr;
        return reinterpret_cast<const T*>(data.data() + it->second * sizeof(T));
    }

    ComponentTypeId typeId;
    std::size_t stride;
    std::type_index type;
    std::vector<uint8_t, detail::ComponentAllocator<uint8_t>> data;
    uint64_t membershipRevision{}; ///< Last add or remove, independent of value edits.
    std::vector<uint64_t> revisions; ///< Last write per slot, local to this world.
    std::vector<EntityId>    entities;      ///< Parallel owner entity per slot.
    std::unordered_map<EntityId, uint32_t>  entityToSlot; ///< EntityId → slot index.
};

/// Contiguous storage only. Hash tables and allocator overhead are not included.
struct DenseStorageStats
{
    std::size_t payloadBytes{};
    std::size_t metadataBytes{};
    std::size_t reservedBytes{};
};

struct ChangeCursor
{
    uint64_t world{};
    uint64_t revision{};
};

enum class ReparentMode { KeepLocal, KeepWorld };

/// Resolved state for a live hierarchy. Invalid handles produce two false flags.
struct HierarchyState
{
    bool active{};
    bool visible{};

    [[nodiscard]] HierarchyState CombineWith(HierarchyState child) const noexcept
    {
        return {active && child.active, visible && child.visible};
    }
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
        draft.m_observers.BeginDraft(m_observers);
        const auto draftId = draft.m_worldId;
        if (!update(draft) || draft.m_worldId != draftId)
            return false;
        m_observers.Publish(draft.m_observers, m_worldId);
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

    /// Restore an authoritative generation, allowing missed lifetimes but never rewinding.
    [[nodiscard]] bool RestoreEntity(EntityKey key);

    /// Resolve the current occupant of an ID. Returns an empty handle if absent.
    [[nodiscard]] EntityHandle Resolve(EntityId id) const noexcept;

    /// Destroy only the entity this handle refers to.
    [[nodiscard]] bool DestroyEntity(EntityHandle handle);

    /// Single-entity removal detaches children, retaining their local transforms.
    void DestroyEntity(EntityId id);

    /// Parent links belong to this world. TransformComponent always stores local TRS.
    [[nodiscard]] EntityHandle Parent(EntityHandle child) const noexcept;
    [[nodiscard]] std::vector<EntityHandle> Children(EntityHandle parent) const;
    [[nodiscard]] bool SetParent(EntityHandle child, EntityHandle parent,
                                 ReparentMode mode = ReparentMode::KeepLocal);
    [[nodiscard]] bool ClearParent(EntityHandle child, ReparentMode mode = ReparentMode::KeepLocal);
    [[nodiscard]] bool DestroySubtree(EntityHandle root);

    /// A missing state component is neutral. Inactive nodes also stop drawing.
    [[nodiscard]] HierarchyState StateInHierarchy(EntityHandle entity) const noexcept;
    [[nodiscard]] std::vector<HierarchyState> StatesInHierarchy(
        std::span<const EntityHandle> order) const;

    /// A node without a transform acts as an identity group. World axes retain shear.
    /// KeepWorld fails without changes if local TRS cannot preserve shape and orientation.
    [[nodiscard]] std::optional<Math::AffineTransform> WorldTransform(EntityHandle entity) const;
    [[nodiscard]] std::unordered_map<EntityId, Math::AffineTransform> WorldTransforms() const;

    /// Project live transforms in caller order. Invalid handles retain identity.
    /// Call from the simulation thread with an optional dedicated worker pool.
    static constexpr std::size_t kParallelTransformThreshold = 2048;
    [[nodiscard]] std::vector<Math::AffineTransform> WorldTransforms(
        std::span<const EntityHandle> order, Core::JobSystem* jobs = nullptr) const;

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

    /// Tags use the same registered type IDs, storage and lifetime as components.
    template<typename Tag>
    bool AddTag(EntityHandle entity)
    {
        static_assert(std::is_empty_v<Tag>);
        if (!IsValid(entity) || HasComponent<Tag>(entity)) return false;
        const uint8_t marker[sizeof(Tag)]{};
        return WriteComponentRaw(entity.id, GetComponentTypeId<Tag>(), marker) != nullptr;
    }

    template<typename Tag>
    bool RemoveTag(EntityHandle entity)
    {
        static_assert(std::is_empty_v<Tag>);
        if (!HasComponent<Tag>(entity)) return false;
        RemoveComponent<Tag>(entity);
        return true;
    }

    template<typename Tag>
    [[nodiscard]] bool HasTag(EntityHandle entity) const noexcept
    {
        static_assert(std::is_empty_v<Tag>);
        return HasComponent<Tag>(entity);
    }

    /// Registered component intersection in ascending ID order.
    template<typename... Ts>
    [[nodiscard]] std::vector<EntityHandle> Query() const
    {
        return QueryRegistered({ComponentRegistry::Instance().GetId<Ts>()...});
    }

    [[nodiscard]] ChangeCursor Changes() const noexcept { return {m_worldId, m_revision}; }
    [[nodiscard]] bool ChangedSince(EntityHandle entity, ComponentTypeId type, ChangeCursor since) const noexcept;

    /// Call after writing through a mutable component pointer. Reads never advance the cursor.
    template<typename T>
    bool MarkModified(EntityHandle entity)
    {
        if (!HasComponent<T>(entity)) return false;
        auto& block = m_blocks.at(ComponentRegistry::Instance().GetId<T>());
        RecordWrite(block, entity.id, block.entityToSlot.at(entity.id), ComponentEvent::Modified);
        return true;
    }

    [[nodiscard]] ComponentObserverRegistry& Observers() noexcept { return m_observers; }
    void DispatchComponentEvents() { m_observers.Dispatch(); }

    /// A live entity with no components has an empty signature. Invalid handles have none.
    [[nodiscard]] std::optional<Archetype> GetArchetype(EntityHandle handle) const;

    /// Only entities with exactly this set of types, sorted by ID.
    [[nodiscard]] std::vector<EntityId> QueryExact(const Archetype& signature) const;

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
    [[nodiscard]] DenseStorageStats DenseStorage() const noexcept;

private:
    // ─── Entity storage ────────────────────────────────────────────────────────

    [[nodiscard]] std::vector<EntityHandle> QueryRegistered(std::initializer_list<ComponentTypeId> types) const;
    [[nodiscard]] std::vector<EntityId> SubtreeIds(EntityHandle root, bool includeSelf) const;
    bool ChangeParent(EntityHandle child, EntityId parent, ReparentMode mode);
    void Unlink(EntityId child);
    Math::Transform LocalOrIdentity(EntityId id) const;
    template<typename Value, typename Local>
    std::vector<Value> ProjectHierarchy(std::span<const EntityHandle> order,
                                        Core::JobSystem* jobs, Local local) const;

    friend class SystemCommandBuffer;
    friend class ParallelSystemExecutor;

    struct Replacement
    {
        ComponentBlock* block;
        uint32_t slot;
        std::span<const uint8_t> bytes;
    };
    bool PrepareReplacement(EntityHandle entity, ComponentTypeId type, std::span<const uint8_t> bytes,
                            std::vector<Replacement>& writes);
    void PublishReplacements(std::span<const Replacement> writes);

    static uint64_t NextWorldId() noexcept;
    void SwapStorage(WorldState& other) noexcept;

    // two worlds can have the same door with the same id
    // keep this local so both still get the same save and hash - arda
    uint64_t m_worldId{NextWorldId()};
    friend class Query;
    uint64_t m_revision{};
    // a revision points to one write even if the entity moved to another slot
    std::array<EntityId, 512> m_recentWrites{};
    ComponentObserverRegistry m_observers;
    std::unordered_map<EntityId, EntityId> m_parents;
    std::unordered_map<EntityId, std::set<EntityId>> m_children;
    std::unordered_set<EntityId>   m_alive;    ///< Fast alive-check.
    // Values beyond UINT16_MAX retire a slot instead of reviving generation zero.
    std::unordered_map<EntityId, uint32_t> m_versions;
    std::vector<EntityId>          m_freeList; ///< Recycled IDs not yet reused.
    EntityId                       m_nextId{1};///< Next ID to issue if free list empty.

    // ─── Component storage ─────────────────────────────────────────────────────

    std::unordered_map<ComponentTypeId, ComponentBlock> m_blocks; ///< One block per type.
    uint64_t m_hierarchyRevision{};

    // ─── Helpers ───────────────────────────────────────────────────────────────

    ComponentBlock* GetOrCreateBlock(ComponentTypeId id, std::size_t stride);

    ComponentBlock* FindMutableBlock(ComponentTypeId id) noexcept;

    uint8_t* ReplaceValue(ComponentBlock& block, uint32_t slot, std::span<const uint8_t> bytes);
    void RecordWrite(ComponentBlock& block, EntityId id, uint32_t slot, ComponentEvent event);
    void RemoveFromBlock(ComponentBlock& block, EntityId entity);

    /// Remove entity from every component block.
    void StripAllComponents(EntityId id);

    // ─── Serialization constants ───────────────────────────────────────────────

    static constexpr uint32_t kMagic   = 0x47415357u; ///< "WSAG" little-endian.
    static constexpr uint16_t kVersion = 1u;
    static constexpr uint16_t kHierarchyVersion = 2u;
    static constexpr uint16_t kLifetimeVersion = 3u;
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
    return const_cast<T*>(std::as_const(*this).GetComponent<T>(id));
}

template<typename T>
const T* WorldState::GetComponent(EntityId id) const noexcept
{
    const auto typeId = ComponentRegistry::Instance().TryGetId<T>();
    if (typeId == INVALID_COMPONENT_TYPE) return nullptr;
    const auto* block = GetBlock(typeId);
    return block ? block->template Find<T>(id) : nullptr;
}

template<typename T>
bool WorldState::HasComponent(EntityId id) const noexcept
{
    return GetComponent<T>(id) != nullptr;
}

template<typename T>
void WorldState::RemoveComponent(EntityId id)
{
    const auto typeId = ComponentRegistry::Instance().TryGetId<T>();
    if (auto* block = FindMutableBlock(typeId); block && block->type == typeid(T))
        RemoveFromBlock(*block, id);
}

} // namespace SagaEngine::ECS
