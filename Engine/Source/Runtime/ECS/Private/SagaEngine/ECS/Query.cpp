// SPDX-License-Identifier: MPL-2.0
/// @file Query.cpp
/// @brief Deterministic component selection and change filters.

#include "SagaEngine/ECS/Query.h"

#include <algorithm>

namespace SagaEngine::ECS
{

Query::Query(const WorldState* world) : m_world(world) {}

Query& Query::WithComponent(ComponentTypeId type)
{
    if (std::find(m_required.begin(), m_required.end(), type) == m_required.end())
        m_required.push_back(type);
    return *this;
}

Query& Query::WithoutComponent(ComponentTypeId type)
{
    m_excluded.push_back(type);
    return *this;
}

Query& Query::WithFilter(FilterFunc filter)
{
    m_filter = std::move(filter);
    return *this;
}

bool Query::Matches(EntityHandle entity) const
{
    if (!m_world->IsValid(entity)) return false;
    const auto has = [&](ComponentTypeId type) {
        const auto* block = m_world->GetBlock(type);
        return block && block->entityToSlot.contains(entity.id) &&
               block->Matches(ComponentRegistry::Instance().Find(type));
    };
    if (!std::all_of(m_required.begin(), m_required.end(), has) ||
        std::any_of(m_excluded.begin(), m_excluded.end(), has)) return false;
    for (const auto& [type, since] : m_changes)
        if (!m_world->ChangedSince(entity, type, since)) return false;
    return true;
}

std::vector<EntityHandle> Query::Handles() const
{
    if (!m_world) return {};
    const auto ids = m_world->Query(m_required);
    std::vector<EntityHandle> result;
    result.reserve(ids.size());
    // the filter can delete another entity and reuse its id
    for (auto id : ids) result.push_back(m_world->Resolve(id));
    std::erase_if(result, [&](EntityHandle entity) {
        return !Matches(entity) || (m_filter && !m_filter(entity.id));
    });
    if (m_filter)
        std::erase_if(result, [&](EntityHandle entity) { return !Matches(entity); });
    return result;
}

std::vector<EntityId> Query::Execute() const
{
    const auto handles = Handles();
    std::vector<EntityId> result;
    result.reserve(handles.size());
    for (auto entity : handles) result.push_back(entity.id);
    return result;
}

} // namespace SagaEngine::ECS
