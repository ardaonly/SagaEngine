// SPDX-License-Identifier: MPL-2.0
#include "SagaEditor/SceneEditing/PropPlacement.h"
#include "SagaEditor/SceneEditing/SceneDocumentTransaction.h"

#include <nlohmann/json.hpp>

#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace SagaEditor
{
namespace
{
using Json = nlohmann::json;

bool PropComponent(std::string_view type)
{
    return type == "Transform" || type == "MeshRenderer" ||
           type == "PointLight" || type == "SpotLight" || type == "Collider";
}
}

PropPlacement::PropPlacement(const SceneDocument& scene, std::string_view sourceId)
    : PropPlacement(scene, std::span(&sourceId, 1)) {}

PropPlacement::PropPlacement(const SceneDocument& scene, std::span<const std::string_view> sources)
    : snapshot_(scene.Snapshot()), flat_(scene.Dimension() == SceneDimension::TwoD)
{
    std::unordered_map<std::string, std::vector<const SceneEntityReadModel*>> children;
    for (const auto& entity : scene.Entities())
        if (entity.parentEntityId) children[*entity.parentEntityId].push_back(&entity);

    if (sources.empty() || sources.size() > 32)
    {
        error_ = "Select between 1 and 32 props.";
        return;
    }
    std::unordered_set<std::string_view> unique;
    for (const auto sourceId : sources)
    {
        const auto* root = scene.FindEntity(sourceId);
        if (!root || !root->transform)
        {
            error_ = "Select a scene object with a Transform.";
            return;
        }

        if (!unique.insert(sourceId).second ||
            (!palette_.empty() && Source().parentEntityId != root->parentEntityId))
        {
            error_ = "Select distinct props under the same parent.";
            return;
        }
        auto& parts = palette_.emplace_back();
        // Parents precede children even when the scene file stores them out of order.
        parts.push_back({*root, 0});
        for (std::size_t i = 0; i < parts.size(); ++i)
        {
            const auto& object = parts[i].object;
            for (const auto& component : object.components)
                if (!PropComponent(component.type))
                {
                    error_ = "Cannot repeat " + object.name + " with " + component.type +
                        ". Select a prop made of meshes, lights or colliders.";
                    return;
                }
            const auto it = children.find(object.entityId);
            if (it == children.end()) continue;
            if (it->second.size() > MaxEntities - parts.size())
            {
                error_ = "This hierarchy is too large to repeat.";
                return;
            }
            for (const auto* child : it->second) parts.push_back({*child, i});
        }
    }
}

std::optional<std::string> PropPlacement::CommitCopies(SceneDocument& scene,
    UndoRedoStack& journal, const std::vector<SceneTransformReadModel>& copies,
    std::string_view suffix, std::string& error, std::span<const std::size_t> choices) const
{
    error.clear();
    if (!Error().empty()) { error = Error(); return {}; }
    if (copies.empty() || copies.size() > MaxEntities || (!choices.empty() && choices.size() != copies.size()))
    {
        error = "Invalid number of objects to place.";
        return {};
    }
    const auto choice = [&](std::size_t i) { return choices.empty() ? 0u : choices[i]; };
    std::size_t remaining = MaxEntities;
    for (std::size_t i = 0; i < copies.size(); ++i)
    {
        const auto index = choice(i);
        if (index >= palette_.size() || PartCount(index) > remaining)
        {
            error = "Invalid palette entry or too many objects.";
            return {};
        }
        remaining -= PartCount(index);
    }
    const auto& current = scene.Snapshot();
    if (current.canonicalSourcePath != snapshot_.canonicalSourcePath ||
        current.documentId != snapshot_.documentId ||
        current.inMemoryRevision != snapshot_.inMemoryRevision ||
        current.baseDiskHash != snapshot_.baseDiskHash)
    {
        error = "The scene changed. Reopen the placement tool.";
        return {};
    }
    const auto& source = Source();
    const Json anchor = {{"type", "Transform"}, {"position", source.transform->position},
                         {"rotation", {0, 0, 0, 1}}, {"scale", {1, 1, 1}}};
    auto tree = Json::array();
    tree.push_back({{"name", source.name + std::string(suffix)}, {"components", Json::array({anchor})}});
    std::vector<std::vector<Json>> templates(palette_.size());
    for (std::size_t index = 0; index < palette_.size(); ++index)
    {
        for (const auto& part : palette_[index])
        {
            auto components = Json::array();
            for (const auto& component : part.object.components)
            {
                auto value = Json::parse(component.canonicalProperties, nullptr, false);
                if (!value.is_object()) { error = "Invalid source component."; return {}; }
                components.push_back(std::move(value));
            }
            templates[index].push_back(std::move(components));
        }
    }
    for (std::size_t i = 0; i < copies.size(); ++i)
    {
        const auto index = choice(i);
        const auto& parts = palette_[index];
        const auto first = tree.size();
        const auto& pose = copies[i];
        for (std::size_t j = 0; j < parts.size(); ++j)
        {
            auto components = templates[index][j];
            if (j == 0)
                for (auto& component : components)
                    if (component.at("type") == "Transform")
                    {
                        component["position"] = pose.position;
                        component["rotation"] = pose.rotation;
                        component["scale"] = pose.scale;
                    }
            const auto name = parts[j].object.name + " " + std::to_string(i + 1);
            tree.push_back({{"name", name}, {"parent", j == 0 ? 0 : first + parts[j].parentIndex},
                            {"components", std::move(components)}});
        }
    }
    SceneDocumentTransaction edit(scene, journal);
    auto group = edit.CreateEntityTree(source.parentEntityId, tree.dump());
    if (!group) error = "The scene rejected the group. No objects were placed.";
    return group;
}
}
