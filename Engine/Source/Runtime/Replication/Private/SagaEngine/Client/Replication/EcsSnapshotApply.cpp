// SPDX-License-Identifier: MPL-2.0
/// @file EcsSnapshotApply.cpp
/// @brief Authority-aware ECS apply functions for replication pipeline.

#include "SagaEngine/Client/Replication/EcsSnapshotApply.h"
#include "SagaEngine/Client/Replication/DeltaSnapshotWire.h"

#include "SagaEngine/Replication/EcsSnapshotCodec.h"
#include "SagaShared/Replication/SnapshotContracts.hpp"
#include "SagaEngine/Simulation/WorldState.h"

#include "SagaEngine/Core/Log/Log.h"

#include <algorithm>
#include <cstring>
#include <memory>
#include <deque>
#include <unordered_set>
#include "SagaEngine/ECS/Components/TransformComponent.h"

namespace SagaEngine::Client::Replication {

namespace {

constexpr const char* kLogTag = "Replication";

using SagaShared::Replication::kEntityImage;
using SagaShared::Replication::kEntityPatch;
namespace Wire = ::SagaEngine::Replication;

struct ImageView
{
    ECS::EntityKey key;
    bool replace = false;
    std::vector<std::pair<ECS::ComponentTypeId, std::span<const uint8_t>>> components;
};

bool ReadImage(const uint8_t*& payload, std::size_t& remaining, ImageView& image)
{
    if (remaining < 4) return false;
    uint16_t count = 0;
    std::memcpy(&image.key.version, payload, 2);
    std::memcpy(&count, payload + 2, 2);
    payload += 4;
    remaining -= 4;
    if (count > SagaShared::Replication::kMaxEntityComponents) return false;
    image.components.reserve(count);
    for (uint16_t i = 0; i < count; ++i)
    {
        if (remaining < 4) return false;
        uint16_t type = 0, length = 0;
        std::memcpy(&type, payload, 2);
        std::memcpy(&length, payload + 2, 2);
        payload += 4;
        remaining -= 4;
        if (length == 0 || length > remaining ||
            (!image.components.empty() && image.components.back().first >= type)) return false;
        image.components.emplace_back(type, std::span<const uint8_t>{payload, length});
        payload += length;
        remaining -= length;
    }
    return true;
}

bool ApplyImage(Simulation::WorldState& world, const AuthorityTable& authority, const ImageView& image)
{
    if (image.replace)
    {
        if (!world.RestoreEntity(image.key)) return false;
        const auto signature = world.GetArchetype(world.Resolve(image.key.id));
        for (auto type : signature->GetComponentTypes())
        {
            if (authority.Get(type) == ReplicationAuthority::ClientOnly || !Wire::HasSnapshotCodec(type))
                continue;
            if (std::none_of(image.components.begin(), image.components.end(),
                    [type](const auto& field) { return field.first == type; }))
                world.RemoveComponentRaw(image.key.id, type);
        }
    }
    else
    {
        const auto current = world.Resolve(image.key.id);
        if (!current.IsValid() || current.version != image.key.version) return false;
    }
    for (const auto& [type, bytes] : image.components)
        if (authority.Get(type) != ReplicationAuthority::ClientOnly &&
            !Wire::RestoreComponent(world, image.key.id, type, bytes)) return false;
    return true;
}

} // namespace

// ─── Authority table ───────────────────────────────────────────────────────

AuthorityTable g_AuthorityTable;

const char* AuthorityToString(ReplicationAuthority auth) noexcept
{
    switch (auth)
    {
        case ReplicationAuthority::ServerOwned:     return "ServerOwned";
        case ReplicationAuthority::ClientPredicted: return "ClientPredicted";
        case ReplicationAuthority::ClientOnly:      return "ClientOnly";
        default:                                    return "Unknown";
    }
}

void AuthorityTable::Register(ECS::ComponentTypeId typeId, ReplicationAuthority auth) noexcept
{
    if (typeId < kMaxComponentTypes)
        table_[typeId] = static_cast<std::uint8_t>(auth);
}

ReplicationAuthority AuthorityTable::Get(ECS::ComponentTypeId typeId) const noexcept
{
    if (typeId >= kMaxComponentTypes)
        return ReplicationAuthority::ClientOnly;
    return static_cast<ReplicationAuthority>(table_[typeId]);
}

void AuthorityTable::Reset() noexcept
{
    std::memset(table_, static_cast<std::uint8_t>(ReplicationAuthority::ClientOnly), sizeof(table_));
}

// ─── Full snapshot apply ───────────────────────────────────────────────────

FullSnapshotApplyFn MakeFullSnapshotApplyFn(const AuthorityTable& authority)
{
    const auto decode = [&authority](Simulation::WorldState& world, const DecodedWorldSnapshot& snapshot,
                                     const Simulation::WorldState& destination) -> bool {
        // Decode the snapshot payload using the wire format:
        //   [entityId:4][componentCount:2]
        //   [Per Component: typeId(2) | dataLen(2) | data(N)]
        const std::uint8_t* payload = snapshot.payload.data();
        std::size_t remaining = snapshot.payload.size();

        // Track which entity IDs the server sent for despawning stale client entities.
        std::unordered_set<std::uint32_t> serverEntityIds;

        while (remaining >= 6)
        {
            std::uint32_t entityId = 0;
            std::uint16_t compCount = 0;
            std::memcpy(&entityId, payload, 4);
            std::memcpy(&compCount, payload + 4, 2);
            payload += 6;
            remaining -= 6;

            if (!serverEntityIds.insert(entityId).second) return false;
            if (compCount == kEntityImage)
            {
                ImageView image{{entityId, 0}, true, {}};
                if (!ReadImage(payload, remaining, image) || !ApplyImage(world, authority, image))
                    return false;
                continue;
            }
            if (compCount > SagaShared::Replication::kMaxEntityComponents ||
                !world.RestoreEntity({entityId, 0})) return false;

            for (std::uint16_t c = 0; c < compCount; ++c)
            {
                if (remaining < 4)
                {
                    LOG_ERROR(kLogTag,
                              "EcsSnapshotApply: component header truncated "
                              "(remaining=%zu, need=4)",
                              remaining);
                    return false;
                }

                std::uint16_t typeId = 0, dataLen = 0;
                std::memcpy(&typeId, payload, 2);
                std::memcpy(&dataLen, payload + 2, 2);
                payload += 4;
                remaining -= 4;

                if (dataLen > remaining)
                {
                    LOG_ERROR(kLogTag,
                              "EcsSnapshotApply: component dataLen %u exceeds remaining %zu",
                              static_cast<unsigned>(dataLen), remaining);
                    return false;
                }

                // Check authority — skip ClientOnly components.
                ReplicationAuthority auth = authority.Get(typeId);
                if (auth == ReplicationAuthority::ClientOnly)
                {
                    payload += dataLen;
                    remaining -= dataLen;
                    continue;
                }

                if (!world.WriteComponentRaw(entityId, typeId, {payload, dataLen}))
                {
                    LOG_WARN(kLogTag, "EcsSnapshotApply: incompatible size for component %u", typeId);
                    return false;
                }

                payload += dataLen;
                remaining -= dataLen;
            }
        }

        if (remaining != 0 || serverEntityIds.size() != snapshot.entityCount)
            return false;

        for (auto id : destination.GetAliveEntities())
        {
            if (!serverEntityIds.contains(id))
                world.DestroyEntity(id);
        }

        return true;
    };
    return [decode](Simulation::WorldState& destination, const DecodedWorldSnapshot& snapshot) {
        // same world just a new snapshot so keep the handles alive
        return destination.TryUpdate([&](Simulation::WorldState& draft) {
            return decode(draft, snapshot, destination);
        });
    };
}

// ─── Delta snapshot apply ──────────────────────────────────────────────────

DeltaSnapshotApplyFn MakeDeltaSnapshotApplyFn(const AuthorityTable& authority)
{
    return [&authority](Simulation::WorldState& world, const DecodedDeltaSnapshot& delta) -> bool {
        // Decode the delta payload into a PatchJournal.
        // The fixed journal is several MiB. Reuse one allocation on each apply thread.
        static thread_local auto storage = std::make_unique<PatchJournal>();
        auto& journal = *storage;
        journal.Clear();
        // Each write patch borrows its bytes until journal.Apply() completes.
        std::deque<ECS::TransformComponent> mergedTransforms;

        // The delta payload uses the wire format:
        // [entityId:4][componentCount:2][typeId:2][dataLen:2][data:N]...
        const std::uint8_t* payload = delta.payload.data();
        std::size_t remaining = delta.payload.size();
        std::size_t records = 0;
        std::vector<ImageView> images;
        std::unordered_set<ECS::EntityId> seen;

        while (remaining >= 6)  // Minimum: entityId(4) + componentCount(2).
        {
            std::uint32_t entityId = 0;
            std::uint16_t compCount = 0;
            std::memcpy(&entityId, payload, 4);
            std::memcpy(&compCount, payload + 4, 2);
            payload += 6;
            remaining -= 6;

            ++records;
            if (!seen.insert(entityId).second) return false;
            if (compCount == kEntityImage || compCount == kEntityPatch)
            {
                auto& image = images.emplace_back(ImageView{{entityId, 0}, compCount == kEntityImage, {}});
                if (!ReadImage(payload, remaining, image)) return false;
                continue;
            }
            // Tombstone check.
            if (compCount == kWireTombstoneMarker || compCount == kWireVersionedTombstoneMarker)
            {
                // Never substitute the current local generation for a delayed legacy record.
                ECS::EntityVersion generation = 0;
                if (compCount == kWireVersionedTombstoneMarker)
                {
                    if (remaining < sizeof(generation))
                        return false;
                    std::memcpy(&generation, payload, sizeof(generation));
                    payload += sizeof(generation);
                    remaining -= sizeof(generation);
                }
                if (!journal.PushDespawn({entityId, generation}))
                    return false;
                continue;
            }

            // old packets never carried a generation so only the first occupant can use them
            if (compCount > kMaxComponentsPerEntity || world.Resolve(entityId).version != 0) return false;
            for (std::uint16_t c = 0; c < compCount; ++c)
            {
                if (remaining < 4)
                    return false;
                std::uint16_t typeId = 0, dataLen = 0;
                std::memcpy(&typeId, payload, 2);
                std::memcpy(&dataLen, payload + 2, 2);
                payload += 4;
                remaining -= 4;

                if (dataLen > remaining)
                {
                    LOG_ERROR(kLogTag,
                              "EcsSnapshotApply: delta component dataLen %u exceeds remaining %zu",
                              static_cast<unsigned>(dataLen), remaining);
                    return false;
                }

                // Check authority.
                ReplicationAuthority auth = authority.Get(typeId);
                if (auth == ReplicationAuthority::ClientOnly)
                {
                    // Skip — server should never send ClientOnly updates.
                    payload += dataLen;
                    remaining -= dataLen;
                    continue;
                }

                ComponentWritePatch writePatch{};
                writePatch.entityId = entityId;
                writePatch.typeId   = typeId;
                writePatch.data     = payload;
                writePatch.dataLen  = dataLen;
                if (typeId == ECS::TransformComponent::kTypeId &&
                    dataLen == sizeof(ECS::TransformComponent))
                {
                    ECS::TransformComponent incoming{};
                    std::memcpy(&incoming, payload, dataLen);
                    const auto* block = world.GetBlock(typeId);
                    if (incoming.dirty.bits == (uint64_t{1} << ECS::TransformComponent::kPosition) &&
                        block && block->stride == dataLen)
                    {
                        auto slot = block->entityToSlot.find(entityId);
                        if (slot != block->entityToSlot.end())
                        {
                            auto& merged = mergedTransforms.emplace_back();
                            std::memcpy(&merged, block->data.data() + slot->second * block->stride, dataLen);
                            merged.transform.position = incoming.transform.position;
                            merged.MarkPositionDirty();
                            writePatch.data = reinterpret_cast<const uint8_t*>(&merged);
                        }
                    }
                }
                if (!journal.PushWrite(writePatch)) return false;

                payload += dataLen;
                remaining -= dataLen;
            }
        }

        // Two-step apply: sort → validate → commit.
        if (remaining != 0 || records != delta.dirtyEntityCount)
            return false;
        if (!images.empty())
        {
            return world.TryUpdate([&](Simulation::WorldState& draft) {
                for (const auto& image : images)
                    if (!ApplyImage(draft, authority, image)) return false;
                return journal.Apply(draft) == ValidateResult::Ok;
            });
        }
        ValidateResult vr = journal.Apply(world);
        if (vr != ValidateResult::Ok)
        {
            LOG_WARN(kLogTag,
                     "EcsSnapshotApply: patch journal apply failed (result=%d)",
                     static_cast<int>(vr));
            return false;
        }

        return true;
    };
}

// ─── Canonical world hash ──────────────────────────────────────────────────

std::uint64_t ComputeCanonicalWorldHash(
    const Simulation::WorldState& world,
    const AuthorityTable& authority) noexcept
{
    // The simplest correct approach: serialize the world state and
    // hash the resulting bytes.  WorldState::Serialize() is
    // deterministic (entities sorted by ID, types by TypeId) so
    // identical states always produce identical hashes.
    //
    // For fine-grained subsystem-level hashing, use GranularWorldHash
    // instead.
    (void)authority;  // Serialize() already excludes ClientOnly components
                      // if they are registered as such.

    auto bytes = world.Serialize();

    // FNV-1a 64-bit hash.
    std::uint64_t hash = 14695981039346656037ULL;
    for (std::uint8_t b : bytes)
    {
        hash ^= static_cast<std::uint64_t>(b);
        hash *= 1099511628211ULL;
    }
    return hash;
}

} // namespace SagaEngine::Client::Replication
