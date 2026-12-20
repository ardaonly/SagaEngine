// SPDX-License-Identifier: MPL-2.0
/// @file DeltaSnapshot.h
/// @brief Component-level delta diff computation and wire encoding.
///
/// Layer  : SagaEngine / Replication
/// Purpose: DeltaSnapshot computes the minimum set of component bytes that
///          must be transmitted to bring a specific client's understanding of
///          the world from its ACKed baseline to the current server state.
///
/// Wire format per entity in a DeltaSnapshot packet:
///   Legacy [entityId:4][componentCount:2]
///   ECS [entityId:4][image 0xFFFD or patch 0xFFFC:2][generation:2][componentCount:2]
///   For each component:
///     [componentTypeId:2][dataLength:2][data:N]
///
/// Guarantees:
///   - Components not marked dirty since baseline are omitted.
///   - New entities always receive a full component dump regardless of dirty state.
///   - A legacy tombstone (0xFFFF) refers to generation zero only.
///     For recycled IDs, 0xFFFE is followed by the 16-bit entity generation.
///   - If the payload exceeds kMaxSnapshotBytes the builder splits it into
///     multiple MTU-safe chunks, each with its own DeltaChunkHeader.

#pragma once

#include "SagaEngine/ECS/Entity.h"
#include "SagaEngine/ECS/Component.h"
#include "SagaEngine/Replication/ReplicationState.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>

namespace SagaEngine::Replication
{

// ─── Constants ────────────────────────────────────────────────────────────────

static constexpr uint16_t    kTombstoneComponentCount = 0xFFFF;
static constexpr uint16_t    kVersionedTombstoneCount = 0xFFFE;
static constexpr uint32_t    kDeltaSnapshotVersion    = 1;
static constexpr std::size_t kMaxSnapshotBytes        = 1200;   ///< MTU-safe payload cap

// ─── ComponentData ────────────────────────────────────────────────────────────

struct ComponentData
{
    ComponentTypeId      typeId{0};
    std::vector<uint8_t> bytes;
};

// ─── EntityDelta ──────────────────────────────────────────────────────────────

struct EntityDelta
{
    EntityId                    entityId{0};
    bool                        isTombstone{false};
    bool                        isNew{false}; ///< Replace the replicated component set for this lifetime.
    std::vector<ComponentData>  components;
    ECS::EntityVersion          generation{0};
    bool                        versioned{false};  ///< Explicit generation zero on a patch.

    [[nodiscard]] bool HasGeneration() const noexcept { return isNew || versioned || generation != 0; }

    [[nodiscard]] bool FitsWire() const noexcept
    {
        if (isTombstone) return components.empty();
        if (components.size() >= 0xFFFCu) return false;
        for (const auto& component : components)
            if (component.typeId > UINT16_MAX || component.bytes.size() > UINT16_MAX) return false;
        return true;
    }

    [[nodiscard]] std::size_t EstimatedWireBytes() const noexcept
    {
        if (isTombstone)
            return generation == 0 ? 6 : 8;
        std::size_t total = HasGeneration() ? 10 : 6; // entityId(4) + componentCount(2)
        for (const auto& c : components)
            total += 4 + c.bytes.size(); // typeId(2) + len(2) + data
        return total;
    }
};

// ─── DeltaChunkHeader ──────────────────────────────────────────────────────

struct DeltaChunkHeader
{
    uint32_t version{kDeltaSnapshotVersion};
    uint64_t serverTick{0};
    uint64_t sequence{0};
    uint64_t ackSequence{0};
    uint32_t entityCount{0};
    uint32_t payloadBytes{0};
};


/// Serialize one component into outBuf. Returns bytes written, or 0 on failure.
class DeltaSnapshotBuilder final
{
public:
    DeltaSnapshotBuilder() = default;

    DeltaSnapshotBuilder(const DeltaSnapshotBuilder&)            = delete;
    DeltaSnapshotBuilder& operator=(const DeltaSnapshotBuilder&) = delete;

    void BeginSnapshot(ClientId clientId,
                       uint64_t serverTick,
                       uint64_t sequence,
                       uint64_t clientLastAckedSequence);

    void SetSchemaVersion(uint32_t schemaVersion) { m_schemaVersion = schemaVersion; }
    static constexpr std::size_t kVersionedHeaderSize = 40;

    void AddEntity(const EntityDelta& delta);
    void AddTombstone(EntityId entityId, ECS::EntityVersion generation = 0);

    /// Finalise and return MTU-split chunks. Each chunk carries a full header.
    [[nodiscard]] std::vector<std::vector<uint8_t>> Finalize();

    /// Encode the same entity images in a complete v3 client snapshot.
    [[nodiscard]] std::vector<uint8_t> FinalizeFull() const;

    void Reset();

    /// Wire size of the snapshot header (used by Decode).
    static constexpr std::size_t kHeaderWireSize =
        sizeof(uint32_t) +  // version
        sizeof(uint64_t) +  // serverTick
        sizeof(uint64_t) +  // sequence
        sizeof(uint64_t) +  // ackSequence
        sizeof(uint32_t) +  // entityCount
        sizeof(uint32_t);   // payloadBytes

private:
    void PatchHeader(std::vector<uint8_t>& buf, uint32_t entityCount) const;
    void WriteEntityDelta(std::vector<uint8_t>& buf, const EntityDelta& delta) const;

    uint32_t                 m_schemaVersion{0};
    ClientId                 m_clientId{0};
    DeltaChunkHeader      m_header;
    std::vector<EntityDelta> m_pendingDeltas;

};

// ─── DeltaSnapshotDecoder ─────────────────────────────────────────────────────

class DeltaSnapshotDecoder final
{
public:
    DeltaSnapshotDecoder() = default;

    /// Decode a raw payload. Returns false if the payload is malformed.
    [[nodiscard]] bool Decode(const uint8_t* data, std::size_t size);

    [[nodiscard]] const DeltaChunkHeader&      GetHeader() const noexcept;
    [[nodiscard]] const std::vector<EntityDelta>& GetDeltas() const noexcept;

    void Clear();

private:
    DeltaChunkHeader      m_header;
    std::vector<EntityDelta> m_deltas;
};

} // namespace SagaEngine::Replication
