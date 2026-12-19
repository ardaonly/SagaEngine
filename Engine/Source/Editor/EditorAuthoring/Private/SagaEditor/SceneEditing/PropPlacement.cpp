// SPDX-License-Identifier: MPL-2.0
#include "SagaEditor/SceneEditing/PropPlacement.h"
#include "SagaEditor/SceneEditing/SceneDocumentTransaction.h"

#include <nlohmann/json.hpp>

#include <unordered_map>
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
    : snapshot_(scene.Snapshot())
{
    const auto* root = scene.FindEntity(sourceId);
    if (!root || !root->transform)
    {
        error_ = "Select a scene object with a Transform.";
        return;
    }

    std::unordered_map<std::string, std::vector<const SceneEntityReadModel*>> children;
    for (const auto& entity : scene.Entities())
        if (entity.parentEntityId) children[*entity.parentEntityId].push_back(&entity);

    // Parents precede children even when the scene file stores them out of order.
    parts_.push_back({*root, 0});
    for (std::size_t i = 0; i < parts_.size(); ++i)
    {
        const auto& object = parts_[i].object;
        for (const auto& component : object.components)
            if (!PropComponent(component.type))
            {
                error_ = "Cannot repeat " + object.name + " with " + component.type +
                    ". Select a prop made of meshes, lights or colliders.";
                return;
            }
        const auto it = children.find(object.entityId);
        if (it == children.end()) continue;
        if (it->second.size() > MaxEntities - parts_.size())
        {
            error_ = "This hierarchy is too large to repeat.";
            return;
        }
        for (const auto* child : it->second) parts_.push_back({*child, i});
    }
}

std::optional<std::string> PropPlacement::CommitCopies(SceneDocument& scene,
    UndoRedoStack& journal, const std::vector<SceneTransformReadModel>& copies,
    std::string_view suffix, std::string& error) const
{
    if (!Error().empty()) { error = Error(); return {}; }
    if (copies.empty() || copies.size() > MaxEntities / ObjectsPerCopy())
    {
        error = "Invalid number of objects to place.";
        return {};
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
    std::vector<Json> templates;
    for (const auto& part : parts_)
    {
        auto components = Json::array();
        for (const auto& component : part.object.components)
        {
            auto value = Json::parse(component.canonicalProperties, nullptr, false);
            if (!value.is_object()) { error = "Invalid source component."; return {}; }
            components.push_back(std::move(value));
        }
        templates.push_back(std::move(components));
    }
    for (std::size_t i = 0; i < copies.size(); ++i)
    {
        const auto first = tree.size();
        const auto& pose = copies[i];
        for (std::size_t j = 0; j < parts_.size(); ++j)
        {
            auto components = templates[j];
            if (j == 0)
                for (auto& component : components)
                    if (component.at("type") == "Transform")
                    {
                        component["position"] = pose.position;
                        component["rotation"] = pose.rotation;
                        component["scale"] = pose.scale;
                    }
            const auto name = parts_[j].object.name + " " + std::to_string(i + 1);
            tree.push_back({{"name", name}, {"parent", j == 0 ? 0 : first + parts_[j].parentIndex},
                            {"components", std::move(components)}});
        }
    }
    SceneDocumentTransaction edit(scene, journal);
    auto group = edit.CreateEntityTree(source.parentEntityId, tree.dump());
    if (!group) error = "The scene rejected the group. No objects were placed.";
    return group;
}
}
