// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEditor/SceneEditing/SceneDocument.h"
#include "SagaEditor/SceneEditing/SceneSelectionIdentity.h"

#include <span>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace SagaEditor
{
/// Borrowed until the next scene mutation. The first root owns the primary pick.
struct SceneLayoutSelection
{
    std::vector<const SceneEntityReadModel*> roots;
    std::unordered_map<std::string_view, std::size_t> rootByEntity;
};

[[nodiscard]] inline SceneLayoutSelection ResolveSceneLayoutSelection(
    const SceneDocument& scene, std::span<const SelectableId> selection)
{
    if (selection.size() < 2) return {};
    using Entity = const SceneEntityReadModel*;
    std::unordered_map<SelectableId, Entity> selected;
    for (const auto id : selection)
        if (id == kInvalidSelectableId || !selected.emplace(id, nullptr).second) return {};

    std::unordered_map<std::string_view, Entity> entities;
    entities.reserve(scene.Entities().size());
    std::unordered_set<Entity> picked;
    for (const auto& entity : scene.Entities())
    {
        if (!entities.emplace(entity.entityId, &entity).second) return {};
        const auto match = selected.find(SceneSelectionId(scene.SceneId(), entity.entityId));
        if (match == selected.end()) continue;
        if (match->second) return {};
        match->second = &entity;
        picked.insert(&entity);
    }
    if (picked.size() != selection.size()) return {};

    // Resolve each ancestor path once. A selected ancestor owns its entire subtree.
    std::unordered_map<Entity, Entity> owners;
    owners.reserve(entities.size());
    std::vector<Entity> path;
    for (const auto& entry : scene.Entities())
    {
        Entity node = &entry;
        Entity owner = nullptr;
        path.clear();
        while (node)
        {
            const auto known = owners.find(node);
            if (known != owners.end()) { owner = known->second; break; }
            if (path.size() >= entities.size()) return {};
            path.push_back(node);
            if (!node->parentEntityId) break;
            const auto parent = entities.find(*node->parentEntityId);
            if (parent == entities.end()) return {};
            node = parent->second;
        }
        for (auto it = path.rbegin(); it != path.rend(); ++it)
        {
            if (!owner && picked.contains(*it)) owner = *it;
            owners.emplace(*it, owner);
        }
    }

    SceneLayoutSelection result;
    for (const auto id : selection)
    {
        const auto* root = owners.at(selected.at(id));
        if (!root || !root->transform) return {};
        if (result.rootByEntity.emplace(root->entityId, result.roots.size()).second)
            result.roots.push_back(root);
    }
    for (const auto& [entity, root] : owners)
        if (root) result.rootByEntity.emplace(entity->entityId, result.rootByEntity.at(root->entityId));
    return result;
}
} // namespace SagaEditor
