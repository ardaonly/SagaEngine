// SPDX-License-Identifier: MPL-2.0
/// @file EntityStateComponent.h
/// @brief Whether an entity takes part in the world and whether it is drawn.

#pragma once

#include <cstdint>
#include <type_traits>

namespace SagaEngine::ECS {

/// Local flags only. Ancestor changes never overwrite the stored values.
///
/// An inactive entity is left out of physics, triggers and drawing. A hidden
/// entity still runs its behaviors and keeps its body; only drawing stops.
struct EntityStateComponent
{
    static constexpr std::uint16_t kTypeId = 2;

    bool active = true;
    bool visible = true;
};

static_assert(std::is_trivially_copyable_v<EntityStateComponent>,
              "EntityStateComponent must be trivially copyable for serialization.");

} // namespace SagaEngine::ECS
