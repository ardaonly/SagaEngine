// SPDX-License-Identifier: MPL-2.0
/// @file EcsSnapshotCodec.h
/// @brief Capture and restore replicated ECS component values.

#pragma once

#include "SagaEngine/ECS/WorldState.h"
#include "SagaEngine/Replication/DeltaSnapshot.h"

namespace SagaEngine::Replication {

/// Components without a wire representation stay local.
[[nodiscard]] bool HasSnapshotCodec(ECS::ComponentTypeId type);
[[nodiscard]] bool CaptureEntity(const ECS::WorldState& world, ECS::EntityHandle handle, EntityDelta& image);
/// Send a complete image on a lifetime or component set change, otherwise only changed values.
[[nodiscard]] EntityDelta CompareImage(const EntityDelta& image, const EntityDelta* previous);
/// True only for a small translation with no other wire changes.
[[nodiscard]] bool IsSmallTranslation(const EntityDelta& change, const EntityDelta& previous,
                                      ECS::ComponentTypeId requiredType, float distance);
[[nodiscard]] bool RestoreComponent(ECS::WorldState& world, ECS::EntityId entity,
                                    ECS::ComponentTypeId type, std::span<const uint8_t> bytes);

} // namespace SagaEngine::Replication
