// SPDX-License-Identifier: MPL-2.0
/// @file Archetype.h
/// @brief Canonical component signatures for WorldState.

#pragma once

#include "SagaEngine/ECS/Component.h"

#include <memory>
#include <vector>

namespace SagaEngine::ECS
{

class Archetype
{
public:
    Archetype() = default;
    explicit Archetype(std::vector<ComponentTypeId> componentTypes);

    [[nodiscard]] const std::vector<ComponentTypeId>& GetComponentTypes() const noexcept { return m_ComponentTypes; }
    [[nodiscard]] bool HasComponent(ComponentTypeId type) const noexcept;
    bool operator==(const Archetype&) const = default;
    [[nodiscard]] std::size_t GetHash() const noexcept;

private:
    // we only keep the types here
    // a second list of entities gets out of sync when a snapshot comes in - arda
    std::vector<ComponentTypeId> m_ComponentTypes;
};

/// Optional interning for callers that reuse the same signatures across worlds.
class ArchetypeManager
{
public:
    const Archetype& GetOrCreateArchetype(const std::vector<ComponentTypeId>& types);
    [[nodiscard]] const Archetype* GetArchetype(const std::vector<ComponentTypeId>& types) const;
    [[nodiscard]] const auto& GetAllArchetypes() const noexcept { return m_Archetypes; }

private:
    [[nodiscard]] const Archetype* Find(const Archetype& key) const;
    std::vector<std::unique_ptr<const Archetype>> m_Archetypes;
};

} // namespace SagaEngine::ECS
