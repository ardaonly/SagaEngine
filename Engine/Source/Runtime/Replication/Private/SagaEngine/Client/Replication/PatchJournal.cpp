// SPDX-License-Identifier: MPL-2.0
/// @file PatchJournal.cpp
/// @brief Transactional patch journal for atomic ECS apply.

#include "SagaEngine/Client/Replication/PatchJournal.h"

#include "SagaEngine/Simulation/WorldState.h"

#include <algorithm>
#include <cstring>

namespace SagaEngine::Client::Replication {

// ─── Patch copy/move ───────────────────────────────────────────────────────

Patch::Patch(const Patch& other) noexcept
    : type(other.type)
{
    switch (type)
    {
        case PatchType::Spawn:
            std::memcpy(&data.spawn, &other.data.spawn, sizeof(EntitySpawnPatch));
            break;
        case PatchType::ComponentWrite:
            std::memcpy(&data.write, &other.data.write, sizeof(ComponentWritePatch));
            break;
        case PatchType::ComponentRemove:
            std::memcpy(&data.remove, &other.data.remove, sizeof(ComponentRemovePatch));
            break;
        case PatchType::Despawn:
            std::memcpy(&data.despawn, &other.data.despawn, sizeof(EntityDespawnPatch));
            break;
    }
}

Patch& Patch::operator=(const Patch& other) noexcept
{
    if (this == &other)
        return *this;
    type = other.type;
    switch (type)
    {
        case PatchType::Spawn:
            std::memcpy(&data.spawn, &other.data.spawn, sizeof(EntitySpawnPatch));
            break;
        case PatchType::ComponentWrite:
            std::memcpy(&data.write, &other.data.write, sizeof(ComponentWritePatch));
            break;
        case PatchType::ComponentRemove:
            std::memcpy(&data.remove, &other.data.remove, sizeof(ComponentRemovePatch));
            break;
        case PatchType::Despawn:
            std::memcpy(&data.despawn, &other.data.despawn, sizeof(EntityDespawnPatch));
            break;
    }
    return *this;
}

Patch::Patch(Patch&& other) noexcept : Patch(other) {}

Patch& Patch::operator=(Patch&& other) noexcept { return *this = other; }

// ─── Building ──────────────────────────────────────────────────────────────

bool PatchJournal::PushSpawn(EntitySpawnPatch patch) noexcept
{
    if (patchCount_ >= kMaxPatches)
        return false;
    if (patch.componentCount > kMaxSpawnComponents)
        return false;
    auto total = EstimatedBytes() + sizeof(EntitySpawnPatch);
    for (std::size_t i = 0; i < patch.componentCount; ++i)
        total += patch.components[i].dataLen;
    if (total > kMaxByteBudget)
        return false;

    Patch& p = patches_[patchCount_++];
    p.type = PatchType::Spawn;
    p.data.spawn = patch;
    return true;
}

bool PatchJournal::PushWrite(ComponentWritePatch patch) noexcept
{
    if (patchCount_ >= kMaxPatches)
        return false;
    if (EstimatedBytes() + sizeof(ComponentWritePatch) + patch.dataLen > kMaxByteBudget)
        return false;

    Patch& p = patches_[patchCount_++];
    p.type = PatchType::ComponentWrite;
    p.data.write = patch;
    return true;
}

bool PatchJournal::PushRemove(ComponentRemovePatch patch) noexcept
{
    if (patchCount_ >= kMaxPatches)
        return false;
    if (EstimatedBytes() + sizeof(ComponentRemovePatch) > kMaxByteBudget)
        return false;

    Patch& p = patches_[patchCount_++];
    p.type = PatchType::ComponentRemove;
    p.data.remove = patch;
    return true;
}

bool PatchJournal::PushDespawn(EntityDespawnPatch patch) noexcept
{
    if (patchCount_ >= kMaxPatches)
        return false;
    if (EstimatedBytes() + sizeof(EntityDespawnPatch) > kMaxByteBudget)
        return false;

    Patch& p = patches_[patchCount_++];
    p.type = PatchType::Despawn;
    p.data.despawn = patch;
    return true;
}

bool PatchJournal::IsFull() const noexcept
{
    return patchCount_ >= kMaxPatches || EstimatedBytes() >= kMaxByteBudget;
}

std::size_t PatchJournal::EstimatedBytes() const noexcept
{
    std::size_t total = 0;
    for (std::size_t i = 0; i < patchCount_; ++i)
    {
        switch (patches_[i].type)
        {
            case PatchType::Spawn:
                total += sizeof(EntitySpawnPatch);
                for (std::uint8_t c = 0; c < patches_[i].data.spawn.componentCount; ++c)
                    total += patches_[i].data.spawn.components[c].dataLen;
                break;
            case PatchType::ComponentWrite:
                total += sizeof(ComponentWritePatch) + patches_[i].data.write.dataLen;
                break;
            case PatchType::ComponentRemove:
                total += sizeof(ComponentRemovePatch);
                break;
            case PatchType::Despawn:
                total += sizeof(EntityDespawnPatch);
                break;
        }
    }
    return total;
}

void PatchJournal::Clear() noexcept
{
    patchCount_ = 0;
}

// ─── Deterministic ordering ────────────────────────────────────────────────

namespace {

/// Sort key for a patch.  Lower key = apply first.
struct PatchSortKey
{
    std::uint32_t entityId;
    std::uint32_t phase;
    std::uint32_t componentTypeId;

    bool operator>(const PatchSortKey& other) const noexcept
    {
        if (entityId != other.entityId)
            return entityId > other.entityId;
        if (phase != other.phase)
            return phase > other.phase;
        return componentTypeId > other.componentTypeId;
    }
};

PatchSortKey SortKeyOf(const Patch& p) noexcept
{
    switch (p.type)
    {
        case PatchType::Spawn:
            return {p.data.spawn.entityId, 0, 0};
        case PatchType::ComponentWrite:
            return {p.data.write.entityId, 1, p.data.write.typeId};
        case PatchType::ComponentRemove:
            return {p.data.remove.entityId, 1, p.data.remove.typeId};
        case PatchType::Despawn:
            return {p.data.despawn.entityId, 2, 0};
    }
    return {0, 0, 0};
}

const std::uint8_t* SpawnData(const EntitySpawnPatch::ComponentEntry& entry) noexcept
{
    return entry.dataLen <= kMaxInlineComponentData ? entry.inlineData : entry.dataPtr;
}

ValidateResult CheckComponent(const Simulation::WorldState& world, ECS::ComponentTypeId type,
                              const std::uint8_t* bytes, std::size_t length) noexcept
{
    const auto stride = world.ComponentSize(type);
    if (!stride || type == ECS::INVALID_COMPONENT_TYPE)
        return ValidateResult::ComponentNotRegistered;
    if (!bytes || length != stride)
        return ValidateResult::DataSizeMismatch;
    return ValidateResult::Ok;
}

} // namespace

void PatchJournal::Sort() noexcept
{
    if (patchCount_ <= 1)
        return;

    // Insertion sort — small n, deterministic, cache-friendly.
    for (std::size_t i = 1; i < patchCount_; ++i)
    {
        Patch temp = patches_[i];
        PatchSortKey keyI = SortKeyOf(temp);
        std::size_t j = i;

        while (j > 0 && SortKeyOf(patches_[j - 1]) > keyI)
        {
            patches_[j] = patches_[j - 1];
            --j;
        }
        patches_[j] = temp;
    }
}

// ─── Validate (pure, no side effects) ──────────────────────────────────────

ValidateResult PatchJournal::Validate(Simulation::WorldState& world) const noexcept
{
    // Sorted patches for one entity are adjacent. Resolve its prospective lifetime
    // without changing the world until every record has passed validation.
    ECS::EntityId entity = ECS::INVALID_ENTITY_ID;
    bool spawned = false;
    bool despawned = false;
    for (std::size_t i = 0; i < patchCount_; ++i)
    {
        const Patch& p = patches_[i];
        const auto key = SortKeyOf(p);
        if (i && SortKeyOf(patches_[i - 1]) > key)
            return ValidateResult::Unsorted;
        const auto id = key.entityId;
        if (id == ECS::INVALID_ENTITY_ID)
            return ValidateResult::EntityNotFound;
        if (id != entity)
        {
            entity = id;
            spawned = false;
            despawned = false;
        }
        if (despawned)
            return ValidateResult::EntityNotFound;
        if (p.type != PatchType::Spawn && !spawned && !world.IsAlive(id))
            return ValidateResult::EntityNotFound;

        switch (p.type)
        {
            case PatchType::Spawn:
            {
                const auto& spawn = p.data.spawn;
                if (spawned || world.IsAlive(id))
                    return ValidateResult::EntityAlreadyExists;
                if (spawn.generation > UINT16_MAX ||
                    !world.CanSpawn({id, static_cast<ECS::EntityVersion>(spawn.generation)}))
                    return ValidateResult::GenerationMismatch;
                for (std::size_t c = 0; c < spawn.componentCount; ++c)
                {
                    const auto& entry = spawn.components[c];
                    for (std::size_t prev = 0; prev < c; ++prev)
                        if (spawn.components[prev].typeId == entry.typeId)
                            return ValidateResult::InvalidSpawn;
                    const auto result = CheckComponent(world, entry.typeId, SpawnData(entry), entry.dataLen);
                    if (result != ValidateResult::Ok)
                        return result;
                }
                spawned = true;
                break;
            }
            case PatchType::ComponentWrite:
            {
                const auto& write = p.data.write;
                const auto result = CheckComponent(world, write.typeId, write.data, write.dataLen);
                if (result != ValidateResult::Ok)
                    return result;
                break;
            }
            case PatchType::ComponentRemove:
                break;
            case PatchType::Despawn:
            {
                if (spawned)
                    return ValidateResult::InvalidSpawn;
                const auto generation = p.data.despawn.generation;
                if (world.Resolve(id).version != generation)
                    return ValidateResult::GenerationMismatch;
                despawned = true;
                break;
            }
        }
    }

    return ValidateResult::Ok;
}

// ─── Commit (deterministic order) ──────────────────────────────────────────

ValidateResult PatchJournal::Commit(Simulation::WorldState& world) const noexcept
{
    const auto validation = Validate(world);
    if (validation != ValidateResult::Ok)
        return validation;

    for (std::size_t i = 0; i < patchCount_; ++i)
    {
        const Patch& p = patches_[i];
        switch (p.type)
        {
            case PatchType::Spawn:
            {
                const auto& spawn = p.data.spawn;
                if (!world.SpawnEntity({spawn.entityId, static_cast<ECS::EntityVersion>(spawn.generation)}))
                    return ValidateResult::GenerationMismatch;
                for (std::size_t c = 0; c < spawn.componentCount; ++c)
                {
                    const auto& entry = spawn.components[c];
                    if (!world.WriteComponentRaw(spawn.entityId, entry.typeId, {SpawnData(entry), entry.dataLen}))
                        return ValidateResult::DataSizeMismatch;
                }
                break;
            }

            case PatchType::ComponentWrite:
            {
                const auto& write = p.data.write;
                if (!world.IsAlive(write.entityId))
                    return ValidateResult::EntityNotFound;

                if (!write.data || !world.WriteComponentRaw(write.entityId, write.typeId,
                        {write.data, write.dataLen}))
                    return ValidateResult::DataSizeMismatch;
                break;
            }

            case PatchType::ComponentRemove:
            {
                const auto& remove = p.data.remove;
                if (!world.IsAlive(remove.entityId))
                    return ValidateResult::EntityNotFound;

                world.RemoveComponentRaw(remove.entityId, remove.typeId);
                break;
            }

            case PatchType::Despawn:
            {
                world.DestroyEntity(p.data.despawn.entityId);
                break;
            }
        }
    }

    return ValidateResult::Ok;
}

ValidateResult PatchJournal::Apply(Simulation::WorldState& world) noexcept
{
    Sort();
    return Commit(world);
}

} // namespace SagaEngine::Client::Replication
