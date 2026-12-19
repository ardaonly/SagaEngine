// SPDX-License-Identifier: MPL-2.0
/// @file ComponentRegistry.cpp
/// @brief Non-template method implementations for ComponentRegistry.

#include "SagaEngine/ECS/ComponentRegistry.h"

#include <utility>

namespace SagaEngine::ECS {

// ─── Singleton ────────────────────────────────────────────────────────────────

ComponentRegistry& ComponentRegistry::Instance() noexcept
{
    static ComponentRegistry s_instance;
    return s_instance;
}

// ─── Lookup ───────────────────────────────────────────────────────────────────

ComponentTypeId detail::RegisteredComponentId(std::type_index type)
{
    return ComponentRegistry::Instance().GetId(type);
}

void ComponentRegistry::RegisterType(ComponentTypeId id, ComponentMetadata metadata)
{
    if (id == INVALID_COMPONENT_TYPE)
        throw std::logic_error("ComponentRegistry: reserved ID");

    std::lock_guard lock(m_mutex);
    if (m_components.contains(id))
        throw std::logic_error("ComponentRegistry: ID collision");
    const auto [type, inserted] = m_typeToId.emplace(metadata.type, id);
    if (!inserted)
        throw std::logic_error("ComponentRegistry: type already registered");
    try
    {
        m_components.emplace(id, std::move(metadata));
    }
    catch (...)
    {
        m_typeToId.erase(type);
        throw;
    }
    // Runs before main() for the built-in components, so anything printed here
    // would end up in front of the output of commands such as `Saga --version`.
    LOG_DEBUG("ComponentRegistry", "Registered '%s' id=%u", m_components.at(id).name.c_str(), id);
}

ComponentTypeId ComponentRegistry::TryGetId(std::type_index type) const noexcept
{
    std::lock_guard lock(m_mutex);
    const auto it = m_typeToId.find(type);
    return it == m_typeToId.end() ? INVALID_COMPONENT_TYPE : it->second;
}

ComponentTypeId ComponentRegistry::GetId(std::type_index type) const
{
    const auto id = TryGetId(type);
    if (id == INVALID_COMPONENT_TYPE)
    {
        LOG_ERROR("ComponentRegistry", "Unregistered component type: %s.", type.name());
        throw std::logic_error("ComponentRegistry: type not registered");
    }
    return id;
}

const ComponentMetadata* ComponentRegistry::Find(ComponentTypeId id) const noexcept
{
    std::lock_guard lock(m_mutex);
    const auto it = m_components.find(id);
    return it == m_components.end() ? nullptr : &it->second;
}

std::size_t ComponentRegistry::GetSize(ComponentTypeId id) const noexcept
{
    const auto* metadata = Find(id);
    return metadata ? metadata->size : 0;
}

std::string_view ComponentRegistry::GetName(ComponentTypeId id) const noexcept
{
    const auto* metadata = Find(id);
    return metadata ? std::string_view(metadata->name) : std::string_view("<unknown>");
}

bool ComponentRegistry::IsIdTaken(ComponentTypeId id) const noexcept
{
    return Find(id) != nullptr;
}

void ComponentRegistry::Reset() noexcept
{
    std::lock_guard lock(m_mutex);
    m_typeToId.clear();
    m_components.clear();
}

} // namespace SagaEngine::ECS
