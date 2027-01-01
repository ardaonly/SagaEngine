// SPDX-License-Identifier: MPL-2.0
/// @file KitItemsCanvas.cpp
/// @brief Kit parts: the game screen, the drawings and canvases a part brings,
///        and giving a part to an object.

#include "SagaEditor/Kit/KitItems.h"
#include "SagaEditor/Kit/KitItemsDetail.h"

#include "SagaEditor/Kit/DrawingAppearance.h"
#include "SagaEditor/Kit/KitLibrary.h"

#include "SagaEditor/Commands/UndoRedoStack.h"
#include "SagaEditor/Documents/SourceDocuments.h"
#include "SagaEditor/SceneEditing/GameplayPieces.h"
#include "SagaEditor/SceneEditing/SceneDocumentTransaction.h"
#include "SagaEditor/SceneEditing/SceneObjectPresets.h"
#include "SagaEditor/SceneEditing/CoopLinks.h"
#include "SagaEditor/Scripting/NewBehavior.h"
#include "SagaEditor/VisualBlocks/ValuesPanel.h"
#include "SagaEditor/Workspace/EditorDocumentWorkspace.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cctype>
#include <utility>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <map>
#include <regex>
#include <set>
#include <sstream>
#include <system_error>
namespace SagaEditor
{
using namespace KitItemsDetail;

std::string ShowOnGameScreen(EditorDocumentWorkspace& workspace, UndoRedoStack& journal, const KitItem& item,
                             std::string* failure)
{
    const auto content = ScreenFor(item);
    if (!content) return {};
    return ApplyScreenContent(workspace, journal, content, false, failure);
}

std::string GameScreenCalls(const std::string& source)
{
    std::string calls;
    if (source.find("Say(") != std::string::npos) calls += "Say(\n";
    if (!std::regex_search(source, UiCall())) return calls;
    calls += "Ui.Message(\n";
    for (std::sregex_iterator match(source.begin(), source.end(), UiButtonCall()), end; match != end; ++match)
        calls += "Ui.ShowButton(\"" + (*match)[2].str() + "\")\n";
    return calls;
}

namespace
{
// Only self-contained Canvas artwork is eligible. Scripts, controls and
// nonvisual components can refer to assets outside a MeshRenderer pair.
struct CanvasSources
{
    std::map<std::string, Json> models;
    std::vector<Json> components;
};

std::optional<CanvasSources> ReadCanvasSources(const KitItem& item)
{
    if (item.section != KitSection::Mine || item.objects.empty() || item.models.empty() ||
        !item.scripts.empty() || !item.controlActions.empty() || !item.controls.empty() ||
        item.steeredWithMove || !item.look.empty()) return {};
    CanvasSources result;
    for (const auto& model : item.models)
    {
        if (!model.id.starts_with("drawing.") || !EditorDocumentWorkspace::IsStaticModelId(model.id) ||
            model.assetJson.size() > 1024 * 1024) return {};
        auto source = Json::parse(model.assetJson, nullptr, false);
        if (!MatchesModelFields(model.id, source) || source["schemaVersion"] != 2 ||
            !source.contains("provenance")) return {};
        const auto& credit = source["provenance"];
        if (!credit.contains("origin") || !credit["origin"].is_string() ||
            credit["origin"].get_ref<const std::string&>().empty()) return {};
        if (!result.models.emplace(model.id, std::move(source)).second) return {};
    }

    std::set<std::string> used;
    for (std::size_t i = 0; i < item.objects.size(); ++i)
    {
        const auto& object = item.objects[i];
        const bool group = i == 0 && item.objects.size() > 1;
        if (object.name.empty() || (i == 0 ? object.parent.has_value() : object.parent != std::size_t{0}) ||
            (!object.kind.empty() && object.kind != (group ? "Group" : "Part")) ||
            (!object.place.empty() && object.place != "World")) return {};
        auto fields = Json::parse(object.componentsJson, nullptr, false);
        if (!fields.is_array()) return {};
        bool transform = false, renderer = false;
        for (const auto& field : fields)
        {
            if (!field.contains("type")) return {};
            if (field["type"] == "Transform" && !transform)
            {
                for (const auto* key : {"position", "rotation", "scale"})
                {
                    if (!field.contains(key) || !field[key].is_array() ||
                        field[key].size() != (std::string_view(key) == "rotation" ? 4u : 3u)) return {};
                    for (const auto& value : field[key])
                        if (!value.is_number() || !std::isfinite(value.get<double>())) return {};
                }
                transform = true;
                continue;
            }
            if (field["type"] != "MeshRenderer" || group || renderer ||
                !field.contains("meshAssetId") || !field["meshAssetId"].is_string() ||
                !field.contains("materialAssetId")) return {};
            const auto& mesh = field["meshAssetId"].get_ref<const std::string&>();
            if (!mesh.ends_with(".mesh")) return {};
            const auto id = mesh.substr(0, mesh.size() - 5);
            if (!result.models.contains(id) || field["materialAssetId"] != id + ".material") return {};
            used.insert(id);
            renderer = true;
        }
        if (!transform || renderer == group) return {};
        result.components.push_back(std::move(fields));
    }
    if (used.size() != result.models.size()) return {};
    return result;
}

std::string FoldCanvasId(std::string text)
{
    for (char& c : text)
        if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
    return text;
}

std::optional<std::string> CopyId(const std::string& id, const fs::path& folder, std::set<std::string>& taken)
{
    auto stem = id.substr(8);
    std::replace(stem.begin(), stem.end(), '.', '-');
    if (stem.empty() || !std::isalnum(static_cast<unsigned char>(stem.front()))) stem = "shape-" + stem;
    // Respect the editor's 48-character name limit even after numbering.
    for (unsigned n = 1; n <= 10000; ++n)
    {
        const auto suffix = n == 1 ? std::string("-copy") : "-copy-" + std::to_string(n);
        const auto next = "drawing." + stem.substr(0, 48 - suffix.size()) + suffix;
        const auto key = FoldCanvasId(next);
        if (taken.contains(key)) continue;
        std::error_code ec;
        const auto status = fs::symlink_status(folder / next, ec);
        if (status.type() == fs::file_type::not_found)
        {
            taken.insert(key);
            return next;
        }
        if (ec) return {};
    }
    return {};
}

} // namespace

bool CanCopyKitCanvas(const KitItem& item)
{
    return ReadCanvasSources(item).has_value();
}

namespace
{
std::optional<std::set<std::string>> CanvasNames(const EditorDocumentWorkspace& workspace)
{
    const auto* manifest = workspace.ProjectSource();
    if (!manifest) return {};
    std::set<std::string> taken;
    for (const auto& entry : workspace.SourceListing()) taken.insert(FoldCanvasId(entry.id));
    const auto project = Json::parse(manifest->Text(), nullptr, false);
    if (!project.is_object()) return {};
    for (const auto& list : project)
        if (list.is_array())
            for (const auto& entry : list)
                if (entry.contains("id") && entry["id"].is_string())
                    taken.insert(FoldCanvasId(entry["id"].get<std::string>()));
    // Don't accidentally repair an unrelated missing reference with our copy.
    for (const auto& open : workspace.Scenes())
        for (const auto& entity : open->Entities())
            for (const auto& component : entity.components)
            {
                if (component.type != "MeshRenderer") continue;
                const auto fields = Json::parse(component.canonicalProperties, nullptr, false);
                for (const auto* key : {"meshAssetId", "materialAssetId"})
                    if (fields.contains(key) && fields[key].is_string())
                    {
                        const auto& ref = fields[key].get_ref<const std::string&>();
                        taken.insert(FoldCanvasId(ref.substr(0, ref.rfind('.'))));
                    }
            }
    return taken;
}

// A target replaces an existing renderer. A parent gets a separate subtree.
// Both share the same source reservation, registration and rollback as Place.
KitPlacement CopyCanvas(EditorDocumentWorkspace& workspace, UndoRedoStack& journal,
                        const KitItem& item, std::optional<KitPlacementAt> at,
                        std::optional<std::string> parent, std::optional<DrawingTarget> target)
{
    auto* scene = workspace.ActiveScene();
    auto* manifest = workspace.ProjectSource();
    if (!scene || !workspace.Project() || !manifest) return {{}, {}, "Open a scene first."};
    auto art = ReadCanvasSources(item);
    if (!art) return {{}, {}, "Choose a Canvas drawing or group containing only drawings."};
    std::string parentName;
    if (parent)
    {
        const auto* object = scene->FindEntity(*parent);
        if (!object || object->place != "World" || !object->transform)
            return {{}, {}, "Choose a World object with a transform to attach the copy."};
        parentName = object->name.empty() ? *parent : object->name;
    }
    if (target)
    {
        if (item.objects.size() != 1)
            return {{}, {}, "Attach this group as a child to keep all its parts."};
        const auto current = DrawingTargets(workspace, target->entityId);
        if (target->generation != workspace.Generation() || target->sceneId != scene->SceneId() ||
            current.empty() || current.front().entityId != target->entityId ||
            current.front().mesh != target->mesh || current.front().material != target->material)
            return {{}, {}, "The visible part changed. Choose it again."};
        *target = current.front();
    }
    if (scene->CheckExternalChange() != DocumentExternalChangeState::Unchanged)
        return {{}, {}, "Reload the scene before adding a copy."};

    const auto revision = scene->Snapshot().inMemoryRevision;
    const auto projectRoot = workspace.Project()->rootPath;
    const auto folder = fs::path(projectRoot) / "Content" / "Models";
    auto names = CanvasNames(workspace);
    if (!names) return {{}, {}, "The project file could not be read."};
    for (const auto& model : item.models) names->insert(FoldCanvasId(model.id));

    std::map<std::string, std::string> renamed, bytes;
    for (auto& [id, model] : art->models)
    {
        const auto next = CopyId(id, folder, *names);
        if (!next) return {{}, {}, "Could not reserve a new drawing name. Check Content/Models."};
        renamed.emplace(id, *next);
        model["assetId"] = *next;
        auto& origin = model["provenance"]["origin"];
        const auto& old = origin.get_ref<const std::string&>();
        if (old != "Saga Studio drawing" && !old.starts_with("Saga Studio drawing from "))
            origin = "Saga Studio drawing from " + old;
        auto text = model.dump() + "\n";
        if (text.size() > 1024 * 1024) return {{}, {}, id + " is too large for a Canvas copy."};
        bytes.emplace(*next, std::move(text));
    }

    // Build all references before registering anything. The saved Kit entry
    // stays untouched. Two instances of one model share one new source.
    KitItem copy;
    copy.displayName = item.displayName;
    for (std::size_t i = 0; i < art->components.size(); ++i)
    {
        auto& fields = art->components[i];
        for (auto& field : fields)
        {
            if (field["type"] == "MeshRenderer")
            {
                const auto mesh = field["meshAssetId"].get<std::string>();
                const auto& next = renamed.at(mesh.substr(0, mesh.size() - 5));
                field["meshAssetId"] = next + ".mesh";
                field["materialAssetId"] = next + ".material";
            }
            // A saved root's former world position is not a local attachment offset.
            if (i == 0 && (at || parent) && field["type"] == "Transform") field["position"] = {0, 0, 0};
        }
        const bool group = i == 0 && item.objects.size() > 1;
        copy.objects.push_back({item.objects[i].name, fields.dump(), item.objects[i].parent,
                                group ? "Group" : "Part", i == 0 ? "World" : ""});
    }
    std::map<std::string, std::string_view> batch;
    for (const auto& [id, text] : bytes) batch.emplace(id, text);
    if (auto error = workspace.RegisterStaticModels(batch); !error.empty()) return {{}, {}, std::move(error)};

    // Registration notifies workspace observers. They can change the scene,
    // close a project or edit a just-created source before placement resumes.
    KitPlacement result;
    const auto projectReady = [&]
    {
        return workspace.Project() && workspace.Project()->rootPath == projectRoot &&
               workspace.ProjectSource() == manifest && !manifest->Snapshot().dirty &&
               manifest->CheckExternalChange() == DocumentExternalChangeState::Unchanged;
    };
    if (!projectReady() || workspace.ActiveScene() != scene || scene->Snapshot().inMemoryRevision != revision ||
        scene->CheckExternalChange() != DocumentExternalChangeState::Unchanged)
        result.failure = "The scene changed while adding the copy. Try again.";
    for (const auto& [id, text] : bytes)
    {
        if (!result.failure.empty()) break;
        const auto saved = workspace.OpenDrawing(id);
        if (!saved || saved->source != text) result.failure = id + " changed while adding the copy.";
    }
    if (result.failure.empty() && target)
    {
        // RegisterStaticModels advanced the workspace generation. The scene,
        // its revision and the exact registered bytes were checked above.
        target->generation = workspace.Generation();
        const auto& [id, source] = *bytes.begin();
        result.failure = ApplyDrawingAppearance(workspace, journal, *target, id, {}, source);
        if (result.failure.empty())
            return {target->entityId, "Applied " + copy.displayName + " to " + target->name + " only.", {}};
    }
    else if (result.failure.empty())
        result = PlaceKitItem(workspace, journal, copy, parent, at);
    if (result.entityId)
    {
        if (parent)
        {
            result.note = copy.displayName + " attached to " + parentName + ". Move the copy to adjust its offset.";
            return result;
        }
        result.note = copy.displayName + " added with " + std::to_string(bytes.size()) +
            (bytes.size() == 1 ? " independent drawing." : " independent drawings.");
        return result;
    }
    for (const auto& [id, text] : bytes)
    {
        if (!projectReady()) { result.failure += " Check the project's drawings."; break; }
        const auto saved = workspace.OpenDrawing(id);
        if (!saved || saved->copyOnly || saved->source != text || !workspace.UnregisterStaticModel(id).empty())
            result.failure += " Check " + id + " in Kit.";
    }
    return result;
}

} // namespace

KitPlacement PlaceKitCanvasCopy(EditorDocumentWorkspace& workspace, UndoRedoStack& journal,
                                 const KitItem& item, std::optional<KitPlacementAt> at)
{
    return CopyCanvas(workspace, journal, item, at, {}, {});
}

std::optional<CanvasColorEdit> OpenCanvasColor(const EditorDocumentWorkspace& workspace,
                                                const std::string& selection)
{
    const auto* scene = workspace.ActiveScene();
    if (!scene) return {};
    const auto targets = DrawingTargets(workspace, selection);
    if (targets.size() != 1 || !targets.front().modelId.starts_with("drawing.")) return {};
    auto drawing = workspace.OpenDrawing(targets.front().modelId);
    if (!drawing) return {};
    const auto model = Json::parse(drawing->source, nullptr, false);
    if (!model.contains("geometry") || !model.contains("material")) return {};
    const auto& geometry = model["geometry"];
    const auto& material = model["material"];
    // Painted shapes, textures and surface maps have their own color tools.
    if ((!geometry.contains("profile") && !geometry.contains("quadMesh")) ||
        material.contains("albedo") || material.contains("surface") ||
        !material.contains("shaderDependency") || material["shaderDependency"] != "renderer.solid" ||
        !material.contains("baseColor")) return {};
    const auto& rgba = material["baseColor"];
    if (!rgba.is_array() || rgba.size() != 4 || rgba[3] != 1) return {};
    CanvasColorEdit edit;
    edit.target = targets.front();
    edit.selection = selection;
    edit.source = std::move(drawing->source);
    edit.sceneRevision = scene->Snapshot().inMemoryRevision;
    for (std::size_t channel = 0; channel < edit.rgb.size(); ++channel)
    {
        if (!rgba[channel].is_number()) return {};
        const double value = rgba[channel].get<double>();
        if (!std::isfinite(value) || value < 0 || value > 1) return {};
        edit.rgb[channel] = value;
    }
    for (const auto& object : scene->Entities())
    {
        if (object.entityId == edit.target.entityId) continue;
        for (const auto& component : object.components)
        {
            if (component.type != "MeshRenderer" ||
                component.canonicalProperties.find(edit.target.material) == std::string::npos) continue;
            const auto fields = Json::parse(component.canonicalProperties, nullptr, false);
            if (fields.contains("materialAssetId") && fields["materialAssetId"] == edit.target.material)
            {
                ++edit.otherUses;
                break;
            }
        }
    }
    return edit;
}

std::string ApplyCanvasColor(EditorDocumentWorkspace& workspace, UndoRedoStack& journal,
    const CanvasColorEdit& edit, const std::array<double, 3>& rgb,
    std::function<void(const std::string&)> onReplay)
{
    for (const auto channel : rgb)
        if (!std::isfinite(channel) || channel < 0 || channel > 1) return "Choose a valid color.";
    if (edit.rgb == rgb) return {};
    const auto current = OpenCanvasColor(workspace, edit.selection);
    if (!workspace.Project() || !current || current->target.generation != edit.target.generation ||
        current->target.sceneId != edit.target.sceneId || current->sceneRevision != edit.sceneRevision ||
        current->target.entityId != edit.target.entityId || current->source != edit.source)
        return "The object or drawing changed. Open Color again.";

    auto names = CanvasNames(workspace);
    if (!names) return "The project file could not be read.";
    const auto folder = fs::path(workspace.Project()->rootPath) / "Content" / "Models";
    auto stem = current->target.modelId;
    // Repeated color edits should not produce names like sign-copy-copy-copy.
    const auto suffix = stem.rfind("-copy");
    if (suffix != std::string::npos && suffix > 8 &&
        (suffix + 5 == stem.size() || (suffix + 6 < stem.size() && stem[suffix + 5] == '-' &&
            stem.find_first_not_of("0123456789", suffix + 6) == std::string::npos)))
        stem.resize(suffix);
    const auto next = CopyId(stem, folder, *names);
    if (!next) return "Could not reserve a name for the new color.";
    auto model = Json::parse(current->source);
    model["assetId"] = *next;
    auto& rgba = model["material"]["baseColor"];
    for (std::size_t channel = 0; channel < rgb.size(); ++channel) rgba[channel] = rgb[channel];
    return ApplyDrawingAppearance(workspace, journal, current->target, *next, model.dump() + "\n",
                                  current->source, std::move(onReplay));
}

KitPlacement AttachKitCanvasCopy(EditorDocumentWorkspace& workspace, UndoRedoStack& journal,
                                 const KitItem& item, const std::string& parentId)
{
    return CopyCanvas(workspace, journal, item, {}, parentId, {});
}

KitPlacement ApplyKitCanvasLook(EditorDocumentWorkspace& workspace, UndoRedoStack& journal,
                                const KitItem& item, const DrawingTarget& target)
{
    return CopyCanvas(workspace, journal, item, {}, {}, target);
}

KitPlacement PlaceKitDrawing(EditorDocumentWorkspace& workspace, UndoRedoStack& journal,
                             const std::string& id, std::optional<KitPlacementAt> at)
{
    if (!id.starts_with("drawing.") || !workspace.OpenDrawing(id))
        return {{}, {}, "This drawing is no longer available in the project."};
    const auto components = Json::array({
        {{"type", "Transform"}, {"position", {0, 0, 0}}, {"rotation", {0, 0, 0, 1}}, {"scale", {1, 1, 1}}},
        {{"type", "MeshRenderer"}, {"meshAssetId", id + ".mesh"}, {"materialAssetId", id + ".material"}}
    });
    KitItem part;
    part.displayName = id.substr(8);
    part.objects.push_back({part.displayName, components.dump(), std::nullopt, "Part", "World"});
    return PlaceKitItem(workspace, journal, part, std::nullopt, at);
}

KitPlacement GiveKitItemTo(EditorDocumentWorkspace& workspace, UndoRedoStack& journal, const KitItem& item,
                           const std::string& entityId)
{
    KitPlacement result;
    auto* scene = workspace.ActiveScene();
    const auto* entity = scene ? scene->FindEntity(entityId) : nullptr;
    if (!entity) { result.failure = "Select an object in the scene first."; return result; }
    const auto name = entity->name.empty() ? entityId : entity->name;
    if (CanCopyKitCanvas(item))
    {
        // Drops have no target picker. Never add a second renderer to a
        // behavior root, or silently choose the first of several children.
        if (item.objects.size() != 1)
            return {{}, {}, "Use Attach copy in My Kit to keep this group together."};
        const auto targets = DrawingTargets(workspace, entityId);
        if (targets.empty()) return {{}, {}, "No visible part. Use Attach copy in My Kit."};
        if (targets.size() != 1) return {{}, {}, "Choose a specific part in the My Kit menu."};
        return ApplyKitCanvasLook(workspace, journal, item, targets.front());
    }
    if (item.objects.empty()) { result.failure = item.displayName + " has no objects."; return result; }
    Json components;
    try { components = Json::parse(item.objects.front().componentsJson); }
    catch (const Json::exception&) { result.failure = item.displayName + " is damaged."; return result; }
    if (!components.is_array()) { result.failure = item.displayName + " is damaged."; return result; }

    for (auto& component : components)
        if (auto* own = CoopLinks::DoorSettings(component))
            for (const auto* field : CoopLinks::Fields)
                if (own->contains(field) && own->at(field).is_object())
                    return {{}, {}, "Place the whole part to keep its plates connected."};

    std::vector<Json> behaviors;
    const Json* shape = nullptr;
    for (const auto& component : components)
    {
        if (!component.is_object()) continue;
        const auto type = component.value("type", std::string{});
        if (type == "BehaviorAttachment") behaviors.push_back(component);
        else if (type == "MeshRenderer") shape = &component;
    }
    if (auto problem = BringModels(workspace, item); !problem.empty())
    {
        result.failure = std::move(problem);
        return result;
    }
    if (behaviors.empty())
    {
        if (!shape)
        {
            result.failure = item.displayName + " has no behavior or look to give.";
            return result;
        }
        SceneDocumentTransaction edit(*scene, journal);
        if (!edit.SetAppearance(entityId, shape->value("meshAssetId", std::string{}),
                                shape->value("materialAssetId", std::string{})))
        {
            result.failure = name + " already looks like " + item.displayName + ".";
            return result;
        }
        result.entityId = entityId;
        result.note = name + " now looks like " + item.displayName + " and keeps its behavior.";
        return result;
    }

    // Each attachment needs an id of its own in the scene.
    std::set<std::string> taken;
    std::set<std::string> running;
    for (const auto& other : scene->Entities())
        for (const auto& component : other.components)
        {
            if (component.type != "BehaviorAttachment") continue;
            Json fields;
            try { fields = Json::parse(component.canonicalProperties); }
            catch (const Json::exception&) { continue; }
            if (fields.contains("attachmentId") && fields["attachmentId"].is_string())
                taken.insert(fields["attachmentId"].get<std::string>());
            if (other.entityId == entityId && fields.contains("behaviorModuleId"))
                running.insert(fields.value("behaviorModuleId", std::string{}));
        }
    for (const auto& script : item.scripts)
        if (!workspace.CreateOrOpenScript(script.fileName, script.source))
        {
            result.failure = "Couldn't make " + script.fileName + " in the project's script folder, so nothing changed.";
            return result;
        }
    std::size_t given = 0;
    for (auto behavior : behaviors)
    {
        if (running.contains(behavior.value("behaviorModuleId", std::string{}))) continue;
        auto attachment = behavior.value("attachmentId", std::string{});
        constexpr std::string_view placeholder = "{entity}";
        if (const auto at = attachment.find(placeholder); at != std::string::npos)
            attachment.replace(at, placeholder.size(), entityId);
        std::string unique = attachment;
        for (int number = 2; taken.contains(unique); ++number) unique = attachment + "-" + std::to_string(number);
        taken.insert(unique);
        behavior["attachmentId"] = unique;
        SceneDocumentTransaction edit(*scene, journal);
        if (!edit.AddComponent(entityId, behavior.dump()))
        {
            result.failure = "Couldn't give " + name + " the " + item.displayName + " behavior.";
            return result;
        }
        ++given;
    }
    if (given == 0)
    {
        result.failure = name + " already does what " + item.displayName + " does.";
        return result;
    }
    result.entityId = entityId;
    result.note = name + " now does what " + item.displayName + " does" +
        (item.tagline.empty() ? std::string(".") : ": " + item.tagline + ".") + " It keeps its look.";
    result.note += ControlsNote(workspace, item, false);
    return result;
}

std::string PrepareKitItem(EditorDocumentWorkspace& workspace, const KitItem& item)
{
    if (auto problem = BringModels(workspace, item); !problem.empty()) return problem;
    for (const auto& script : item.scripts)
        if (!workspace.CreateOrOpenScript(script.fileName, script.source))
            return "Couldn't make " + script.fileName + " in the project's script folder.";
    (void)ControlsNote(workspace, item, false);
    return {};
}

KitItem KitItemWithoutBehavior(const KitItem& item)
{
    KitItem plain = item;
    plain.scripts.clear();
    plain.steeredWithMove = false;
    plain.controls.clear();
    plain.controlActions.clear();
    for (auto& object : plain.objects)
    {
        Json components;
        try { components = Json::parse(object.componentsJson); }
        catch (const Json::exception&) { continue; }
        if (!components.is_array()) continue;
        Json kept = Json::array();
        for (const auto& component : components)
            if (!component.is_object() || component.value("type", std::string{}) != "BehaviorAttachment")
                kept.push_back(component);
        object.componentsJson = kept.dump();
    }
    return plain;
}

} // namespace SagaEditor
