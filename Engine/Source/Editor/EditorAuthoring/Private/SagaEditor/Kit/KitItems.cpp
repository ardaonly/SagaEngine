// SPDX-License-Identifier: MPL-2.0
/// @file KitItems.cpp
/// @brief Kit parts: the built-in ones, the saved ones and adding them.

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

namespace
{

/// What a plain object is for, in the Kit's words.
/// Two or three words for a Kit card, the way the editor design writes
/// them: what the part does, not what it is.
std::string Tagline(const std::string& id)
{
    static const std::pair<const char*, const char*> lines[] = {
        {"player", "Move with keys"}, {"coin", "Collect on touch"},
        {"door", "Opens on approach"}, {"checkpoint", "Save a position"},
        {"goal", "Finish the level"}, {"lava", "Back to checkpoint"},
        {"chaser", "Chases the player"}, {"jump-pad", "Launch upward"},
        {"speed-pad", "Push forward"}, {"moving-platform", "Move sideways"},
        {"spinning-cube", "Spins in place"}, {"floating-cube", "Floats up and down"},
        {"cube", "Build a surface"}, {"plane", "A flat floor"},
        {"camera", "What the player sees"}, {"light", "Light the scene"},
    };
    for (const auto& [key, line] : lines)
        if (id == key) return line;
    return {};
}

/// The Saga Assets model a ready-made part wears in a 3D scene. Parts
/// whose size is their reach (Lava) or that are shapes keep their shape.
std::string Look(const std::string& id)
{
    static const std::pair<const char*, const char*> looks[] = {
        {"player", "saga.ace"}, {"coin", "saga.coin"}, {"door", "kaykit.Door_A_Decorated"},
        {"checkpoint", "mix.pin"}, {"goal", "saga.flag"}, {"chaser", "saga.bot"},
        {"jump-pad", "saga.spring"}, {"speed-pad", "mix.plate"}, {"moving-platform", "saga.island"},
    };
    for (const auto& [key, look] : looks)
        if (id == key) return look;
    return {};
}

std::string PresetDescription(const std::string& id)
{
    if (id == "cube") return "A block to build with. It rests on the ground.";
    if (id == "plane") return "A flat floor.";
    if (id == "camera") return "What the player sees through.";
    if (id == "light") return "Sunlight for the whole scene.";
    return {};
}

std::optional<KitItem> ReadSavedItem(const fs::path& folder, std::string& problem)
{
    const auto text = ReadText(folder / kItemFile);
    if (!text) { problem = folder.filename().string() + ": item.json is missing."; return std::nullopt; }
    Json json;
    try { json = Json::parse(*text); }
    catch (const Json::exception&) { problem = folder.filename().string() + ": item.json is not valid JSON."; return std::nullopt; }
    if (!json.is_object() || json.value("schemaVersion", 0) != 1 || !json.contains("objects") ||
        !json["objects"].is_array() || json["objects"].empty())
    {
        problem = folder.filename().string() + ": item.json is not a Saga part.";
        return std::nullopt;
    }
    KitItem item;
    item.section = KitSection::Mine;
    item.folder = folder;
    if (std::error_code error; fs::is_regular_file(folder / kKitItemPictureFile, error))
        item.picture = folder / kKitItemPictureFile;
    item.key = "mine/" + folder.stem().string();
    item.displayName = json.value("name", folder.stem().string());
    item.description = json.value("description", std::string{});
    for (const auto& object : json["objects"])
    {
        if (!object.is_object() || !object.contains("components") || !object["components"].is_array())
        {
            problem = folder.filename().string() + ": an object has no components.";
            return std::nullopt;
        }
        KitObject entry{object.value("name", item.displayName), object["components"].dump(), std::nullopt};
        if (object.contains("parent") && object["parent"].is_number_unsigned())
            entry.parent = object["parent"].get<std::size_t>();
        item.objects.push_back(std::move(entry));
    }
    if (json.contains("scripts") && json["scripts"].is_array())
        for (const auto& name : json["scripts"])
        {
            if (!name.is_string()) continue;
            const auto fileName = fs::path(name.get<std::string>()).filename().string();
            const auto source = ReadText(folder / kScriptFolder / fileName);
            if (!source)
            {
                problem = folder.filename().string() + ": " + fileName + " is missing.";
                return std::nullopt;
            }
            item.scripts.push_back({fileName, *source});
        }
    const auto failure = CheckPartContents(json, [&](const std::string& id)
    {
        auto model = ReadText(folder / kModelFolder / (id + ".asset.json"));
        if (!model || !MatchesModel(id, *model)) return false;
        item.models.push_back({id, std::move(*model)});
        return true;
    });
    if (!failure.empty())
    {
        problem = folder.filename().string() + ": " + failure;
        return std::nullopt;
    }
    if (json.contains("controls") && json["controls"].is_array())
        for (const auto& action : json["controls"])
            if (action.is_object() && action.contains("actionId")) item.controlActions.push_back(action.dump());
    if (json.contains("version") && json["version"].is_number_integer())
        item.version = std::max(1, json["version"].get<int>());
    return item;
}

} // namespace

std::vector<KitItem> SagaKitItems()
{
    std::vector<KitItem> items;
    for (const auto& piece : BuiltinGameplayPieces())
    {
        KitItem item;
        item.key = "saga/" + piece.id;
        item.displayName = piece.displayName;
        item.description = piece.description;
        item.tagline = Tagline(piece.id);
        item.iconRole = piece.id;
        item.objects.push_back({piece.displayName, piece.componentsJson, std::nullopt});
        item.scripts.push_back({piece.scriptFileName, piece.scriptSource});
        item.steeredWithMove = piece.steeredWithMove;
        item.look = Look(piece.id);
        if (piece.id == "lava") item.cardTint = {1.0f, 0.42f, 0.12f};
        items.push_back(std::move(item));
    }
    for (const auto& preset : BuiltinSceneObjectPresets())
    {
        // The Kit keeps its plain parts; the other kinds are in the Add menu.
        if (preset.id != "cube" && preset.id != "plane" && preset.id != "camera" && preset.id != "light")
            continue;
        KitItem item;
        item.key = "saga/object." + preset.id;
        item.displayName = preset.displayName;
        item.description = PresetDescription(preset.id);
        item.tagline = Tagline(preset.id);
        item.iconRole = preset.id;
        item.objects.push_back({preset.displayName, preset.componentsJson, std::nullopt});
        items.push_back(std::move(item));
    }
    for (const auto* list : {&KitLibraryParts(), &KitTemplates()})
        items.insert(items.end(), list->begin(), list->end());
    return items;
}

fs::path DefaultBackpackFolder()
{
#ifdef _WIN32
    if (const char* local = std::getenv("LOCALAPPDATA"); local && *local)
        return fs::path(local) / "Saga" / "Backpack";
#endif
    if (const char* data = std::getenv("XDG_DATA_HOME"); data && *data)
        return fs::path(data) / "Saga" / "Backpack";
    if (const char* home = std::getenv("HOME"); home && *home)
        return fs::path(home) / ".local" / "share" / "Saga" / "Backpack";
    return fs::temp_directory_path() / "Saga" / "Backpack";
}

std::vector<KitItem> LoadBackpack(const fs::path& folder, std::vector<std::string>* problems)
{
    std::vector<KitItem> items;
    std::error_code error;
    if (!fs::is_directory(folder, error)) return items;
    const auto readFrom = [&](const fs::path& place, const std::string& group)
    {
        std::error_code listError;
        for (const auto& entry : fs::directory_iterator(place, listError))
        {
            if (!entry.is_directory(listError) || entry.path().extension() != kItemExtension) continue;
            std::string problem;
            if (auto item = ReadSavedItem(entry.path(), problem))
            {
                if (!group.empty())
                {
                    item->subcategory = group;
                    item->key = "mine/" + group + "/" + entry.path().stem().string();
                }
                items.push_back(std::move(*item));
            }
            else if (problems) problems->push_back(problem);
        }
    };
    readFrom(folder, {});
    for (const auto& group : BackpackFolders(folder)) readFrom(folder / group, group);
    std::sort(items.begin(), items.end(), [](const KitItem& a, const KitItem& b)
        { return a.subcategory != b.subcategory ? a.subcategory < b.subcategory : a.displayName < b.displayName; });
    return items;
}

const CSharpSourceDocument* FindBehaviorSource(const EditorDocumentWorkspace& workspace,
                                               const std::string& behaviorModuleId)
{
    if (behaviorModuleId.empty()) return nullptr;
    const std::string marker = "SagaBehaviorModule(\"" + behaviorModuleId + "\")";
    for (const auto& script : workspace.Scripts())
        if (script->Text().find(marker) != std::string::npos) return script.get();
    for (const auto& script : workspace.Scripts())
    {
        const auto ids = BehaviorIdsDeclaredIn(script->Text());
        if (std::find(ids.begin(), ids.end(), behaviorModuleId) != ids.end()) return script.get();
    }
    for (const auto& script : workspace.Scripts())
        if (BehaviorIdFromClassName(script->Snapshot().canonicalSourcePath.stem().string()) == behaviorModuleId)
            return script.get();
    return nullptr;
}

float KitItemFootprint(const KitItem& item, bool twoDimensional)
{
    double widest = 0.0;
    for (const auto& object : item.objects)
    {
        if (object.parent) continue;
        Json components;
        try { components = Json::parse(object.componentsJson); }
        catch (const Json::exception&) { continue; }
        if (!components.is_array()) continue;
        for (const auto& component : components)
        {
            if (!component.is_object() || component.value("type", std::string{}) != "Transform") continue;
            const auto scale = component.find("scale");
            if (scale == component.end() || !scale->is_array() || scale->size() != 3) continue;
            if (!(*scale)[0].is_number() || !(*scale)[twoDimensional ? 1 : 2].is_number()) continue;
            widest = std::max({widest, std::abs((*scale)[0].get<double>()),
                               std::abs((*scale)[twoDimensional ? 1 : 2].get<double>())});
        }
    }
    if (!(widest > 0.0)) return 1.0f;
    return static_cast<float>(std::clamp(widest, 0.5, 8.0));
}

std::string MoveKitObject(const std::string& componentsJson, const KitPlacementAt& at)
{
    Json components;
    try { components = Json::parse(componentsJson); }
    catch (const Json::exception&) { return componentsJson; }
    if (!components.is_array()) return componentsJson;
    auto transform = std::find_if(components.begin(), components.end(), [](const Json& component)
    { return component.is_object() && component.value("type", std::string{}) == "Transform"; });
    if (transform == components.end())
    {
        components.insert(components.begin(), Json{{"type", "Transform"}, {"position", {0, 0, 0}},
                                                   {"rotation", {0, 0, 0, 1}}, {"scale", {1, 1, 1}}});
        transform = components.begin();
    }
    std::array<double, 3> position{0, 0, 0};
    if (const auto found = transform->find("position"); found != transform->end() && found->is_array() &&
        found->size() == 3)
        for (std::size_t axis = 0; axis < 3; ++axis) position[axis] = (*found)[axis].get<double>();
    for (std::size_t axis = 0; axis < 3; ++axis) position[axis] += at.position[axis];
    (*transform)["position"] = {position[0], position[1], position[2]};
    if (at.turnDegrees != 0.0f)
    {
        std::array<double, 4> r{0, 0, 0, 1}; // x, y, z, w
        if (const auto found = transform->find("rotation"); found != transform->end() && found->is_array() &&
            found->size() == 4)
            for (std::size_t part = 0; part < 4; ++part) r[part] = (*found)[part].get<double>();
        const double half = static_cast<double>(at.turnDegrees) * 3.14159265358979323846 / 360.0;
        // The turn: around the up axis (y) in 3D, around the axis out of the screen (z) in 2D.
        const double tx = 0.0;
        const double ty = at.twoDimensional ? 0.0 : std::sin(half);
        const double tz = at.twoDimensional ? std::sin(half) : 0.0;
        const double tw = std::cos(half);
        const std::array<double, 4> turned{
            tw * r[0] + tx * r[3] + ty * r[2] - tz * r[1],
            tw * r[1] - tx * r[2] + ty * r[3] + tz * r[0],
            tw * r[2] + tx * r[1] - ty * r[0] + tz * r[3],
            tw * r[3] - tx * r[0] - ty * r[1] - tz * r[2]};
        (*transform)["rotation"] = {turned[0], turned[1], turned[2], turned[3]};
    }
    return components.dump();
}

KitPlacement PlaceKitItem(EditorDocumentWorkspace& workspace, UndoRedoStack& journal,
                          const KitItem& item, std::optional<std::string> parent,
                          std::optional<KitPlacementAt> at)
{
    KitPlacement placement;
    auto* scene = workspace.ActiveScene();
    if (!scene) { placement.failure = "Open a scene first."; return placement; }
    if (item.objects.empty()) { placement.failure = item.displayName + " has no objects."; return placement; }
    if (parent && !scene->FindEntity(*parent)) parent.reset();
    Json tree = Json::array();
    for (const auto& object : item.objects)
    {
        Json entry = {{"name", object.name}};
        // Only the part's top objects move; the rest follow them.
        const auto components = at && !object.parent ? MoveKitObject(object.componentsJson, *at)
                                                      : object.componentsJson;
        try { entry["components"] = Json::parse(components); }
        catch (const Json::exception&) { placement.failure = item.displayName + " is damaged."; return placement; }
        if (object.parent) entry["parent"] = *object.parent;
        if (!object.kind.empty()) entry["kind"] = object.kind;
        if (!object.place.empty() && !object.parent) entry["place"] = object.place;
        tree.push_back(std::move(entry));
    }
    // A door to another scene, or the title screen, leads to one the project
    // has, so it works at once; the title screen shows the project's name.
    std::string doorNote;
    const bool titleScreen = item.key == kTitleScreenKey;
    if ((item.key == kSceneDoorKey || titleScreen) && !tree.empty() && tree[0]["components"].is_array())
    {
        std::string leadsTo;
        for (const auto& other : workspace.Scenes())
            if (other.get() != scene)
            {
                leadsTo = other->Snapshot().canonicalSourcePath.stem().string();
                break;
            }
        for (auto& component : tree[0]["components"])
            if (component.is_object() && component.value("type", std::string{}) == "BehaviorAttachment")
            {
                if (!component.contains("instanceConfiguration") || !component["instanceConfiguration"].is_object())
                    component["instanceConfiguration"] = Json::object();
                if (!leadsTo.empty()) component["instanceConfiguration"]["ToScene"] = leadsTo;
                if (titleScreen && workspace.Project() && !workspace.Project()->name.empty())
                    component["instanceConfiguration"]["Title"] = workspace.Project()->name;
            }
        if (titleScreen)
            doorNote = leadsTo.empty()
                ? " Put it in a scene of its own: add one with New Scene, move it there and make that "
                  "the start scene."
                : " Space goes to " + leadsTo + ". Make this scene the start scene so the game opens on it.";
        else
            doorNote = leadsTo.empty()
                ? " The project has one scene: add another with New Scene, then set To Scene to its name."
                : " It leads to " + leadsTo + "; change To Scene to lead elsewhere.";
    }
    // Include the first automatic Screen in this scene edit. A single
    // undo must remove it with the part, never a pre-existing Screen.
    const auto content = item.key == kGameScreenKey ? ScreenContent{} : ScreenFor(item);
    const auto screenId = BehaviorIdFromClassName(kScreenScript);
    const KitItem* screen = nullptr;
    if (content && ScreenObjectId(*scene, screenId).empty() &&
        std::none_of(tree.begin(), tree.end(), [&](const Json& entry)
        {
            for (const auto& component : entry.at("components"))
                if (component.is_object() && component.contains("behaviorModuleId") &&
                    component["behaviorModuleId"] == screenId) return true;
            return false;
        }))
    {
        screen = ScreenPart();
        if (!screen || screen->objects.size() != 1)
        {
            placement.failure = "The Kit has no Screen object.";
            return placement;
        }
        const auto& object = screen->objects.front();
        auto components = Json::parse(object.componentsJson, nullptr, false);
        if (!components.is_array())
        {
            placement.failure = "The Kit's Screen object is damaged.";
            return placement;
        }
        tree.push_back({{"name", object.name}, {"components", std::move(components)}, {"parent", nullptr}});
    }
    const auto revision = scene->Snapshot().inMemoryRevision;
    placement.failure = BringModels(workspace, item, [&]() -> std::string
    {
        for (const auto& script : item.scripts)
            if (!workspace.CreateOrOpenScript(script.fileName, script.source))
                return "Couldn't make " + script.fileName +
                    " in the project's script folder, so nothing was added.";
        if (screen)
            for (const auto& script : screen->scripts)
                if (!workspace.CreateOrOpenScript(script.fileName, script.source))
                    return "Couldn't create the Screen script, so nothing was added.";
        // Registration can synchronously notify other panels.
        if (workspace.ActiveScene() != scene || scene->Snapshot().inMemoryRevision != revision)
            return "The scene changed. Add the part again.";
        SceneDocumentTransaction edit(*scene, journal);
        placement.entityId = edit.CreateEntityTree(parent, tree.dump());
        if (!placement.entityId)
            return "Couldn't add " + item.displayName +
                " here. It may refer to objects this scene does not have.";
        return {};
    });
    if (!placement.failure.empty()) return placement;
    placement.note = item.description.empty() ? item.displayName + " added."
                                              : item.displayName + ": " + item.description;
    placement.note += ControlsNote(workspace, item);
    placement.note += doorNote;
    if (content)
    {
        const auto shown = ApplyScreenContent(workspace, journal, content, screen != nullptr, nullptr);
        if (!shown.empty()) placement.note += " " + shown;
    }
    return placement;
}

} // namespace SagaEditor
