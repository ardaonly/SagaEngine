// SPDX-License-Identifier: MPL-2.0
/// @file Query.cpp
/// @brief Deterministic component selection and change filters.

#include "SagaEngine/ECS/Query.h"
#include "SagaEngine/Core/Profiling/ProfilerMacros.h"

#include <algorithm>
#include <array>
#include <span>
#include <utility>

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

Query& Query::InChildren(EntityHandle root, bool includeSelf)
{
    m_root = root;
    m_includeSelf = includeSelf;
    m_parents = false;
    return *this;
}

Query& Query::InParents(EntityHandle origin, bool includeSelf)
{
    m_root = origin;
    m_includeSelf = includeSelf;
    m_parents = true;
    return *this;
}

std::vector<EntityId> Query::HierarchyIds() const
{
    if (!m_parents) return m_world->SubtreeIds(*m_root, m_includeSelf);
    if (!m_world->IsValid(*m_root)) return {};

    std::vector<EntityId> ids;
    auto current = m_includeSelf ? *m_root : m_world->Parent(*m_root);
    for (; current.IsValid(); current = m_world->Parent(current)) ids.push_back(current.id);
    return ids;
}

Query& Query::WithFilter(FilterFunc filter)
{
    m_filter = std::move(filter);
    return *this;
}

bool Query::Matches(EntityHandle entity) const
{
    if (!m_world->IsValid(entity)) return false;
    if (m_root)
    {
        // previous callback can move this one outside the branch
        const auto target = m_parents ? entity : *m_root;
        auto current = m_parents ? *m_root : entity;
        if (!m_includeSelf) current = m_world->Parent(current);
        while (current.IsValid() && current != target) current = m_world->Parent(current);
        if (!current.IsValid()) return false;
    }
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
QueryStats Query::Scan(std::vector<Row>& result, QueryCache* cache) const
{
    SAGA_PROFILE_BLOCK("ECS.Query.Scan");
    const auto previousWorld = cache ? std::exchange(cache->world_, 0) : 0;
    const auto empty = [&] {
        result.clear();
        return QueryStats{};
    };
    if (!m_world || (m_root && !m_world->IsValid(*m_root))) return empty();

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
    const ComponentBlock* changedBlock = nullptr;
    uint64_t sinceRevision = 0;
    for (auto type : m_required)
    {
        const auto* block = m_world->GetBlock(type);
        if (!block || block->entities.empty() || !block->Matches(ComponentRegistry::Instance().Find(type)))
            return empty();
        auto& term = terms[used++];
        term = {block, false, false, 0};
        for (const auto& [changed, since] : m_changes)
        {
            if (changed != type) continue;
            if (since.world != cursor.world || since.revision >= cursor.revision) return empty();
            term.changed = true;
            term.revision = std::max(term.revision, since.revision);
            if (!changedBlock || since.revision > sinceRevision)
            {
                changedBlock = block;
                sinceRevision = since.revision;
            }
        }
        if (!driver || block->entities.size() < driver->entities.size()) driver = block;
    }
    for (auto type : m_excluded)
    {
        const auto* block = m_world->GetBlock(type);
        if (block && block->Matches(ComponentRegistry::Instance().Find(type)))
            terms[used++] = {block, true, false, 0};
    }

    if (cache)
    {
        const auto stamp = [](const Term& term) {
            return QueryCache::Stamp{term.block->typeId, term.block->membershipRevision, term.exclude};
        };
        const auto resolved = std::span(terms, used);
        // moving a child doesn't change component membership
        const bool sameScope = cache->root_ == m_root && (!m_root ||
            (cache->parents_ == m_parents && cache->includeSelf_ == m_includeSelf &&
             cache->hierarchyRevision_ == m_world->m_hierarchyRevision));
        if (previousWorld == cursor.world && sameScope && cache->terms_.size() == used &&
            std::equal(resolved.begin(), resolved.end(), cache->terms_.begin(),
                       [&](const Term& term, auto key) { return stamp(term) == key; }))
        {
            cache->world_ = cursor.world;
            return {0, result.size(), true};
        }
        cache->root_ = m_root;
        cache->includeSelf_ = m_includeSelf;
        cache->parents_ = m_parents;
        cache->hierarchyRevision_ = m_world->m_hierarchyRevision;
        cache->terms_.clear();
        for (const auto& term : resolved) cache->terms_.push_back(stamp(term));
    }

    result.clear();
    auto candidates = driver ? driver->entities.size() : m_world->EntityCount();
    const auto& recent = m_world->m_recentWrites;
    const auto distance = cursor.revision - sinceRevision;
    const bool sparse = !m_root && changedBlock && distance <= recent.size() && distance <= candidates / 4;
    if (sparse)
    {
        driver = changedBlock;
        candidates = static_cast<std::size_t>(distance);
    }
    if (!m_root && m_changes.empty()) result.reserve(candidates);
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
    if (m_root)
    {
        const auto ids = HierarchyIds();
        candidates = ids.size();
        driver = nullptr;
        for (auto id : ids) consider(id, 0);
    }
    else if (sparse)
    {
        // only the last write to this live slot counts so no duplicates after recycling
        for (std::size_t i = 0; i < candidates; ++i)
        {
            const auto revision = sinceRevision + i + 1;
            const auto id = recent[revision % recent.size()];
            if (id == INVALID_ENTITY_ID) continue;
            const auto it = driver->entityToSlot.find(id);
            if (it != driver->entityToSlot.end() && driver->revisions[it->second] == revision)
                consider(id, it->second);
        }
    }
    else if (driver)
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
    if (!m_parents && !std::is_sorted(result.begin(), result.end(), less))
        std::sort(result.begin(), result.end(), less);
    if (cache) cache->world_ = cursor.world;
    return {candidates, result.size()};
}

QueryStats Query::Collect(QueryCache& cache) const
{
    if (m_filter || !m_changes.empty() || (!m_root && m_required.empty()))
    {
        cache.world_ = 0;
        return Collect(cache.rows_);
    }
    return Scan(cache.rows_, &cache);
}

QueryStats Query::Collect(std::vector<EntityHandle>& result) const
{
    if (!m_filter || !m_world) return Scan(result);
    SAGA_PROFILE_BLOCK("ECS.Query.Filter");
    // filters can change a later row so snapshot only the required ids first
    auto ids = m_root ? HierarchyIds() : m_world->Query(m_required);
    if (m_root && !m_parents) std::sort(ids.begin(), ids.end());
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
