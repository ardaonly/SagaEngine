// SPDX-License-Identifier: MPL-2.0
#include "SagaEditor/Kit/DrawingAppearance.h"

#include "SagaEditor/Commands/UndoRedoStack.h"
#include "SagaEditor/Workspace/EditorDocumentWorkspace.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <map>
#include <optional>
#include <set>
#include <utility>

namespace SagaEditor
{
namespace
{
bool Matches(const SceneDocument& scene, const std::string& entityId,
             const std::string& mesh, const std::string& material)
{
    const auto* entity = scene.FindEntity(entityId);
    if (!entity || entity->place != "World") return false;
    for (const auto& component : entity->components)
    {
        if (component.type != "MeshRenderer") continue;
        const auto json = nlohmann::json::parse(component.canonicalProperties, nullptr, false);
        return json.is_object() && json.contains("meshAssetId") && json["meshAssetId"] == mesh &&
               json.contains("materialAssetId") && json["materialAssetId"] == material;
    }
    return false;
}

bool ProjectReady(const EditorDocumentWorkspace& workspace)
{
    auto* project = workspace.ProjectSource();
    return project && !project->Snapshot().dirty &&
           project->CheckExternalChange() == DocumentExternalChangeState::Unchanged;
}

// Never remove a reused model, a modified file or a source still needed by a
// saved scene. OpenDrawing checks both saved and in-memory references.
bool ReleaseCopy(EditorDocumentWorkspace& workspace, const std::string& id, const std::string& bytes)
{
    if (!ProjectReady(workspace)) return false;
    const auto current = workspace.OpenDrawing(id);
    return current && !current->copyOnly && current->source == bytes &&
           workspace.UnregisterStaticModel(id).empty();
}

class AppearanceAction final : public IEditorAction
{
public:
    AppearanceAction(EditorDocumentWorkspace& workspace, const DrawingTarget& target, std::string id,
                     std::string bytes, std::optional<std::string> originalHash,
                     std::function<void(const std::string&)> notify)
        : workspace_(workspace), scene_(workspace.ActiveScene()), target_(target), id_(std::move(id)),
          bytes_(std::move(bytes)), originalHash_(std::move(originalHash)), notify_(std::move(notify)) {}

    std::string GetLabel() const override { return "Edit Appearance"; }
    void Execute() override { (void)Replay(false); }
    void Undo() override { (void)Replay(true); }

    bool Replay(bool undo) override
    {
        const auto error = Change(undo);
        if (notify_) notify_(error);
        return error.empty();
    }

private:
    std::string Change(bool undo)
    {
        if (!ProjectReady(workspace_) ||
            std::none_of(workspace_.Scenes().begin(), workspace_.Scenes().end(),
                         [this](const auto& s) { return s.get() == scene_; }) ||
            scene_->SceneId() != target_.sceneId ||
            scene_->CheckExternalChange() != DocumentExternalChangeState::Unchanged)
            return "The project or scene changed on disk. Reload it before editing.";
        if (undo)
        {
            if (originalHash_)
            {
                const auto original = workspace_.OpenDrawing(target_.modelId);
                if (!original || HashDocumentBytes(original->source) != *originalHash_)
                    return "The original drawing changed. Restore it before undoing this edit.";
            }
            if (!Matches(*scene_, target_.entityId, id_ + ".mesh", id_ + ".material") || !scene_->Undo())
                return "The object changed. Its appearance could not be restored.";
            removed_ = originalHash_ && ReleaseCopy(workspace_, id_, bytes_);
            return {};
        }
        if (!Matches(*scene_, target_.entityId, target_.mesh, target_.material) || !scene_->CanRedo())
            return "The target changed. Its appearance was not replaced.";
        if (removed_)
        {
            if (const auto error = workspace_.SaveDrawing(id_, {}, bytes_); !error.empty()) return error;
        }
        else
        {
            const auto existing = workspace_.OpenDrawing(id_);
            if (!existing || existing->source != bytes_)
                return "The saved drawing changed. Restore it before redoing this edit.";
        }
        if (!scene_->Redo())
        {
            if (removed_) removed_ = ReleaseCopy(workspace_, id_, bytes_);
            return "Could not redo the appearance change.";
        }
        removed_ = false;
        return {};
    }

    EditorDocumentWorkspace& workspace_;
    SceneDocument* scene_;
    DrawingTarget target_;
    std::string id_, bytes_;
    std::optional<std::string> originalHash_;
    bool removed_ = false;
    std::function<void(const std::string&)> notify_;
};
} // namespace

std::vector<DrawingTarget> DrawingTargets(const EditorDocumentWorkspace& workspace, const std::string& selection)
{
    std::vector<DrawingTarget> targets;
    const auto* scene = workspace.ActiveScene();
    if (!scene || selection.empty()) return targets;
    const auto* root = scene->FindEntity(selection);
    if (!root || root->place != "World") return targets;
    std::multimap<std::string, const SceneEntityReadModel*> children;
    for (const auto& entity : scene->Entities())
        if (entity.parentEntityId && entity.place == "World")
            children.emplace(*entity.parentEntityId, &entity);
    std::vector<const SceneEntityReadModel*> pending{root};
    std::set<std::string> visited;
    for (std::size_t i = 0; i < pending.size(); ++i)
    {
        const auto& entity = *pending[i];
        if (!visited.insert(entity.entityId).second) continue;
        for (const auto& component : entity.components)
        {
            if (component.type != "MeshRenderer") continue;
            const auto fields = nlohmann::json::parse(component.canonicalProperties, nullptr, false);
            if (!fields.is_object()) continue;
            const auto mesh = fields.value("meshAssetId", std::string{});
            const auto material = fields.value("materialAssetId", std::string{});
            if (mesh.empty() || material.empty()) continue;
            std::string id;
            if (mesh.ends_with(".mesh") && material == mesh.substr(0, mesh.size() - 5) + ".material")
                id = mesh.substr(0, mesh.size() - 5);
            targets.push_back({workspace.Generation(), scene->SceneId(), entity.entityId,
                entity.name.empty() ? entity.entityId : entity.name, mesh, material, id});
            break;
        }
        const auto [first, last] = children.equal_range(entity.entityId);
        for (auto it = first; it != last; ++it) pending.push_back(it->second);
    }
    return targets;
}

std::string ApplyDrawingAppearance(EditorDocumentWorkspace& workspace, UndoRedoStack& journal,
    const DrawingTarget& target, const std::string& modelId, const std::string& draft,
    const std::string& expectedSource, std::function<void(const std::string&)> onReplay)
{
    auto* scene = workspace.ActiveScene();
    if (!scene || workspace.Generation() != target.generation || scene->SceneId() != target.sceneId ||
        !ProjectReady(workspace) || scene->CheckExternalChange() != DocumentExternalChangeState::Unchanged ||
        !Matches(*scene, target.entityId, target.mesh, target.material))
        return "The target or project changed. Reopen the appearance editor.";
    if (modelId == target.modelId) return "Choose a different drawing name.";
    const auto source = workspace.OpenDrawing(draft.empty() ? modelId : target.modelId);
    if (!source || source->source != expectedSource)
        return "The source changed on disk. Reopen the drawing before applying.";
    const auto revision = scene->Snapshot().inMemoryRevision;
    auto bytes = expectedSource;
    std::optional<std::string> originalHash;
    if (!draft.empty())
    {
        originalHash = HashDocumentBytes(expectedSource);
        const auto error = workspace.SaveDrawing(modelId, {}, draft);
        if (!error.empty()) return error;
        const auto saved = workspace.OpenDrawing(modelId);
        if (!saved) return "The new source could not be verified. Check the project before continuing.";
        bytes = saved->source;
    }
    if (workspace.ActiveScene() != scene || scene->Snapshot().inMemoryRevision != revision ||
        scene->CheckExternalChange() != DocumentExternalChangeState::Unchanged ||
        !Matches(*scene, target.entityId, target.mesh, target.material) ||
        !scene->SetAppearance(target.entityId, modelId + ".mesh", modelId + ".material"))
    {
        if (!draft.empty() && !ReleaseCopy(workspace, modelId, bytes))
            return "The target changed. The drawing was kept in Kit because it could not safely be removed.";
        return "The target changed. Its appearance was not replaced.";
    }
    journal.PushExecuted(std::make_unique<AppearanceAction>(
        workspace, target, modelId, std::move(bytes), std::move(originalHash), std::move(onReplay)));
    return {};
}
} // namespace SagaEditor
