// SPDX-License-Identifier: MPL-2.0
/// @file Query.cpp
/// @brief Deterministic component selection and change filters.

#include "SagaEngine/ECS/Query.h"
#include "SagaEngine/Core/Profiling/ProfilerMacros.h"

#include <algorithm>
#include <array>
#include <span>

namespace SagaEngine::ECS
{

std::vector<EntityHandle> WorldState::QueryRegistered(std::initializer_list<ComponentTypeId> types) const
{
    ECS::Query query(this);
    for (auto type : types) query.WithComponent(type);
    return query.Handles();
}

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

template<typename Row>
QueryStats Query::Scan(std::vector<Row>& result) const
{
    SAGA_PROFILE_BLOCK("ECS.Query.Scan");
    result.clear();
    if (!m_world) return {};

    struct Term
    {
        const ComponentBlock* block;
        bool exclude;
        bool changed;
        uint64_t revision;
    };
    // resolve types once per scan as a world update can replace every block
    std::array<Term, 8> local;
    std::vector<Term> overflow;
    const auto count = m_required.size() + m_excluded.size();
    if (count > local.size()) overflow.resize(count);
    auto* terms = overflow.empty() ? local.data() : overflow.data();
    std::size_t used = 0;
    const ComponentBlock* driver = nullptr;
    const auto cursor = m_world->Changes();
    for (auto type : m_required)
    {
        const auto* block = m_world->GetBlock(type);
        if (!block || block->entities.empty() || !block->Matches(ComponentRegistry::Instance().Find(type)))
            return {};
        auto& term = terms[used++];
        term = {block, false, false, 0};
        for (const auto& [changed, since] : m_changes)
        {
            if (changed != type) continue;
            if (since.world != cursor.world || since.revision >= cursor.revision) return {};
            term.changed = true;
            term.revision = std::max(term.revision, since.revision);
        }
        if (!driver || block->entities.size() < driver->entities.size()) driver = block;
    }
    for (auto type : m_excluded)
    {
        const auto* block = m_world->GetBlock(type);
        if (block && block->Matches(ComponentRegistry::Instance().Find(type)))
            terms[used++] = {block, true, false, 0};
    }

    const auto candidates = driver ? driver->entities.size() : m_world->EntityCount();
    if (m_changes.empty()) result.reserve(candidates);
    const auto consider = [&](EntityId id, std::size_t slot) {
        for (const auto& term : std::span(terms, used))
        {
            if (term.block == driver)
            {
                if (term.exclude || (term.changed && driver->revisions[slot] <= term.revision)) return;
                continue;
            }
            const auto it = term.block->entityToSlot.find(id);
            const bool present = it != term.block->entityToSlot.end();
            if (present == term.exclude) return;
            if (term.changed && term.block->revisions[it->second] <= term.revision) return;
        }
        if constexpr (std::is_same_v<Row, EntityId>) result.push_back(id);
        else result.push_back(m_world->Resolve(id));
    };
    if (driver)
    {
        for (std::size_t slot = 0; slot < candidates; ++slot) consider(driver->entities[slot], slot);
    }
    else
    {
        for (auto id : m_world->GetAliveEntities()) consider(id, 0);
    }
    const auto less = [](const Row& a, const Row& b) {
        if constexpr (std::is_same_v<Row, EntityId>) return a < b;
        else return a.id < b.id;
    };
    if (!std::is_sorted(result.begin(), result.end(), less))
        std::sort(result.begin(), result.end(), less);
    return {candidates, result.size()};
}

QueryStats Query::Collect(std::vector<EntityHandle>& result) const
{
    if (!m_filter || !m_world) return Scan(result);
    SAGA_PROFILE_BLOCK("ECS.Query.Filter");
    // filters can change a later row so snapshot only the required ids first
    const auto ids = m_world->Query(m_required);
    result.clear();
    result.reserve(ids.size());
    for (auto id : ids) result.push_back(m_world->Resolve(id));
    std::erase_if(result, [&](EntityHandle entity) {
        return !Matches(entity) || !m_filter(entity.id);
    });
    std::erase_if(result, [&](EntityHandle entity) { return !Matches(entity); });
    return {ids.size(), result.size()};
}

std::vector<EntityHandle> Query::Handles() const
{
    std::vector<EntityHandle> result;
    Collect(result);
    return result;
}

std::vector<EntityId> Query::Execute() const
{
    std::vector<EntityId> result;
    if (!m_filter) Scan(result);
    else
    {
        const auto handles = Handles();
        result.reserve(handles.size());
        for (auto entity : handles) result.push_back(entity.id);
    }
    return result;
}

} // namespace SagaEngine::ECS
