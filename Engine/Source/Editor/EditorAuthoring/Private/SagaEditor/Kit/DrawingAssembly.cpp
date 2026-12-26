// SPDX-License-Identifier: MPL-2.0
#include "SagaEditor/Kit/DrawingAssembly.h"

#include "SagaEditor/Kit/DrawingAppearance.h"
#include "SagaEditor/SceneEditing/SceneDocumentTransaction.h"
#include "SagaEditor/Workspace/EditorDocumentWorkspace.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <set>

namespace SagaEditor
{
namespace
{
using Json = nlohmann::json;

bool Editable(const SceneTransformReadModel& t)
{
    return std::all_of(t.position.begin(), t.position.end(), [](double x) { return std::abs(x) <= 100000; }) &&
           std::all_of(t.scale.begin(), t.scale.end(), [](double x) { return x >= 0.001 && x <= 1000; }) &&
           std::all_of(t.rotation.begin(), t.rotation.end(), [](double x) { return std::isfinite(x); });
}

Json TransformFields(const SceneTransformReadModel& t)
{
    return {{"type", "Transform"}, {"position", t.position}, {"rotation", t.rotation}, {"scale", t.scale}};
}
} // namespace

std::optional<DrawingAssembly> OpenDrawingAssembly(const EditorDocumentWorkspace& workspace,
                                                  const std::string& rootId)
{
    const auto* scene = workspace.ActiveScene();
    if (!scene || scene->Dimension() != SceneDimension::ThreeD) return {};
    DrawingAssembly draft{workspace.Generation(), scene->SceneId(), rootId, "Assembly", {}, {}};
    if (rootId.empty()) return draft;
    const auto* root = scene->FindEntity(rootId);
    if (!root || !root->transform || root->place != "World" || root->kind != "Group") return {};
    draft.name = root->name;
    const auto targets = DrawingTargets(workspace, rootId);
    if (targets.size() < 2 || targets.size() > DrawingAssembly::MaxParts) return {};
    std::set<std::string> children;
    for (const auto& target : targets)
    {
        const auto* part = scene->FindEntity(target.entityId);
        if (!part || part->parentEntityId != rootId || !part->transform || !Editable(*part->transform) ||
            target.modelId.empty()) return {};
        if (!draft.sources.contains(target.modelId))
        {
            auto model = workspace.OpenDrawing(target.modelId);
            if (!model) return {};
            draft.sources.emplace(target.modelId, std::move(model->source));
        }
        children.insert(target.entityId);
        draft.parts.push_back({target.name, target.modelId, target.entityId, *part->transform});
    }
    // Don't offer to arrange a partial picture or move an unseen subtree.
    for (const auto& entity : scene->Entities())
        if ((entity.parentEntityId == rootId && !children.contains(entity.entityId)) ||
            (entity.parentEntityId && children.contains(*entity.parentEntityId))) return {};
    return draft;
}

KitPlacement ApplyDrawingAssembly(EditorDocumentWorkspace& workspace, UndoRedoStack& journal,
                                   const DrawingAssembly& draft, std::optional<KitPlacementAt> at)
{
    auto* scene = workspace.ActiveScene();
    auto* project = workspace.ProjectSource();
    if (!scene || scene->SceneId() != draft.sceneId || scene->Dimension() != SceneDimension::ThreeD ||
        workspace.Generation() != draft.generation || !project || project->Snapshot().dirty ||
        project->CheckExternalChange() != DocumentExternalChangeState::Unchanged ||
        scene->CheckExternalChange() != DocumentExternalChangeState::Unchanged)
        return {{}, {}, "The project or scene changed. Reopen the assembly."};
    if (draft.name.empty() || draft.parts.size() < 2 || draft.parts.size() > DrawingAssembly::MaxParts)
        return {{}, {}, "Name the group and use 2 to 32 parts."};

    std::set<std::string> checked;
    for (const auto& part : draft.parts)
    {
        if (part.name.empty() || !Editable(part.transform))
            return {{}, {}, "Check the name, position and scale of each part."};
        if (!checked.insert(part.modelId).second) continue;
        const auto source = draft.sources.find(part.modelId);
        const auto current = workspace.OpenDrawing(part.modelId);
        if (source == draft.sources.end() || !current || current->source != source->second)
            return {{}, {}, part.modelId + " changed. Reopen the assembly."};
    }
    if (!draft.rootId.empty())
    {
        const auto original = OpenDrawingAssembly(workspace, draft.rootId);
        const KitPlacement stale{{}, {}, "The group changed. Reopen the assembly."};
        if (!original || original->parts.size() != draft.parts.size()) return stale;
        std::vector<SceneTransformEdit> edits;
        for (std::size_t i = 0; i < draft.parts.size(); ++i)
        {
            const auto& part = draft.parts[i];
            const auto& old = original->parts[i];
            if (part.entityId != old.entityId || part.modelId != old.modelId) return stale;
            const auto& t = part.transform;
            if (t.position != old.transform.position || t.rotation != old.transform.rotation ||
                t.scale != old.transform.scale) edits.push_back({part.entityId, t});
        }
        if (edits.empty()) return {draft.rootId, "No changes.", {}};
        if (!SceneDocumentTransaction(*scene, journal).SetTransforms(edits))
            return {{}, {}, "Could not move these parts."};
        return {draft.rootId, draft.name + " updated.", {}};
    }

    KitItem group;
    group.displayName = draft.name;
    group.objects.push_back({draft.name, Json::array({TransformFields({})}).dump(), {}, "Group", "World"});
    for (const auto& part : draft.parts)
    {
        const auto fields = Json::array({TransformFields(part.transform),
            {{"type", "MeshRenderer"}, {"meshAssetId", part.modelId + ".mesh"},
             {"materialAssetId", part.modelId + ".material"}}});
        group.objects.push_back({part.name, fields.dump(), 0, "Part", {}});
    }
    return PlaceKitItem(workspace, journal, group, {}, at);
}
} // namespace SagaEditor
