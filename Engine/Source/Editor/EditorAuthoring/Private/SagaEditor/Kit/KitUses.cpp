// SPDX-License-Identifier: MPL-2.0
/// @file KitUses.cpp
/// @brief Where the Kit's parts and models are used in a project.

#include "SagaEditor/Kit/KitUses.h"

#include "SagaEditor/Commands/UndoRedoStack.h"
#include "SagaEditor/Documents/SourceDocuments.h"
#include "SagaEditor/Kit/SagaAssets.h"
#include "SagaEditor/SceneEditing/SceneDocument.h"
#include "SagaEditor/Workspace/EditorDocumentWorkspace.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <utility>

namespace SagaEditor
{
namespace fs = std::filesystem;
using Json = nlohmann::json;

namespace
{
Json ReadUses(const fs::path& projectRoot)
{
    std::ifstream file(KitUsesFile(projectRoot), std::ios::binary);
    if (!file) return Json{{"schemaVersion", 1}, {"uses", Json::array()}};
    std::ostringstream text;
    text << file.rdbuf();
    auto json = Json::parse(text.str(), nullptr, false);
    if (!json.is_object() || !json.contains("uses") || !json["uses"].is_array())
        return Json{{"schemaVersion", 1}, {"uses", Json::array()}};
    return json;
}

void WriteUses(const fs::path& projectRoot, const Json& json)
{
    std::error_code error;
    fs::create_directories(KitUsesFile(projectRoot).parent_path(), error);
    std::ofstream(KitUsesFile(projectRoot), std::ios::binary | std::ios::trunc) << json.dump(2) << "\n";
}

std::set<std::string> BehaviorsOf(const KitObject& object)
{
    std::set<std::string> behaviors;
    const auto components = Json::parse(object.componentsJson, nullptr, false);
    if (!components.is_array()) return behaviors;
    for (const auto& component : components)
        if (component.is_object() && component.value("type", std::string{}) == "BehaviorAttachment")
            behaviors.insert(component.value("behaviorModuleId", std::string{}));
    return behaviors;
}

/// Several document edits that undo and redo as one step.
class KitCopiesAction final : public IEditorAction
{
public:
    KitCopiesAction(std::string label, SceneDocument& document, std::size_t edits)
        : label_(std::move(label)), document_(document), edits_(edits) {}
    /// The edits are made before the step is recorded, so this is a redo.
    void Execute() override
    {
        for (std::size_t edit = 0; edit < edits_; ++edit) (void)document_.Redo();
    }
    void Undo() override
    {
        for (std::size_t edit = 0; edit < edits_; ++edit) (void)document_.Undo();
    }
    std::string GetLabel() const override { return label_; }

private:
    std::string label_;
    SceneDocument& document_;
    std::size_t edits_;
};
} // namespace

fs::path KitUsesFile(const fs::path& projectRoot)
{
    return projectRoot / ".saga" / "kit-uses.json";
}

void RecordKitUse(const fs::path& projectRoot, const std::string& sceneId, const std::string& entityId,
                  const KitItem& part)
{
    if (projectRoot.empty() || entityId.empty() || part.section != KitSection::Mine) return;
    auto json = ReadUses(projectRoot);
    auto& uses = json["uses"];
    uses.erase(std::remove_if(uses.begin(), uses.end(), [&](const Json& use)
        { return use.value("scene", std::string{}) == sceneId && use.value("entity", std::string{}) == entityId; }),
        uses.end());
    uses.push_back({{"scene", sceneId}, {"entity", entityId}, {"key", part.key}, {"version", part.version}});
    WriteUses(projectRoot, json);
}

KitProjectUses FindKitUses(const EditorDocumentWorkspace& workspace, const std::vector<KitItem>& parts,
                           const SagaAssetCatalog* catalog)
{
    KitProjectUses result;
    const auto* scene = workspace.ActiveScene();
    const auto* project = workspace.Project();
    if (!scene || !project) return result;
    const fs::path root = project->rootPath;

    std::map<std::string, KitUse> found;
    std::vector<std::string> order;
    const auto count = [&](const std::string& key, const std::string& title, const std::string& entityId,
                           int placed, int newest)
    {
        auto [use, added] = found.try_emplace(key);
        if (added)
        {
            use->second.key = key;
            use->second.title = title;
            use->second.newestVersion = newest;
            order.push_back(key);
        }
        use->second.entityIds.push_back(entityId);
        if (placed > 0)
            use->second.placedVersion = use->second.placedVersion == 0 ? placed : std::min(use->second.placedVersion, placed);
    };

    // My Kit's copies, as remembered; an object that is gone is forgotten.
    std::set<std::string> remembered;
    auto json = ReadUses(root);
    bool forgot = false;
    auto& uses = json["uses"];
    for (auto use = uses.begin(); use != uses.end();)
    {
        if (use->value("scene", std::string{}) != scene->SceneId()) { ++use; continue; }
        const auto entityId = use->value("entity", std::string{});
        const auto key = use->value("key", std::string{});
        const auto part = std::find_if(parts.begin(), parts.end(), [&key](const KitItem& item) { return item.key == key; });
        if (!scene->FindEntity(entityId))
        {
            use = uses.erase(use);
            forgot = true;
            continue;
        }
        remembered.insert(entityId);
        count(key, part != parts.end() ? part->displayName : key.substr(key.rfind('/') + 1), entityId,
              use->value("version", 1), part != parts.end() ? part->version : 0);
        ++use;
    }
    if (forgot) WriteUses(root, json);

    // Saga's parts, by the behavior each runs on its top object.
    std::map<std::string, const KitItem*> byBehavior;
    for (const auto& part : parts)
        if (part.section == KitSection::Saga && !part.objects.empty())
        {
            for (const auto& behavior : BehaviorsOf(part.objects.front())) byBehavior.try_emplace(behavior, &part);
        }
    for (const auto& entity : scene->Entities())
    {
        if (remembered.contains(entity.entityId)) continue;
        for (const auto& component : entity.components)
        {
            const auto value = Json::parse(component.canonicalProperties, nullptr, false);
            if (!value.is_object()) continue;
            if (component.type == "BehaviorAttachment")
            {
                const auto behavior = byBehavior.find(value.value("behaviorModuleId", std::string{}));
                if (behavior != byBehavior.end())
                {
                    count(behavior->second->key, behavior->second->displayName, entity.entityId, 0, 0);
                    break;
                }
            }
            else if (component.type == "MeshRenderer" && catalog)
            {
                const auto mesh = value.value("meshAssetId", std::string{});
                if (mesh.size() <= 5 || !mesh.ends_with(".mesh")) continue;
                if (const auto* item = catalog->Find(mesh.substr(0, mesh.size() - 5)))
                    count("asset/" + item->id, item->title, entity.entityId, 0, 0);
            }
        }
    }
    for (const auto& key : order) result.parts.push_back(std::move(found[key]));
    std::stable_sort(result.parts.begin(), result.parts.end(), [](const KitUse& a, const KitUse& b)
        { return a.entityIds.size() > b.entityIds.size(); });

    // The models the Kit kept in the project, and who wears them anywhere.
    if (const auto* source = workspace.ProjectSource())
    {
        const auto manifest = Json::parse(source->Text(), nullptr, false);
        if (manifest.is_object() && manifest.contains("assets") && manifest["assets"].is_array())
            for (const auto& asset : manifest["assets"])
                if (asset.is_object() && asset.value("kind", std::string{}) == "static-model")
                    result.models.push_back({asset.value("id", std::string{}), 0, {}});
    }
    for (auto& model : result.models)
        for (const auto& document : workspace.Scenes())
            for (const auto& entity : document->Entities())
                for (const auto& component : entity.components)
                    if ((component.type == "MeshRenderer" &&
                         component.canonicalProperties.find("\"" + model.id + ".mesh\"") != std::string::npos) ||
                        (component.type == "CharacterAnimation" &&
                         component.canonicalProperties.find("\"" + model.id + ".rig\"") != std::string::npos))
                    {
                        ++model.objects;
                        if (model.instanceName.empty()) model.instanceName = entity.name;
                    }
    std::stable_sort(result.models.begin(), result.models.end(), [](const KitModelUse& a, const KitModelUse& b)
        { return (a.objects > 0) > (b.objects > 0); });
    return result;
}

KitPlacement ReplaceKitCopies(EditorDocumentWorkspace& workspace, UndoRedoStack& journal,
                              const std::vector<std::string>& entityIds, const KitItem& with)
{
    KitPlacement result;
    auto* scene = workspace.ActiveScene();
    if (!scene) { result.failure = "Open a scene first."; return result; }
    if (with.objects.empty()) { result.failure = with.displayName + " has no objects."; return result; }
    struct Copy
    {
        std::optional<std::string> parent;
        SceneTransformReadModel transform;
    };
    std::vector<Copy> copies;
    for (const auto& id : entityIds)
    {
        const auto* entity = scene->FindEntity(id);
        if (!entity) continue;
        copies.push_back({entity->parentEntityId, entity->transform.value_or(SceneTransformReadModel{})});
    }
    if (copies.empty()) { result.failure = "Those objects are no longer in the scene."; return result; }
    if (auto problem = PrepareKitItem(workspace, with); !problem.empty()) { result.failure = problem; return result; }

    // The new part's objects, its top object standing where each copy stood.
    const auto treeAt = [&with](const Copy& copy)
    {
        Json tree = Json::array();
        for (std::size_t index = 0; index < with.objects.size(); ++index)
        {
            const auto& object = with.objects[index];
            auto components = Json::parse(object.componentsJson, nullptr, false);
            if (!components.is_array()) components = Json::array();
            if (index == 0)
                for (auto& component : components)
                    if (component.is_object() && component.value("type", std::string{}) == "Transform")
                    {
                        component["position"] = copy.transform.position;
                        component["rotation"] = copy.transform.rotation;
                    }
            Json entry{{"name", object.name}, {"components", std::move(components)}};
            if (object.parent) entry["parent"] = *object.parent;
            tree.push_back(std::move(entry));
        }
        return tree.dump();
    };

    std::size_t edits = 0;
    if (!scene->DeleteEntities(entityIds)) { result.failure = "Couldn't take the copies out."; return result; }
    ++edits;
    std::vector<std::string> added;
    for (const auto& copy : copies)
    {
        auto parent = copy.parent && scene->FindEntity(*copy.parent) ? copy.parent : std::nullopt;
        const auto id = scene->CreateEntityTree(parent, treeAt(copy));
        if (!id) continue;
        ++edits;
        added.push_back(*id);
    }
    journal.PushExecuted(std::make_unique<KitCopiesAction>(
        "Replace with " + with.displayName, *scene, edits));
    if (added.empty())
    {
        result.failure = "Couldn't put " + with.displayName + " in their place; Undo brings them back.";
        return result;
    }
    if (const auto* project = workspace.Project())
        for (const auto& id : added) RecordKitUse(project->rootPath, scene->SceneId(), id, with);
    result.entityId = added.front();
    result.note = std::to_string(added.size()) + (added.size() == 1 ? " copy is " : " copies are ") +
                  with.displayName + (with.section == KitSection::Mine ? " version " + std::to_string(with.version) : "") +
                  " now. One Undo takes it back.";
    return result;
}

} // namespace SagaEditor
