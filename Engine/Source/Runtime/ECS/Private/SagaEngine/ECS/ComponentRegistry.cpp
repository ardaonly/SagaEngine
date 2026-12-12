// SPDX-License-Identifier: MPL-2.0
/// @file ComponentRegistry.cpp
/// @brief Non-template method implementations for ComponentRegistry.

#include "SagaEngine/ECS/ComponentRegistry.h"

namespace SagaEngine::ECS {

// ─── Singleton ────────────────────────────────────────────────────────────────

ComponentRegistry& ComponentRegistry::Instance() noexcept
{
    static ComponentRegistry s_instance;
    return s_instance;
}

// ─── Lookup ───────────────────────────────────────────────────────────────────

ComponentTypeId ComponentRegistry::GetId(std::type_index type) const
{
    std::lock_guard lock(m_mutex);

    const auto it = m_typeToId.find(type);
    if (it == m_typeToId.end())
    {
        LOG_ERROR("ComponentRegistry",
            "Unregistered type_index: %s.", type.name());
        throw std::logic_error("ComponentRegistry: type not registered");
    }
    return it->second;
}

std::size_t ComponentRegistry::GetSize(ComponentTypeId id) const noexcept
{
    std::lock_guard lock(m_mutex);
    const auto it = m_idToSize.find(id);
    return it == m_idToSize.end() ? 0 : it->second;
}

std::string_view ComponentRegistry::GetName(ComponentTypeId id) const noexcept
{
    std::lock_guard lock(m_mutex);

    const auto it = m_idToName.find(id);
    if (it == m_idToName.end())
        return "<unknown>";

    return std::string_view(it->second);
}

// ─── Predicates ───────────────────────────────────────────────────────────────

bool ComponentRegistry::IsIdTaken(ComponentTypeId id) const noexcept
{
    std::lock_guard lock(m_mutex);
    return m_idToSize.contains(id);
}

// ─── Maintenance ──────────────────────────────────────────────────────────────

void ComponentRegistry::Reset() noexcept
{
    std::lock_guard lock(m_mutex);
    m_typeToId.clear();
    m_idToSize.clear();
    m_idToName.clear();
}

} // namespace SagaEngine::ECS
