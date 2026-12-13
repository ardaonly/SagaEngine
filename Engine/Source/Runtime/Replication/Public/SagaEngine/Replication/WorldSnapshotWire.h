// SPDX-License-Identifier: MPL-2.0
/// @file WorldSnapshotWire.h
/// @brief Server-side snapshot builder for full-world and delta replication.
///
/// Layer  : SagaEngine / Replication
/// Purpose: Production-level snapshot builder that produces binary wire-format
///          payloads for network transmission. Supports:
///            - Full world snapshots (client connect / stale baseline)
///            - Incremental deltas (only dirty entities since client ACK)
///            - Component mask system for selective replication
///            - Cache-friendly contiguous memory layout
///            - Zero-allocation during serialization (pre-allocated pools)
///
/// Wire format (full snapshot):
///   [WorldSnapshotHeader: 32 bytes]
///     magic(4) | version(4) | sequenceNumber(4) | timestamp(4) |
///     entityCount(4) | totalPayloadSize(4) | checksum(4) | reserved(4)
///   [Per Entity:]
///     entityId(4) | generation(4) | componentMask(8) | dataSize(4)
///     [component data: dataSize bytes]
///
/// Wire format (delta):
///   [DeltaSnapshotHeader: 32 bytes]
///     sequenceNumber(4) | baseSequenceNumber(4) | entityCount(4) |
///     totalPayloadSize(4) | checksum(4) | flags(4) | reserved(8)
///   [Per Entity:]
///     entityId(4) | generation(4) | componentMask(8) | dirtyMask(8) |
///     dataSize(4) | deleted(1) | padding(3)
///     [component data: dataSize bytes]

#pragma once

#include "SagaEngine/Replication/SnapshotBuilder.h"

namespace SagaEngine::Replication {

inline constexpr ComponentMask COMPONENT_TRANSFORM = SagaShared::Replication::COMPONENT_TRANSFORM;
inline constexpr ComponentMask COMPONENT_PHYSICS = SagaShared::Replication::COMPONENT_PHYSICS;
inline constexpr ComponentMask COMPONENT_RENDER = SagaShared::Replication::COMPONENT_RENDER;
inline constexpr ComponentMask COMPONENT_ANIMATION = SagaShared::Replication::COMPONENT_ANIMATION;
inline constexpr ComponentMask COMPONENT_AUDIO = SagaShared::Replication::COMPONENT_AUDIO;
inline constexpr ComponentMask COMPONENT_NETWORK = SagaShared::Replication::COMPONENT_NETWORK;
inline constexpr ComponentMask COMPONENT_CUSTOM_0 = SagaShared::Replication::COMPONENT_CUSTOM_0;
inline constexpr ComponentMask COMPONENT_CUSTOM_1 = SagaShared::Replication::COMPONENT_CUSTOM_1;
inline constexpr ComponentMask COMPONENT_CUSTOM_2 = SagaShared::Replication::COMPONENT_CUSTOM_2;
inline constexpr ComponentMask COMPONENT_CUSTOM_3 = SagaShared::Replication::COMPONENT_CUSTOM_3;

using NetEntityId = SagaShared::Replication::NetEntityId;
using EntityDirtyState = SagaShared::Replication::EntityDirtyState;

} // namespace SagaEngine::Replication
