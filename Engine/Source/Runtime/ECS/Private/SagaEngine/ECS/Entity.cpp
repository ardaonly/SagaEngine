// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/ECS/Entity.h"
#include "SagaEngine/Core/Log/Log.h"

namespace SagaEngine::ECS
{

Entity::Entity() = default;

Entity::Entity(EntityHandle handle)
    : m_Handle(handle)
{
}

void Entity::Invalidate()
{
    m_Handle = {};
}

} // namespace SagaEngine::ECS
