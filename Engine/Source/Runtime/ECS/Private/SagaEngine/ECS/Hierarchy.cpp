// SPDX-License-Identifier: MPL-2.0
/// @file Hierarchy.cpp
/// @brief World-owned parent links and local-to-world transform composition.

#include "SagaEngine/ECS/WorldState.h"
#include "SagaEngine/Core/Threading/JobSystem.h"
#include "SagaEngine/ECS/Components/EntityStateComponent.h"
#include "SagaEngine/ECS/Components/TransformComponent.h"

#include <cmath>
#include <limits>
#include <utility>

namespace SagaEngine::ECS {

namespace {

HierarchyState LocalState(const ComponentBlock* block, EntityId id) noexcept
{
    const auto* state = block ? block->Find<EntityStateComponent>(id) : nullptr;
    if (!state) return {true, true};
    return {state->active, state->active && state->visible};
}

} // namespace

HierarchyState WorldState::StateInHierarchy(EntityHandle entity) const noexcept
{
    if (!IsValid(entity)) return {};
    const auto* block = GetBlock(ComponentRegistry::Instance().TryGetId<EntityStateComponent>());
    if (!block) return {true, true};

    // dont write this back to the child it still got its own switch
    auto id = entity.id;
    auto result = LocalState(block, id);
    while (result.active)
    {
        const auto parent = m_parents.find(id);
        if (parent == m_parents.end()) break;
        id = parent->second;
        result = LocalState(block, id).CombineWith(result);
    }
    return result;
}

EntityHandle WorldState::Parent(EntityHandle child) const noexcept
{
    if (!IsValid(child)) return {};
    const auto it = m_parents.find(child.id);
    return it == m_parents.end() ? EntityHandle{} : Resolve(it->second);
}

std::vector<EntityHandle> WorldState::Children(EntityHandle parent) const
{
    std::vector<EntityHandle> result;
    if (!IsValid(parent)) return result;
    if (const auto it = m_children.find(parent.id); it != m_children.end())
    {
        result.reserve(it->second.size());
        for (const auto child : it->second)
            result.push_back(Resolve(child));
    }
    return result;
}

void WorldState::Unlink(EntityId child)
{
    const auto it = m_parents.find(child);
    if (it == m_parents.end()) return;
    auto siblings = m_children.find(it->second);
    siblings->second.erase(child);
    if (siblings->second.empty()) m_children.erase(siblings);
    m_parents.erase(it);
    ++m_hierarchyRevision;
}

bool WorldState::SetParent(EntityHandle child, EntityHandle parent, ReparentMode mode)
{
    if (!IsValid(parent) || !IsValid(child) || child == parent) return false;
    if (m_children.contains(child.id))
        for (auto ancestor = parent; ancestor.IsValid(); ancestor = Parent(ancestor))
            if (ancestor == child) return false;
    return ChangeParent(child, parent.id, mode);
}

bool WorldState::ClearParent(EntityHandle child, ReparentMode mode)
{
    return IsValid(child) && ChangeParent(child, INVALID_ENTITY_ID, mode);
}

bool WorldState::ChangeParent(EntityHandle child, EntityId parent, ReparentMode mode)
{
    const auto previous = Parent(child).id;
    if (previous == parent) return true;

    TransformComponent* local = nullptr;
    Math::Transform adjusted;
    if (mode == ReparentMode::KeepWorld)
    {
        local = GetComponent<TransformComponent>(child);
        if (!local) return false;
        const auto original = *WorldTransform(child);
        auto target = original;
        Math::AffineTransform basis;
        if (parent != INVALID_ENTITY_ID)
        {
            basis = *WorldTransform(Resolve(parent));
            const auto inverse = basis.TryInverse();
            if (!inverse) return false;
            const auto offset = target.position - basis.position;
            target = inverse->CombineWith(target);
            target.position = inverse->TransformVector(offset);
        }
        const auto trs = target.TryToTransform();
        if (!trs) return false;
        // Local TRS can be finite yet lose the child's position when added
        // back to a distant parent. Validate before touching either parent.
        if (parent != INVALID_ENTITY_ID)
        {
            const auto restored = basis.CombineWith(*trs);
            if (!restored.position.IsFinite()) return false;
            for (int i = 0; i < 3; ++i)
            {
                const float expected = original.position[i];
                constexpr float relative = 4.f * std::numeric_limits<float>::epsilon();
                if (std::abs(restored.position[i] - expected) > 1.e-5f + relative * std::abs(expected))
                    return false;
            }
        }
        adjusted = *trs;
    }

    if (parent == INVALID_ENTITY_ID)
        Unlink(child.id);
    else
    {
        auto& children = m_children[parent];
        children.insert(child.id);
        try
        {
            m_parents.insert_or_assign(child.id, parent);
        }
        catch (...)
        {
            children.erase(child.id);
            if (children.empty()) m_children.erase(parent);
            throw;
        }
        if (previous != INVALID_ENTITY_ID)
        {
            auto& old = m_children.at(previous);
            old.erase(child.id);
            if (old.empty()) m_children.erase(previous);
        }
        ++m_hierarchyRevision;
    }
    if (local)
    {
        local->transform = adjusted;
        local->MarkAllDirty();
        MarkModified<TransformComponent>(child);
    }
    return true;
}

std::vector<EntityId> WorldState::SubtreeIds(EntityHandle root, bool includeSelf) const
{
    if (!IsValid(root)) return {};
    std::vector<EntityId> ids;
    const auto appendChildren = [&](EntityId parent) {
        const auto it = m_children.find(parent);
        if (it != m_children.end())
            ids.insert(ids.end(), it->second.begin(), it->second.end());
    };
    if (includeSelf) ids.push_back(root.id);
    else appendChildren(root.id);
    for (std::size_t i = 0; i < ids.size(); ++i) appendChildren(ids[i]);
    return ids;
}

bool WorldState::DestroySubtree(EntityHandle root)
{
    const auto ids = SubtreeIds(root, true);
    if (ids.empty()) return false;
    for (auto it = ids.rbegin(); it != ids.rend(); ++it)
        DestroyEntity(*it);
    return true;
}

Math::Transform WorldState::LocalOrIdentity(EntityId id) const
{
    const auto* component = GetComponent<TransformComponent>(id);
    return component ? component->transform : Math::Transform::Identity();
}

std::optional<Math::AffineTransform> WorldState::WorldTransform(EntityHandle entity) const
{
    if (!IsValid(entity)) return std::nullopt;
    if (!m_parents.contains(entity.id)) return LocalOrIdentity(entity.id);
    std::vector<EntityId> path;
    for (auto node = entity; node.IsValid(); node = Parent(node))
        path.push_back(node.id);

    Math::AffineTransform value = LocalOrIdentity(path.back());
    for (auto it = path.rbegin() + 1; it != path.rend(); ++it)
        value = value.CombineWith(LocalOrIdentity(*it));
    return value;
}

std::unordered_map<EntityId, Math::AffineTransform> WorldState::WorldTransforms() const
{
    // scripts can edit the local transform directly so dont keep this across frames
    std::unordered_map<EntityId, Math::AffineTransform> result;
    result.reserve(m_alive.size());
    std::vector<EntityId> pending;
    for (const auto id : m_alive)
    {
        if (m_parents.contains(id)) continue;
        result.emplace(id, LocalOrIdentity(id));
        if (m_children.contains(id)) pending.push_back(id);
    }
    while (!pending.empty())
    {
        const auto id = pending.back();
        pending.pop_back();
        const auto& parent = result.at(id);
        for (const auto child : m_children.at(id))
        {
            result.emplace(child, parent.CombineWith(LocalOrIdentity(child)));
            if (m_children.contains(child)) pending.push_back(child);
        }
    }
    return result;
}

std::vector<Math::AffineTransform> WorldState::WorldTransforms(
    std::span<const EntityHandle> order, Core::JobSystem* jobs) const
{
    const auto* block = GetBlock(ComponentRegistry::Instance().TryGetId<TransformComponent>());
    if (!block) return std::vector<Math::AffineTransform>(order.size());
    const auto local = [block](EntityId id) noexcept {
        const auto* value = block->Find<TransformComponent>(id);
        return value ? value->transform : Math::Transform::Identity();
    };
    return ProjectHierarchy<Math::AffineTransform>(order, jobs, local);
}

std::vector<HierarchyState> WorldState::StatesInHierarchy(std::span<const EntityHandle> order) const
{
    const auto* block = GetBlock(ComponentRegistry::Instance().TryGetId<EntityStateComponent>());
    return ProjectHierarchy<HierarchyState>(order, nullptr,
        [block](EntityId id) noexcept { return LocalState(block, id); });
}

template<typename Value, typename Local>
std::vector<Value> WorldState::ProjectHierarchy(std::span<const EntityHandle> order,
                                                 Core::JobSystem* jobs, Local local) const
{
    std::vector<Value> result(order.size());
    if (order.empty()) return result;

    // only parents need a shared result and they can be outside the requested list
    std::unordered_map<EntityId, Value> bases;
    bases.reserve(m_children.size());
    std::vector<EntityId> path;
    for (const auto& [parent, children] : m_children)
    {
        auto id = parent;
        while (!bases.contains(id))
        {
            const auto up = m_parents.find(id);
            if (up == m_parents.end())
            {
                bases.emplace(id, local(id));
                break;
            }
            path.push_back(id);
            id = up->second;
        }
        while (!path.empty())
        {
            const auto child = path.back();
            path.pop_back();
            bases.emplace(child, bases.at(id).CombineWith(local(child)));
            id = child;
        }
    }

    // no world writes while the two halves are reading the same frame
    const auto& ready = std::as_const(bases);
    const auto project = [&](std::size_t begin, std::size_t end) noexcept {
        for (auto i = begin; i < end; ++i)
        {
            const auto entity = order[i];
            if (!IsValid(entity)) continue;
            if (ready.empty())
                result[i] = local(entity.id);
            else if (const auto own = ready.find(entity.id); own != ready.end())
                result[i] = own->second;
            else if (const auto up = m_parents.find(entity.id); up != m_parents.end())
                result[i] = ready.find(up->second)->second.CombineWith(local(entity.id));
            else
                result[i] = local(entity.id);
        }
    };
    if (jobs && order.size() >= kParallelTransformThreshold)
    {
        const auto mid = order.size() / 2;
        auto worker = jobs->Schedule([&] { project(0, mid); });
        project(mid, order.size());
        worker.Wait();
    }
    else project(0, order.size());
    return result;
}

} // namespace SagaEngine::ECS
