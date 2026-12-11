// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/ECS/Query.h"
#include "SagaEngine/Simulation/WorldState.h"
#include "SagaEngine/Core/Log/Log.h"

#include <algorithm>

namespace SagaEngine::ECS
{

Query::Query(Simulation::WorldState* world)
    : m_World(world)
{
}

Query& Query::WithComponent(ComponentTypeId type)
{
    m_RequiredComponents.push_back(type);
    return *this;
}

Query& Query::WithFilter(FilterFunc filter)
{
    m_Filter = std::move(filter);
    return *this;
}

std::vector<EntityId> Query::Execute()
{
    if (!m_World)
    {
        LOG_ERROR("ECS::Query", "WorldState is null");
        return {};
    }

    auto entities = m_World->Query(m_RequiredComponents);

    if (m_Filter)
    {
        std::erase_if(entities, [this](EntityId id) { return !m_Filter(id); });
    }
    return entities;
}

} // namespace SagaEngine::ECS
