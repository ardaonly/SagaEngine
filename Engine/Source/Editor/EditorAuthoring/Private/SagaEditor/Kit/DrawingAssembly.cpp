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

bool IsFlatDrawing(const std::string& id, const std::string& bytes)
{
    if (bytes.empty() || bytes.size() > 1024 * 1024) return false;
    const auto model = Json::parse(bytes, nullptr, false);
    if (!model.is_object() || !model.contains("assetId") || model["assetId"] != id ||
        !model.contains("schemaVersion") || model["schemaVersion"] != 2 ||
        !model.contains("kind") || model["kind"] != "static-model" ||
        !model.contains("provenance") || !model["provenance"].contains("origin") ||
        !model["provenance"]["origin"].is_string() ||
        model["provenance"]["origin"].get_ref<const std::string&>().empty() ||
        !model.contains("geometry") || model["geometry"].size() != 1 ||
        !model["geometry"].contains("profile")) return false;
    const auto& profile = model["geometry"]["profile"];
    return profile.is_object() && profile.contains("closed") && profile["closed"] == true &&
        profile.contains("points") && profile["points"].is_array() &&
        profile["points"].size() >= 3 && profile["points"].size() <= 256 &&
        (!profile.contains("thickness") || profile["thickness"] == 0);
}

void DrawingAssembly::SpaceNewLayers()
{
    if (!layers || !rootId.empty()) return;
    // The 2D camera faces -Z. The rearmost layer stays on the group's plane.
    for (std::size_t i = 0; i < parts.size(); ++i)
        parts[i].transform.position[2] = double(parts.size() - 1 - i) * 0.01;
}

bool DrawingAssembly::MoveLayer(std::size_t from, std::size_t to)
{
    if (!layers || from >= parts.size() || to >= parts.size() || from == to) return false;
    // Keep existing depth slots, including custom spacing from the scene.
    while (from != to)
    {
        const auto next = from < to ? from + 1 : from - 1;
        std::swap(parts[from].transform.position[2], parts[next].transform.position[2]);
        std::swap(parts[from], parts[next]);
        from = next;
    }
    return true;
}

namespace
{
bool Planar(const SceneTransformReadModel& t)
{
    return Editable(t) && std::abs(t.rotation[0]) < 1e-8 && std::abs(t.rotation[1]) < 1e-8 &&
        std::abs(std::hypot(t.rotation[2], t.rotation[3]) - 1.0) < 1e-5;
}

std::optional<DrawingAssembly> OpenGroup(const EditorDocumentWorkspace& workspace,
                                         const std::string& rootId, bool layers)
{
    const auto* scene = workspace.ActiveScene();
    if (!scene || (scene->Dimension() == SceneDimension::TwoD) != layers) return {};
    DrawingAssembly draft;
    draft.generation = workspace.Generation();
    draft.sceneId = scene->SceneId();
    draft.rootId = rootId;
    draft.layers = layers;
    draft.name = layers ? "Drawing" : "Assembly";
    if (rootId.empty()) return draft;
    const auto* root = scene->FindEntity(rootId);
    if (!root || !root->transform || root->place != "World" || root->kind != "Group") return {};
    if (layers)
    {
        // A tilted parent could turn the local layer order into a sideways offset.
        std::set<std::string> ancestors;
        for (auto* node = root; node; )
        {
            if (!ancestors.insert(node->entityId).second || !node->transform || !Planar(*node->transform))
                return {};
            if (!node->parentEntityId) break;
            node = scene->FindEntity(*node->parentEntityId);
            if (!node) return {};
        }
    }
    draft.name = root->name;
    const auto targets = DrawingTargets(workspace, rootId);
    if (targets.size() < 2 || targets.size() > DrawingAssembly::MaxParts) return {};
    std::set<std::string> children;
    for (const auto& target : targets)
    {
        const auto* part = scene->FindEntity(target.entityId);
        if (!part || part->parentEntityId != rootId || !part->transform || !Editable(*part->transform) ||
            target.modelId.empty() || (layers && !Planar(*part->transform))) return {};
        if (!draft.sources.contains(target.modelId))
        {
            auto model = workspace.OpenDrawing(target.modelId);
            if (!model || (layers && !IsFlatDrawing(target.modelId, model->source))) return {};
            draft.sources.emplace(target.modelId, std::move(model->source));
        }
        children.insert(target.entityId);
        draft.parts.push_back({target.name, target.modelId, target.entityId, *part->transform});
    }
    // Don't offer to arrange a partial picture or move an unseen subtree.
    for (const auto& entity : scene->Entities())
        if ((entity.parentEntityId == rootId && !children.contains(entity.entityId)) ||
            (entity.parentEntityId && children.contains(*entity.parentEntityId))) return {};
    if (layers)
    {
        std::sort(draft.parts.begin(), draft.parts.end(), [](const auto& a, const auto& b)
        { return a.transform.position[2] > b.transform.position[2]; });
        for (std::size_t i = 1; i < draft.parts.size(); ++i)
            if (draft.parts[i - 1].transform.position[2] == draft.parts[i].transform.position[2]) return {};
    }
    return draft;
}
} // namespace

std::optional<DrawingAssembly> OpenDrawingLayers(const EditorDocumentWorkspace& workspace,
                                                const std::string& rootId)
{
    return OpenGroup(workspace, rootId, true);
}

std::optional<DrawingAssembly> OpenDrawingAssembly(const EditorDocumentWorkspace& workspace,
                                                  const std::string& rootId)
{
    return OpenGroup(workspace, rootId, false);
}

KitPlacement ApplyDrawingAssembly(EditorDocumentWorkspace& workspace, UndoRedoStack& journal,
                                   const DrawingAssembly& draft, std::optional<KitPlacementAt> at)
{
    auto* scene = workspace.ActiveScene();
    auto* project = workspace.ProjectSource();
    if (!scene || scene->SceneId() != draft.sceneId || (scene->Dimension() == SceneDimension::TwoD) != draft.layers ||
        workspace.Generation() != draft.generation || !project || project->Snapshot().dirty ||
        project->CheckExternalChange() != DocumentExternalChangeState::Unchanged ||
        scene->CheckExternalChange() != DocumentExternalChangeState::Unchanged)
        return {{}, {}, "The project or scene changed. Reopen the assembly."};
    if (draft.name.empty() || draft.parts.size() < 2 || draft.parts.size() > DrawingAssembly::MaxParts)
        return {{}, {}, "Name the group and use 2 to 32 parts."};

    KitItem group;
    std::set<std::string> checked;
    std::optional<double> previousZ;
    for (const auto& part : draft.parts)
    {
        if (part.name.empty() || !Editable(part.transform))
            return {{}, {}, "Check the name, position and scale of each part."};
        if (draft.layers)
        {
            if (!Planar(part.transform) || (previousZ && *previousZ <= part.transform.position[2]))
                return {{}, {}, "Use flat layers in front-to-back order."};
            previousZ = part.transform.position[2];
        }
        if (!checked.insert(part.modelId).second) continue;
        const auto source = draft.sources.find(part.modelId);
        if (source == draft.sources.end()) return {{}, {}, "Reopen the group to reload its sources."};
        if (draft.layers && !IsFlatDrawing(part.modelId, source->second))
            return {{}, {}, "Choose a flat Canvas drawing for each layer."};
        const auto current = workspace.OpenDrawing(part.modelId);
        if (draft.pendingDrawings.contains(part.modelId))
        {
            if (!draft.layers || !draft.rootId.empty() || !part.modelId.starts_with("drawing.") ||
                part.modelId.size() <= 8 || part.modelId.size() > 56 ||
                part.modelId.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_", 8)
                    != std::string::npos || current ||
                std::any_of(workspace.SourceListing().begin(), workspace.SourceListing().end(),
                    [&](const auto& entry) { return entry.id == part.modelId; }))
                return {{}, {}, "This layer name is unavailable. Choose a new drawing name."};
            group.models.push_back({part.modelId, source->second});
            continue;
        }
        if (!current || current->source != source->second)
            return {{}, {}, part.modelId + " changed. Reopen the assembly."};
    }
    if (!draft.rootId.empty())
    {
        const auto original = OpenGroup(workspace, draft.rootId, draft.layers);
        const KitPlacement stale{{}, {}, "The group changed. Reopen the assembly."};
        if (!original || original->parts.size() != draft.parts.size()) return stale;
        std::vector<SceneTransformEdit> edits;
        std::set<std::string> seen;
        for (std::size_t i = 0; i < draft.parts.size(); ++i)
        {
            const auto& part = draft.parts[i];
            if (!seen.insert(part.entityId).second) return stale;
            const auto oldPart = std::find_if(original->parts.begin(), original->parts.end(),
                [&](const auto& item) { return item.entityId == part.entityId; });
            if (oldPart == original->parts.end() || part.modelId != oldPart->modelId) return stale;
            const auto& old = *oldPart;
            const auto& slot = original->parts[i];
            if (draft.layers ? part.transform.position[2] != slot.transform.position[2]
                             : part.entityId != slot.entityId) return stale;
            const auto& t = part.transform;
            if (t.position != old.transform.position || t.rotation != old.transform.rotation ||
                t.scale != old.transform.scale) edits.push_back({part.entityId, t});
        }
        if (edits.empty()) return {draft.rootId, "No changes.", {}};
        if (!SceneDocumentTransaction(*scene, journal).SetTransforms(edits))
            return {{}, {}, "Could not move these parts."};
        return {draft.rootId, draft.name + " updated.", {}};
    }

    group.displayName = draft.name;
    group.objects.push_back({draft.name, Json::array({TransformFields({})}).dump(), {}, "Group", "World"});
    for (const auto& part : draft.parts)
    {
        const auto fields = Json::array({TransformFields(part.transform),
            {{"type", "MeshRenderer"}, {"meshAssetId", part.modelId + ".mesh"},
             {"materialAssetId", part.modelId + ".material"}}});
        group.objects.push_back({part.name, fields.dump(), 0, "Part", {}});
    }
    // PlaceKitItem registers the new sources as one batch before creating the
    // scene subtree. Undo removes the group and keeps its drawings in Kit.
    auto result = PlaceKitItem(workspace, journal, group, {}, at);
    if (!result.entityId && workspace.Generation() != draft.generation &&
        workspace.ProjectSource() == project && workspace.ActiveScene() == scene)
    {
        for (const auto& model : group.models)
        {
            const auto saved = workspace.OpenDrawing(model.id);
            if (!saved || saved->source != model.assetJson) continue;
            if (saved->copyOnly || !workspace.UnregisterStaticModel(model.id).empty())
                result.failure += " Check the saved drawing " + model.id + " in Kit.";
        }
    }
    return result;
}
} // namespace SagaEditor
