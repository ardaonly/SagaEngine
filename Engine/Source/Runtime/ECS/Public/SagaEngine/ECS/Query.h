// SPDX-License-Identifier: MPL-2.0
/// @file Query.h
/// @brief Typed component queries over a live world.

#pragma once

#include "SagaEngine/ECS/WorldState.h"

#include <functional>
#include <type_traits>
#include <vector>

namespace SagaEngine::ECS
{

struct QueryStats
{
    std::size_t candidates{};
    std::size_t matched{};
};

class Query
{
public:
    using FilterFunc = std::function<bool(EntityId)>;

    explicit Query(const WorldState* world);
    Query& WithComponent(ComponentTypeId type);
    Query& WithoutComponent(ComponentTypeId type);
    Query& WithFilter(FilterFunc filter);

    template<typename T>
    Query& WithComponent()
    {
        return WithComponent(GetComponentTypeId<T>());
    }

    template<typename T>
    Query& WithoutComponent()
    {
        return WithoutComponent(GetComponentTypeId<T>());
    }

    template<typename Tag>
    Query& WithTag()
    {
        static_assert(std::is_empty_v<Tag>);
        return WithComponent<Tag>();
    }

    template<typename Tag>
    Query& WithoutTag()
    {
        static_assert(std::is_empty_v<Tag>);
        return WithoutComponent<Tag>();
    }

    /// Requires a live component added or written since this world's cursor.
    template<typename T>
    Query& ChangedSince(ChangeCursor since)
    {
        const auto type = GetComponentTypeId<T>();
        m_changes.emplace_back(type, since);
        return WithComponent(type);
    }

    [[nodiscard]] std::vector<EntityId> Execute() const;
    [[nodiscard]] std::vector<EntityHandle> Handles() const;

    /// Reuse the caller's capacity across frames. No block pointers survive this call.
    QueryStats Collect(std::vector<EntityHandle>& result) const;

    /// Snapshot membership first. Copy the current row so callbacks can edit the world.
    template<typename... Ts, typename Visit>
    void Each(Visit&& visit) const
    {
        auto query = *this;
        (query.WithComponent<Ts>(), ...);
        for (const auto entity : query.Handles())
        {
            if (!query.Matches(entity) || !(m_world->HasComponent<Ts>(entity) && ...)) continue;
            std::invoke(visit, entity, Ts(*m_world->GetComponent<Ts>(entity))...);
        }
    }

private:
    template<typename Row>
    QueryStats Scan(std::vector<Row>& result) const;
    [[nodiscard]] bool Matches(EntityHandle entity) const;

    const WorldState* m_world;
    std::vector<ComponentTypeId> m_required;
    std::vector<ComponentTypeId> m_excluded;
    std::vector<std::pair<ComponentTypeId, ChangeCursor>> m_changes;
    FilterFunc m_filter;
};

} // namespace SagaEngine::ECS
