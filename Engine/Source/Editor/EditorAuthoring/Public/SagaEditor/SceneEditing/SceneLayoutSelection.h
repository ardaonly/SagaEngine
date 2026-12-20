// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEditor/SceneEditing/SceneDocument.h"
#include "SagaEditor/SceneEditing/SceneSelectionIdentity.h"

#include <span>
#include <unordered_map>
#include <vector>

namespace SagaEditor
{
/// Borrowed until the next scene mutation. The first root owns the primary pick.
struct SceneLayoutSelection
{
    std::vector<const SceneEntityReadModel*> roots;
    std::unordered_map<std::string_view, std::size_t> rootByEntity;
    const SceneEntityReadModel* primary = nullptr;
};

[[nodiscard]] inline SceneLayoutSelection ResolveSceneLayoutSelection(
    const SceneDocument& scene, std::span<const SelectableId> selection)
{
    if (selection.empty()) return {};
    using Entity = const SceneEntityReadModel*;
    std::unordered_map<SelectableId, Entity> selected;
    selected.reserve(selection.size());
    for (const auto id : selection)
        if (id == kInvalidSelectableId || !selected.emplace(id, nullptr).second) return {};

    // FindEntity returns a pointer into the document's contiguous read model.
    // Use one temporary slot per entity instead of two additional maps of the scene.
    struct Slot
    {
        Entity owner = nullptr;
        bool picked = false;
        bool resolved = false;
    };
    const auto& entities = scene.Entities();
    std::vector<Slot> slotsByEntity(entities.size());
    const auto slotFor = [&](Entity entity) -> Slot&
    {
        return slotsByEntity[static_cast<std::size_t>(entity - entities.data())];
    };
    std::size_t matches = 0;
    for (const auto& entity : entities)
    {
        if (scene.FindEntity(entity.entityId) != &entity) return {};
        const auto match = selected.find(SceneSelectionId(scene.SceneId(), entity.entityId));
        if (match == selected.end()) continue;
        if (match->second) return {};
        match->second = &entity;
        slotFor(&entity).picked = true;
        ++matches;
    }
    if (matches != selection.size()) return {};

    std::vector<Entity> path;
    for (const auto& entry : entities)
    {
        Entity node = &entry;
        Entity owner = nullptr;
        path.clear();
        while (node)
        {
            const auto& slot = slotFor(node);
            if (slot.resolved) { owner = slot.owner; break; }
            if (path.size() >= entities.size()) return {};
            path.push_back(node);
            if (!node->parentEntityId) break;
            node = scene.FindEntity(*node->parentEntityId);
            if (!node) return {};
        }
        for (auto it = path.rbegin(); it != path.rend(); ++it)
        {
            auto& slot = slotFor(*it);
            if (!owner && slot.picked) owner = *it;
            slot.owner = owner;
            slot.resolved = true;
        }
    }

    SceneLayoutSelection result;
    result.primary = selected.at(selection.front());
    result.roots.reserve(selection.size());
    result.rootByEntity.reserve(selection.size());
    for (const auto id : selection)
    {
        const auto* root = slotFor(selected.at(id)).owner;
        if (!root || !root->transform) return {};
        if (result.rootByEntity.emplace(root->entityId, result.roots.size()).second)
            result.roots.push_back(root);
    }
    for (const auto& entity : entities)
        if (const auto* root = slotFor(&entity).owner)
            result.rootByEntity.emplace(entity.entityId, result.rootByEntity.at(root->entityId));
    return result;
}
} // namespace SagaEditor
