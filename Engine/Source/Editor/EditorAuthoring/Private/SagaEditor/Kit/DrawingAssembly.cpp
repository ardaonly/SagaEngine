// SPDX-License-Identifier: MPL-2.0
#include "SagaEditor/Kit/DrawingAssembly.h"

#include "SagaEditor/Gizmos/GizmoPlacement.h"
#include "SagaEditor/Kit/DrawingAppearance.h"
#include "SagaEditor/Kit/PartPicture.h"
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

bool AssemblyMotion::Apply(std::vector<AssemblyPart>& parts, const std::set<int>& rows,
                           const std::array<double, 3>& pivot)
{
    using SagaEngine::Math::Quat;
    if (rows.empty() || *rows.begin() < 0 || *rows.rbegin() >= int(parts.size()) ||
        !(factor > 0) || !std::isfinite(factor)) return false;
    const auto quaternion = [](const std::array<double, 4>& q)
    { return Quat{float(q[0]), float(q[1]), float(q[2]), float(q[3])}; };
    auto turn = quaternion(rotation);
    if (!(std::abs(turn.NormSq() - 1.f) <= 1.e-4f)) return false;
    const bool rotate = turn.x != 0 || turn.y != 0 || turn.z != 0;
    if (rotate) turn = turn.Normalized();

    // A separate clamp per child would change proportions. A non-uniform
    // group scale could introduce shear into an already rotated child.
    double ratio = factor;
    for (int row : rows)
    {
        const auto& start = parts[row].transform;
        if (!Editable(start)) return false;
        for (double scale : start.scale)
            ratio = std::clamp(ratio, 0.001 / scale, 1000.0 / scale);
    }
    std::vector<SceneTransformReadModel> edits;
    edits.reserve(rows.size());
    for (int row : rows)
    {
        auto next = parts[row].transform;
        auto& p = next.position;
        if (rotate)
        {
            const auto arm = turn.Rotate({float(p[0] - pivot[0]), float(p[1] - pivot[1]), float(p[2] - pivot[2])});
            for (int i = 0; i < 3; ++i) p[i] = pivot[i] + ratio * arm[i];
            const auto q = (turn * quaternion(next.rotation)).Normalized();
            next.rotation = {q.x, q.y, q.z, q.w};
        }
        else if (ratio != 1)
            for (int i = 0; i < 3; ++i) p[i] = pivot[i] + ratio * (p[i] - pivot[i]);
        for (int i = 0; i < 3; ++i)
        {
            p[i] += delta[i];
            next.scale[i] = std::clamp(next.scale[i] * ratio, 0.001, 1000.0);
        }
        if (!Editable(next)) return false;
        edits.push_back(next);
    }
    std::size_t i = 0;
    for (int row : rows) parts[row].transform = edits[i++];
    factor = ratio;
    return true;
}

std::optional<AssemblyContact> DropAssemblySelection(
    std::vector<AssemblyPart>& parts, const std::set<int>& rows,
    const std::map<std::string, std::shared_ptr<PictureMesh>>& meshes)
{
    using SagaEngine::Math::Vec3;
    if (rows.empty() || *rows.begin() < 0 || *rows.rbegin() >= int(parts.size()) ||
        rows.size() == parts.size() || parts.size() > DrawingAssembly::MaxParts) return {};

    // Share vertices between instances, but keep a distinct transform and
    // picking ID for each occurrence of the same model in the assembly.
    std::map<const PictureMesh*, std::vector<Vec3>> vertices;
    std::vector<GizmoVertexSource> sources(parts.size());
    std::vector<GizmoSelectionRoot> roots;
    std::vector<GizmoVertexSource> ground;
    for (std::uint32_t i = 0; i < parts.size(); ++i)
    {
        const auto& part = parts[i];
        const auto found = meshes.find(part.modelId);
        if (found == meshes.end() || !found->second || !Editable(part.transform)) return {};
        const auto& mesh = *found->second;
        auto& positions = vertices[&mesh];
        if (positions.empty())
        {
            positions.reserve(mesh.vertices.size());
            for (const auto& v : mesh.vertices) positions.push_back({v[0], v[1], v[2]});
        }
        const auto m = TransformedPicture(mesh, part.transform).world;
        auto& source = sources[i];
        source = {positions, mesh.indices, {}, i};
        source.world.xAxis = {m[0], m[1], m[2]};
        source.world.yAxis = {m[4], m[5], m[6]};
        source.world.zAxis = {m[8], m[9], m[10]};
        source.world.position = {m[12], m[13], m[14]};
        if (rows.contains(int(i))) roots.push_back({i, part.transform, {}, {&source, 1}});
        else ground.push_back(source);
    }
    // No editable part can travel further than the full position range.
    const auto result = DropSelectionToGround(roots, ground, 200000.f);
    if (!result) return {};
    for (const auto& edit : result->edits)
        if (!Editable(edit.local)) return {};
    if (result->distance > 1.e-6)
        for (const auto& edit : result->edits) parts[edit.id].transform = edit.local;
    return AssemblyContact{result->groundInstance, result->distance > 1.e-6 ? result->distance : 0.0};
}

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
        !model.contains("geometry") || model["geometry"].size() != 1) return false;
    if (model["geometry"].contains("paint"))
        return model["geometry"]["paint"].is_object() && model["geometry"]["paint"].contains("shapes") &&
            model["geometry"]["paint"]["shapes"].is_array() && !model["geometry"]["paint"]["shapes"].empty();
    if (!model["geometry"].contains("profile")) return false;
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
    if (targets.size() < (layers ? 2u : 1u) || targets.size() > DrawingAssembly::MaxParts) return {};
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

namespace
{
void AddObjects(KitItem& group, const DrawingAssembly& draft)
{
    group.displayName = draft.name;
    group.objects.push_back({draft.name, Json::array({TransformFields({})}).dump(), {}, "Group", "World"});
    for (const auto& part : draft.parts)
    {
        const auto fields = Json::array({TransformFields(part.transform),
            {{"type", "MeshRenderer"}, {"meshAssetId", part.modelId + ".mesh"},
             {"materialAssetId", part.modelId + ".material"}}});
        group.objects.push_back({part.name, fields.dump(), 0, "Part", {}});
    }
}
} // namespace

std::string SaveDrawingModel(const DrawingAssembly& draft, const std::filesystem::path& backpack,
                             std::string* saved)
{
    if (draft.layers || !draft.rootId.empty() || draft.parts.empty() ||
        draft.parts.size() > DrawingAssembly::MaxParts) return "Choose 1 to 32 parts.";
    KitItem group;
    std::set<std::string> used;
    for (const auto& part : draft.parts)
    {
        if (part.name.empty() || !Editable(part.transform)) return "Check each part's transform and name.";
        if (!used.insert(part.modelId).second) continue;
        const auto source = draft.sources.find(part.modelId);
        if (source == draft.sources.end()) return "Missing source for " + part.modelId + ".";
        group.models.push_back({part.modelId, source->second});
    }
    AddObjects(group, draft);
    return SaveCanvasPart(group, backpack, saved);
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
    if (draft.name.empty() || draft.parts.size() < (draft.layers ? 2u : 1u) || draft.parts.size() > DrawingAssembly::MaxParts)
        return {{}, {}, draft.layers ? "Name the group and use 2 to 32 layers." : "Name the model and use 1 to 32 parts."};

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
            if (!draft.rootId.empty() || !part.modelId.starts_with("drawing.") ||
                part.modelId.size() <= 8 || part.modelId.size() > 56 ||
                part.modelId.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_", 8)
                    != std::string::npos || current ||
                std::any_of(workspace.SourceListing().begin(), workspace.SourceListing().end(),
                    [&](const auto& entry) { return entry.id == part.modelId; }))
                return {{}, {}, "This drawing name is unavailable. Reopen Canvas to refresh the project."};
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

    AddObjects(group, draft);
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
