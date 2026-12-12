// SPDX-License-Identifier: MPL-2.0
/// @file Archetype.cpp
/// @brief Signature lookup and exact matches over live component blocks.

#include "SagaEngine/ECS/Archetype.h"
#include "SagaEngine/ECS/WorldState.h"
#include <algorithm>
#include <functional>

namespace SagaEngine::ECS
{

Archetype::Archetype(std::vector<ComponentTypeId> componentTypes)
    : m_ComponentTypes(std::move(componentTypes))
{
    std::sort(m_ComponentTypes.begin(), m_ComponentTypes.end());
    m_ComponentTypes.erase(
        std::unique(m_ComponentTypes.begin(), m_ComponentTypes.end()),
        m_ComponentTypes.end());
}

bool Archetype::HasComponent(ComponentTypeId type) const noexcept
{
    return std::binary_search(m_ComponentTypes.begin(), m_ComponentTypes.end(), type);
}

std::size_t Archetype::GetHash() const noexcept
{
    size_t hash = 0;
    std::hash<ComponentTypeId> hasher;
    for (auto type : m_ComponentTypes) {
        hash ^= hasher(type) + 0x9e3779b9 + (hash << 6) + (hash >> 2);
    }
    return hash;
}

const Archetype* ArchetypeManager::Find(const Archetype& key) const
{
    for (const auto& signature : m_Archetypes)
        if (*signature == key)
            return signature.get();
    return nullptr;
}

const Archetype& ArchetypeManager::GetOrCreateArchetype(const std::vector<ComponentTypeId>& types)
{
    Archetype key(types);
    if (const auto* found = Find(key))
        return *found;
    m_Archetypes.push_back(std::make_unique<const Archetype>(std::move(key)));
    return *m_Archetypes.back();
}

const Archetype* ArchetypeManager::GetArchetype(const std::vector<ComponentTypeId>& types) const
{
    return Find(Archetype(types));
}

std::optional<Archetype> WorldState::GetArchetype(EntityHandle handle) const
{
    if (!IsValid(handle))
        return std::nullopt;

    std::vector<ComponentTypeId> types;
    for (const auto& [type, block] : m_blocks)
        if (block.entityToSlot.contains(handle.id))
            types.push_back(type);
    return Archetype(std::move(types));
}

std::vector<EntityId> WorldState::QueryExact(const Archetype& signature) const
{
    auto matches = Query(signature.GetComponentTypes());
    if (matches.empty()) return matches;

    std::vector<const ComponentBlock*> excluded;
    for (const auto& [type, block] : m_blocks)
        if (!block.entities.empty() && !signature.HasComponent(type))
            excluded.push_back(&block);

    std::erase_if(matches, [&](EntityId id) {
        return std::any_of(excluded.begin(), excluded.end(), [id](const auto* block) {
            return block->entityToSlot.contains(id);
        });
    });
    return matches;
}

} // namespace SagaEngine::ECS
