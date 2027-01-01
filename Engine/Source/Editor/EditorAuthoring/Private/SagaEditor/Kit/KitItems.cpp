// SPDX-License-Identifier: MPL-2.0
/// @file KitItems.cpp
/// @brief Kit parts: the built-in ones, the saved ones and adding them.

#include "SagaEditor/Kit/KitItems.h"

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
namespace
{
using Json = nlohmann::json;
namespace fs = std::filesystem;

constexpr const char* kItemFile = "item.json";
constexpr const char* kScriptFolder = "scripts";
constexpr const char* kItemExtension = ".sagaitem";
constexpr const char* kModelFolder = "models";
constexpr const char* kVersionFolder = "versions";
constexpr const char* kBinFolder = ".bin";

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

/// A folder name a part can keep on every system: letters, digits,
/// spaces, - and _; anything else becomes _.
std::string FolderName(const std::string& name)
{
    std::string folder;
    for (const unsigned char c : name)
        folder += (std::isalnum(c) || c == ' ' || c == '-' || c == '_' || c >= 0x80)
            ? static_cast<char>(c) : '_';
    while (!folder.empty() && (folder.back() == ' ' || folder.back() == '.')) folder.pop_back();
    return folder;
}

std::optional<std::string> ReadText(const fs::path& path)
{
    std::ifstream file(path, std::ios::binary);
    if (!file) return std::nullopt;
    std::ostringstream text;
    text << file.rdbuf();
    return text.str();
}

bool WriteText(const fs::path& path, const std::string& text)
{
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    file << text;
    file.close();
    return static_cast<bool>(file);
}

// The packager checks geometry. Here the part, its source and the target
// registration must agree on which model the bytes belong to.
bool MatchesModelFields(const std::string& id, const Json& model)
{
    return model.is_object() && model.contains("assetId") && model["assetId"] == id &&
           model.contains("kind") && model["kind"] == "static-model" &&
           model.contains("geometry") && model["geometry"].is_object() &&
           model.contains("schemaVersion") && (model["schemaVersion"] == 1 ||
               (model["schemaVersion"] == 2 && model["geometry"].size() == 1 &&
                ((model["geometry"].contains("profile") && model["geometry"]["profile"].is_object()) ||
                 (model["geometry"].contains("paint") && model["geometry"]["paint"].is_object()) ||
                 (model["geometry"].contains("quadMesh") && model["geometry"]["quadMesh"].is_object()))));
}

bool MatchesModel(const std::string& id, const std::string& bytes)
{
    return MatchesModelFields(id, Json::parse(bytes, nullptr, false));
}

std::string CheckPartContents(Json& item, const auto& checkSource)
{
    if (!CoopLinks::Resolve(item.at("objects"))) return "A Co-op Door needs a plate from this part.";
    std::set<std::string> ids;
    if (item.contains("models"))
    {
        if (!item["models"].is_array()) return "Expected a list of models.";
        for (const auto& value : item["models"])
        {
            if (!value.is_string()) return "Expected a model id.";
            const auto& id = value.get_ref<const std::string&>();
            if (!EditorDocumentWorkspace::IsStaticModelId(id) || !ids.insert(id).second) return "Invalid or duplicate model id.";
            if (!checkSource(id)) return "Missing or mismatched model source for " + id + ".";
        }
    }
    // Project drawings and imported models must travel with the part.
    for (const auto& object : item.at("objects"))
    {
        if (!object.is_object() || !object.contains("components") || !object["components"].is_array())
            return "An object has no components.";
        for (const auto& component : object["components"])
        {
            if (!component.contains("type") || component["type"] != "MeshRenderer") continue;
            for (const auto* field : {"meshAssetId", "materialAssetId"})
            {
                if (!component.contains(field) || !component[field].is_string()) continue;
                const auto& ref = component[field].template get_ref<const std::string&>();
                const auto id = ref.substr(0, ref.rfind('.'));
                if (!ref.starts_with("drawing.") && !EditorDocumentWorkspace::IsImportedModelId(id)) continue;
                if (!ids.contains(id)) return "The part needs a source for " + id + ".";
            }
        }
    }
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

namespace
{
/// Adds the controls `item` reads to the project's controls file, and says
/// which keys were added: " W A S D and the arrow keys were added to the
/// project's controls." Empty when nothing was needed.
std::string ControlsNoteFor(EditorDocumentWorkspace& workspace, const KitItem& item, bool sayWhenMissing,
                            std::vector<std::string>& problems);

/// Puts the input actions a saved part carries into the project's
/// controls file when it lacks them. A key another action uses stays with
/// that action. The ids that were added. `problems` gets each carried
/// control that still won't work, in plain words.
std::vector<std::string> AddCarriedControls(EditorDocumentWorkspace& workspace, const KitItem& item,
                                            std::vector<std::string>& problems)
{
    std::vector<std::string> added;
    if (item.controlActions.empty() || !workspace.EnsureInputMap()) return added;
    const auto& maps = workspace.InputMaps();
    Json map = Json::parse(maps.front()->Text(), nullptr, false);
    if (!map.is_object() || !map.contains("actions") || !map["actions"].is_array()) return added;
    std::set<std::string> present;
    std::map<std::string, std::string> kinds;
    std::set<std::pair<std::string, std::string>> taken;
    for (const auto& action : map["actions"])
    {
        if (!action.is_object()) continue;
        present.insert(action.value("actionId", std::string{}));
        kinds[action.value("actionId", std::string{})] = action.value("valueType", std::string{"Button"});
        if (action.contains("bindings") && action["bindings"].is_array())
            for (const auto& binding : action["bindings"])
                if (binding.is_object())
                    taken.emplace(binding.value("device", std::string{}), binding.value("control", std::string{}));
    }
    for (const auto& text : item.controlActions)
    {
        auto action = Json::parse(text, nullptr, false);
        if (!action.is_object()) continue;
        const auto id = action.value("actionId", std::string{});
        if (id.empty()) continue;
        const auto kind = action.value("valueType", std::string{"Button"});
        if (present.contains(id))
        {
            // Same name, another kind: the part's code would read nothing.
            if (kinds[id] != kind) problems.push_back(ControlKindProblem(id, kinds[id], kind));
            continue;
        }
        if (action.contains("bindings") && action["bindings"].is_array())
        {
            Json kept = Json::array();
            for (const auto& binding : action["bindings"])
                if (binding.is_object() &&
                    taken.emplace(binding.value("device", std::string{}), binding.value("control", std::string{})).second)
                    kept.push_back(binding);
            action["bindings"] = std::move(kept);
        }
        // A direction with no key left would stop Play when the project is
        // built; a button with none just waits for one.
        const bool unbound = !action.contains("bindings") || !action["bindings"].is_array() ||
                             action["bindings"].empty();
        if (unbound)
        {
            problems.push_back("Every key \"" + id + "\" uses already belongs to another control, so "
                "this part can't use it yet. Give \"" + id + "\" a free key in the controls file.");
            if (kind != "Button") continue;
        }
        // A context that this project doesn't have would make the map invalid.
        action.erase("context");
        map["actions"].push_back(std::move(action));
        present.insert(id);
        added.push_back(id);
    }
    if (!added.empty() && !maps.front()->ReplaceText(map.dump(2) + "\n")) added.clear();
    return added;
}

/// Keeps the models a saved part carries in the project, once. Empty on
/// success, otherwise why one could not be kept.
std::string BringModels(EditorDocumentWorkspace& workspace, const KitItem& item,
                        const std::function<std::string()>& place = {})
{
    std::map<std::string, std::string_view> sources;
    for (const auto& model : item.models)
        if (!sources.emplace(model.id, model.assetJson).second)
            return "The part repeats the model " + model.id + ".";
    return workspace.RegisterStaticModels(sources, place);
}

std::string ControlsNote(EditorDocumentWorkspace& workspace, const KitItem& item, bool sayWhenMissing = true)
{
    std::vector<std::string> problems;
    std::string carried;
    for (const auto& id : AddCarriedControls(workspace, item, problems))
        carried += (carried.empty() ? "" : ", ") + id;
    if (!carried.empty()) carried = " Its controls (" + carried + ") were added to the project's controls.";
    std::string note = !item.steeredWithMove && item.controls.empty()
        ? carried : ControlsNoteFor(workspace, item, sayWhenMissing, problems) + carried;
    // What still won't work is said where the part was added, not first in Play.
    for (const auto& problem : problems) note += " " + problem;
    return note;
}

std::string ControlsNoteFor(EditorDocumentWorkspace& workspace, const KitItem& item, bool sayWhenMissing,
                            std::vector<std::string>& problems)
{
    std::vector<std::string> wanted;
    if (item.steeredWithMove) wanted.push_back("Move");
    wanted.insert(wanted.end(), item.controls.begin(), item.controls.end());
    if (wanted.empty()) return {};
    std::string problem;
    if (!workspace.EnsureInputMap(&problem))
        return sayWhenMissing ? " It can't be steered yet: " + problem : "";
    const auto& maps = workspace.InputMaps();
    std::vector<std::string> added;
    const auto updated = InputMapWithActions(maps.front()->Text(), wanted, &added, &problems);
    if (!updated || !maps.front()->ReplaceText(*updated)) return {};
    std::vector<std::string> phrases;
    for (const auto& id : added)
    {
        if (id == "Move") phrases.push_back(added.size() == 1 ? "W A S D and the arrow keys" : "W A S D and the arrow keys to move");
        else if (id == "Jump") phrases.push_back("Space to jump");
        else if (id == "Look") phrases.push_back("the mouse to look around");
        else if (id == "Use") phrases.push_back("E to use");
        else if (id == "Restart") phrases.push_back("R to start again");
    }
    std::string list;
    for (std::size_t index = 0; index < phrases.size(); ++index)
    {
        if (index > 0) list += index + 1 == phrases.size() ? " and " : ", ";
        list += phrases[index];
    }
    return " " + list + (phrases.size() == 1 && added.front() != "Move" ? " was" : " were") +
           " added to the project's controls.";
}

/// The game numbers the Kit's parts keep, and how the screen names them.
struct ScreenNumber
{
    const char* key;
    const char* label;
};
constexpr ScreenNumber kScreenNumbers[] = {
    {"coins", "Coins"}, {"lives", "Lives"}, {"time.left", "Time"}, {"keys", "Keys"},
};

constexpr const char* kSaidKey = "saga.say";
constexpr const char* kScreenScript = "GameScreen";

std::string ScreenObjectId(const SceneDocument& scene, const std::string& behaviorId)
{
    const auto quoted = "\"" + behaviorId + "\"";
    for (const auto& entity : scene.Entities())
        for (const auto& component : entity.components)
            if (component.type == "BehaviorAttachment" && component.canonicalProperties.find(quoted) != std::string::npos)
                return entity.entityId;
    return {};
}

/// A behavior's calls to the UI package: Ui.Something( with no name part before Ui.
const std::regex& UiCall()
{
    static const std::regex call(R"re((^|[^A-Za-z0-9_.])Ui\.[A-Za-z]+\()re");
    return call;
}

/// The controls a behavior shows a button for, as Ui.ShowButton("Jump") names them.
const std::regex& UiButtonCall()
{
    static const std::regex call(R"re((^|[^A-Za-z0-9_.])Ui\.ShowButton\(\s*"([A-Za-z0-9_.\- ]+)"\s*\))re");
    return call;
}

struct ScreenContent
{
    bool says = false;
    std::vector<const ScreenNumber*> numbers;
    /// The UI package's blocks show on its own screen, drawn by the Screen object.
    bool ui = false;
    std::vector<std::string> buttons; ///< Controls a behavior shows a button for.
    explicit operator bool() const { return says || !numbers.empty() || ui; }
};

ScreenContent ScreenFor(const KitItem& item)
{
    if (item.section == KitSection::Mine) return {};
    ScreenContent result;
    result.says = item.key == kGameScreenKey;
    for (const auto& script : item.scripts)
    {
        if (script.source.find("Say(") != std::string::npos) result.says = true;
        for (const auto& number : kScreenNumbers)
            if (script.source.find(std::string("\"") + number.key + "\"") != std::string::npos &&
                std::find(result.numbers.begin(), result.numbers.end(), &number) == result.numbers.end())
                result.numbers.push_back(&number);
        if (!std::regex_search(script.source, UiCall())) continue;
        result.ui = true;
        for (std::sregex_iterator match(script.source.begin(), script.source.end(), UiButtonCall()), end;
             match != end; ++match)
            if (std::find(result.buttons.begin(), result.buttons.end(), (*match)[2].str()) == result.buttons.end())
                result.buttons.push_back((*match)[2].str());
    }
    // The UI package's message shows where say does.
    if (result.ui) result.says = true;
    return result;
}

const KitItem* ScreenPart()
{
    const auto& parts = KitLibraryParts();
    const auto screen = std::find_if(parts.begin(), parts.end(),
        [](const KitItem& part) { return part.key == kGameScreenKey; });
    return screen == parts.end() ? nullptr : &*screen;
}

std::string ApplyScreenContent(EditorDocumentWorkspace& workspace, UndoRedoStack& journal,
                               const ScreenContent& content, bool added, std::string* failure);
} // namespace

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

namespace
{
CSharpSourceDocument* FindScript(EditorDocumentWorkspace& workspace, std::string_view stem)
{
    for (const auto& script : workspace.Scripts())
        if (script->Snapshot().canonicalSourcePath.stem().string() == stem) return script.get();
    return nullptr;
}

/// The line the Screen writes a number with, every frame.
std::string NumberLine(const std::string& key)
{
    return "Screen.Number(\"" + key + "\", (int)MathF.Ceiling(Shared.Get(\"" + key + "\")));";
}

/// Adds the line under the one that writes what the game says. False when
/// the script no longer has that line, so it was changed by hand.
bool AddNumberLine(CSharpSourceDocument& script, const std::string& key)
{
    const auto line = NumberLine(key);
    const auto& text = script.Text();
    if (text.find("Screen.Number(\"" + key + "\"") != std::string::npos) return true;
    const std::string said = std::string("Screen.Text(\"") + kSaidKey + "\", Said);";
    const auto at = text.find(said);
    if (at == std::string::npos) return false;
    const auto lineStart = text.rfind('\n', at) + 1;
    const auto indent = text.substr(lineStart, at - lineStart);
    // After the numbers already there, so they show in the order they came.
    auto end = text.find('\n', at);
    while (end != std::string::npos && text.compare(end + 1, indent.size() + 14, indent + "Screen.Number(") == 0)
        end = text.find('\n', end + 1);
    if (end == std::string::npos) return false;
    auto next = text;
    next.insert(end + 1, indent + line + "\n");
    return script.ReplaceText(std::move(next)) && script.Save() == DocumentSaveStatus::Saved;
}

/// The line the Screen draws the UI package's blocks with, every frame.
constexpr const char* kUiLine = "Ui.ShowHere();";

/// Adds the UI package's line under the Screen's numbers. False when the
/// script no longer has the line that writes what the game says.
bool AddUiLine(CSharpSourceDocument& script)
{
    const auto& text = script.Text();
    if (text.find(kUiLine) != std::string::npos) return true;
    const std::string said = std::string("Screen.Text(\"") + kSaidKey + "\", Said);";
    const auto at = text.find(said);
    if (at == std::string::npos) return false;
    const auto lineStart = text.rfind('\n', at) + 1;
    const auto indent = text.substr(lineStart, at - lineStart);
    auto end = text.find('\n', at);
    while (end != std::string::npos && text.compare(end + 1, indent.size() + 14, indent + "Screen.Number(") == 0)
        end = text.find('\n', end + 1);
    if (end == std::string::npos) return false;
    auto next = text;
    next.insert(end + 1, indent + kUiLine + "\n");
    return script.ReplaceText(std::move(next)) && script.Save() == DocumentSaveStatus::Saved;
}

/// True when the project's controls have a button by that name with a key,
/// which the screen's button shows, such as "Space: Jump".
bool IsButtonControl(EditorDocumentWorkspace& workspace, const std::string& control)
{
    const auto& maps = workspace.InputMaps();
    if (maps.empty()) return false;
    const auto map = Json::parse(maps.front()->Text(), nullptr, false);
    if (!map.is_object() || !map.contains("actions") || !map["actions"].is_array()) return false;
    for (const auto& action : map["actions"])
        if (action.is_object() && action.value("actionId", std::string{}) == control)
            return action.value("valueType", std::string{"Button"}) == "Button" && action.contains("bindings") &&
                action["bindings"].is_array() && !action["bindings"].empty();
    return false;
}

std::string ApplyScreenContent(EditorDocumentWorkspace& workspace, UndoRedoStack& journal,
                               const ScreenContent& content, bool added, std::string* failure)
{
    const auto fail = [failure](std::string why)
    {
        if (failure) *failure = std::move(why);
        return std::string{};
    };
    auto* scene = workspace.ActiveScene();
    if (!scene || !workspace.Project()) return fail("Open a scene first.");

    const auto behaviorId = BehaviorIdFromClassName(kScreenScript);
    auto entityId = ScreenObjectId(*scene, behaviorId);
    if (entityId.empty())
    {
        const auto* screen = ScreenPart();
        if (!screen) return fail("The Kit has no Screen object.");
        const auto placed = PlaceKitItem(workspace, journal, *screen, std::nullopt);
        if (!placed.entityId) return fail(placed.failure);
        entityId = *placed.entityId;
        added = true;
    }
    auto* script = FindScript(workspace, kScreenScript);
    if (!script) return fail("The Screen's script could not be opened.");

    const fs::path root = workspace.Project()->rootPath;
    const ValuesPanelSwitch panel{behaviorId, entityId};
    std::vector<std::string> shown;
    std::string problem;
    if (auto why = WatchValue(root, {behaviorId, entityId, kSaidKey, "", "String", kValuesPanelSaying}, panel);
        !why.empty())
        problem = why;
    for (const auto* number : content.numbers)
    {
        if (!AddNumberLine(*script, number->key))
        {
            problem = "GameScreen.cs was changed by hand, so Saga left it as it is.";
            continue;
        }
        if (auto why = WatchValue(root, {behaviorId, entityId, number->key, number->label, "Int32"}, panel);
            !why.empty())
        {
            problem = why;
            continue;
        }
        shown.push_back(number->label);
    }
    bool uiShown = false;
    if (content.ui)
    {
        if (!AddUiLine(*script)) problem = "GameScreen.cs was changed by hand, so Saga left it as it is.";
        else
        {
            std::vector<std::string> kept;
            for (const auto& control : content.buttons)
            {
                if (IsButtonControl(workspace, control)) kept.push_back(control);
                else
                    problem = "The project's controls have no button named \"" + control +
                        "\" with a key, so it has no button on the screen. Add it to the controls first.";
            }
            if (auto why = ShowUiScreen(root, {behaviorId, entityId, kept}); !why.empty()) problem = why;
            else uiShown = true;
        }
    }
    // The screen file and the project file were written beside the editor:
    // read the project file again, or a later change to it would drop them.
    if (auto* project = workspace.ProjectSource(); project && !project->Snapshot().dirty) (void)project->Reload();
    if (!problem.empty()) (void)fail(problem);

    std::string note;
    if (!shown.empty())
    {
        note = "The game screen shows its ";
        for (std::size_t i = 0; i < shown.size(); ++i)
        {
            if (i > 0) note += i + 1 == shown.size() ? " and " : ", ";
            auto word = shown[i];
            word[0] = static_cast<char>(std::tolower(static_cast<unsigned char>(word[0])));
            note += word;
        }
        note += ".";
    }
    if (uiShown) note += std::string(note.empty() ? "" : " ") + "The UI package's blocks show on the game screen.";
    if (added) note += std::string(note.empty() ? "" : " ") + "A Screen object was added for what the game shows.";
    return note;
}
} // namespace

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

namespace
{
constexpr const char* kPartFileFormat = "saga-part";

std::string Base64Encode(const std::string& bytes)
{
    static constexpr char kDigits[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string text;
    text.reserve((bytes.size() + 2) / 3 * 4);
    for (std::size_t at = 0; at < bytes.size(); at += 3)
    {
        const auto byte = [&](std::size_t offset)
        { return at + offset < bytes.size() ? static_cast<unsigned char>(bytes[at + offset]) : 0u; };
        const unsigned value = (byte(0) << 16) | (byte(1) << 8) | byte(2);
        text += kDigits[(value >> 18) & 63];
        text += kDigits[(value >> 12) & 63];
        text += at + 1 < bytes.size() ? kDigits[(value >> 6) & 63] : '=';
        text += at + 2 < bytes.size() ? kDigits[value & 63] : '=';
    }
    return text;
}

std::optional<std::string> Base64Decode(const std::string& text)
{
    std::string bytes;
    unsigned value = 0;
    int bits = -8;
    for (const char c : text)
    {
        int digit;
        if (c >= 'A' && c <= 'Z') digit = c - 'A';
        else if (c >= 'a' && c <= 'z') digit = c - 'a' + 26;
        else if (c >= '0' && c <= '9') digit = c - '0' + 52;
        else if (c == '+') digit = 62;
        else if (c == '/') digit = 63;
        else if (c == '=') break;
        else return std::nullopt;
        value = (value << 6) | static_cast<unsigned>(digit);
        bits += 6;
        if (bits >= 0)
        {
            bytes.push_back(static_cast<char>((value >> bits) & 0xFF));
            bits -= 8;
        }
    }
    return bytes;
}

/// The input actions `source` reads by name: Input.Vector("Move"),
/// Input.IsPressed("Jump")... and the Move and Jump that WalkWithInput reads.
std::set<std::string> ActionsReadBy(const std::string& source)
{
    std::set<std::string> actions;
    static const std::regex call(
        R"re(Input\s*\.\s*(?:Vector|IsPressed|IsHeld|IsReleased|Value|TryGetVector|TryGetValue)\s*\(\s*"([^"]+)")re");
    for (auto it = std::sregex_iterator(source.begin(), source.end(), call); it != std::sregex_iterator(); ++it)
        actions.insert((*it)[1].str());
    if (source.find("WalkWithInput(") != std::string::npos)
    {
        actions.insert("Move");
        actions.insert("Jump");
    }
    return actions;
}

/// A name for a folder or a part, as it may stand in a path.
std::string CleanFolder(const std::string& name)
{
    auto clean = FolderName(name);
    while (!clean.empty() && (clean.front() == '.' || clean.front() == ' ')) clean.erase(clean.begin());
    return clean;
}

bool CopyFolder(const fs::path& from, const fs::path& to)
{
    std::error_code error;
    fs::create_directories(to, error);
    fs::copy(from, to, fs::copy_options::recursive | fs::copy_options::overwrite_existing, error);
    return !error;
}

/// Keeps what a part folder holds now as its next version.
std::string KeepVersion(const fs::path& target)
{
    std::error_code error;
    const auto item = ReadText(target / kItemFile);
    if (!item) return {};
    const auto json = Json::parse(*item, nullptr, false);
    const int version = json.is_object() ? std::max(1, json.value("version", 1)) : 1;
    const auto kept = target / kVersionFolder / std::to_string(version);
    fs::remove_all(kept, error);
    fs::create_directories(kept, error);
    for (const auto& entry : fs::directory_iterator(target, error))
    {
        if (entry.path().filename() == kVersionFolder) continue;
        fs::copy(entry.path(), kept / entry.path().filename(), fs::copy_options::recursive, error);
        if (error) return "Couldn't keep the earlier version of " + target.stem().string() + ".";
    }
    return {};
}

/// Clears a part folder for new contents, keeping its versions.
void ClearPartFolder(const fs::path& target)
{
    std::error_code error;
    for (const auto& entry : fs::directory_iterator(target, error))
        if (entry.path().filename() != kVersionFolder) fs::remove_all(entry.path(), error);
}
} // namespace

std::string SaveToBackpack(const EditorDocumentWorkspace& workspace, const std::string& entityId,
                           const std::string& name, const fs::path& folder)
{
    return SaveToBackpack(workspace, entityId, KitSaveOptions{name, {}, {}}, folder);
}

std::string SaveToBackpack(const EditorDocumentWorkspace& workspace, const std::string& entityId,
                           const KitSaveOptions& options, const fs::path& backpack, bool keepVersion,
                           fs::path* saved)
{
    return SaveSelectionToBackpack(workspace, {entityId}, options, backpack, keepVersion, saved);
}

std::string SaveSelectionToBackpack(const EditorDocumentWorkspace& workspace,
    const std::vector<std::string>& entityIds, const KitSaveOptions& options,
    const fs::path& backpack, bool keepVersion, fs::path* saved)
{
    const auto* scene = workspace.ActiveScene();
    if (!scene || entityIds.empty()) return "Select an object in the scene first.";
    const auto folderName = FolderName(options.name);
    if (folderName.empty()) return "The name needs at least one letter.";
    const auto group = CleanFolder(options.folder);
    if (!options.folder.empty() && group.empty()) return "The folder name needs at least one letter.";

    // A selection gets one movable root. Its children share a coordinate
    // system, so translation preserves their spacing and local transforms.
    const bool grouped = entityIds.size() > 1;
    const std::size_t offset = grouped ? 1 : 0;
    std::vector<const SceneEntityReadModel*> order;
    std::map<std::string, std::size_t> place;
    std::array<double, 3> anchor{};
    for (const auto& id : entityIds)
    {
        const auto* entity = scene->FindEntity(id);
        if (!entity || !place.emplace(id, order.size() + offset).second)
            return "The selection changed. Select the objects again.";
        if (grouped)
        {
            if (!entity->transform || entity->place != "World" ||
                (!order.empty() && entity->parentEntityId != order.front()->parentEntityId))
                return "Select objects at the same level in the World, or save their parent.";
            const auto& t = *entity->transform;
            anchor[0] += t.position[0] / static_cast<double>(entityIds.size());
            anchor[2] += t.position[2] / static_cast<double>(entityIds.size());
            const auto bottom = t.position[1] - std::abs(t.scale[1]) * 0.5;
            if (order.empty() || bottom < anchor[1]) anchor[1] = bottom;
        }
        order.push_back(entity);
    }
    for (std::size_t next = 0; next < order.size(); ++next)
        for (const auto& entity : scene->Entities())
            if (entity.parentEntityId == order[next]->entityId && !place.contains(entity.entityId))
            {
                place.emplace(entity.entityId, order.size() + offset);
                order.push_back(&entity);
            }

    Json objects = Json::array();
    if (grouped)
    {
        const Json transform = {{"type", "Transform"}, {"position", {0, 0, 0}},
                                {"rotation", {0, 0, 0, 1}}, {"scale", {1, 1, 1}}};
        objects.push_back({{"name", options.name}, {"components", Json::array({transform})}});
    }
    std::map<std::string, const CSharpSourceDocument*> scripts;
    std::set<std::string> modelIds;
    for (std::size_t index = 0; index < order.size(); ++index)
    {
        const auto& entity = *order[index];
        Json components = Json::array();
        for (const auto& component : entity.components)
        {
            Json value;
            try { value = Json::parse(component.canonicalProperties); }
            catch (const Json::exception&) { return entity.name + " has a component Saga can't read."; }
            if (component.type == "BehaviorAttachment")
            {
                if (auto* own = CoopLinks::DoorSettings(value))
                {
                    for (const auto* key : CoopLinks::Fields)
                    {
                        auto field = own->find(key);
                        if (field == own->end() || *field == "") continue;
                        if (!field->is_string()) return entity.name + " has an invalid plate link.";
                        const auto id = field->get<std::string>();
                        const auto found = place.find(id);
                        if (found == place.end())
                        {
                            const auto* target = scene->FindEntity(id);
                            if (!target) return entity.name + " is missing plate " + id + ". Reconnect it in Inspector.";
                            return "Select " + target->name + " (" + id + ") with " + entity.name +
                                   " to keep the plate connected in My Kit.";
                        }
                        *field = Json{{"kitObject", found->second}};
                    }
                }
                // The behavior's name is kept; the object part becomes a
                // placeholder, so every copy gets its own attachment.
                auto attachment = value.value("attachmentId", std::string{});
                const auto own = "attachment://" + entity.entityId + "/";
                if (attachment.rfind(own, 0) == 0)
                    value["attachmentId"] = "attachment://{entity}/" + attachment.substr(own.size());
                const auto module = value.value("behaviorModuleId", std::string{});
                if (const auto* source = FindBehaviorSource(workspace, module))
                    scripts.emplace(source->Snapshot().canonicalSourcePath.filename().string(), source);
            }
            else if (component.type == "MeshRenderer")
            {
                const auto mesh = value.value("meshAssetId", std::string{});
                if (mesh.size() > 5 && mesh.ends_with(".mesh")) modelIds.insert(mesh.substr(0, mesh.size() - 5));
                const auto material = value.value("materialAssetId", std::string{});
                if (material.ends_with(".material")) modelIds.insert(material.substr(0, material.size() - 9));
            }
            else if (grouped && index < entityIds.size() && component.type == "Transform")
            {
                auto position = entity.transform->position;
                for (std::size_t axis = 0; axis < position.size(); ++axis) position[axis] -= anchor[axis];
                value["position"] = position;
            }
            components.push_back(std::move(value));
        }
        Json object = {{"name", entity.name}, {"components", std::move(components)}};
        if (index >= entityIds.size()) object["parent"] = place.at(*entity.parentEntityId);
        else if (grouped) object["parent"] = 0;
        objects.push_back(std::move(object));
    }

    if (!CoopLinks::Resolve(objects))
        return "Reconnect the Co-op Door to a Co-op Plate before saving.";

    // The project's own models it wears go with it, textures included.
    std::map<std::string, std::string> models;
    if (const auto* project = workspace.ProjectSource(); project && workspace.Project())
    {
        const auto manifest = Json::parse(project->Text(), nullptr, false);
        if (manifest.is_object() && manifest.contains("assets") && manifest["assets"].is_array())
            for (const auto& asset : manifest["assets"])
            {
                if (!asset.is_object() || asset.value("kind", std::string{}) != "static-model") continue;
                const auto id = asset.value("id", std::string{});
                if (!modelIds.contains(id)) continue;
                const auto file = fs::path(workspace.Project()->rootPath) / asset.value("path", std::string{});
                auto text = ReadText(file);
                if (!EditorDocumentWorkspace::IsStaticModelId(id) || !text || !MatchesModel(id, *text))
                    return "Missing or mismatched model source for " + id + ".";
                if (!models.emplace(id, std::move(*text)).second)
                    return "The project repeats the model " + id + ".";
            }
    }
    for (const auto& id : modelIds)
        if ((id.starts_with("drawing.") || EditorDocumentWorkspace::IsImportedModelId(id)) && !models.contains(id))
            return "The part needs a source for " + id + ".";
    // The controls its C# reads, as the project defines them.
    std::set<std::string> read;
    for (const auto& [fileName, source] : scripts)
        for (const auto& action : ActionsReadBy(source->Text())) read.insert(action);
    Json controls = Json::array();
    if (!read.empty() && !workspace.InputMaps().empty())
    {
        const auto map = Json::parse(workspace.InputMaps().front()->Text(), nullptr, false);
        if (map.is_object() && map.contains("actions") && map["actions"].is_array())
            for (const auto& action : map["actions"])
                if (action.is_object() && read.contains(action.value("actionId", std::string{})))
                    controls.push_back(action);
    }

    const auto parentFolder = group.empty() ? backpack : backpack / group;
    const auto target = parentFolder / (folderName + kItemExtension);
    std::error_code error;
    int version = 1;
    if (fs::is_directory(target, error))
    {
        if (keepVersion)
        {
            if (auto problem = KeepVersion(target); !problem.empty()) return problem;
            const auto old = Json::parse(ReadText(target / kItemFile).value_or("{}"), nullptr, false);
            version = (old.is_object() ? std::max(1, old.value("version", 1)) : 1) + 1;
            ClearPartFolder(target);
        }
        else fs::remove_all(target, error);
    }
    Json item = {{"schemaVersion", 1}, {"name", options.name}, {"description", options.description},
                 {"objects", std::move(objects)}, {"scripts", Json::array()}, {"version", version}};
    for (const auto& [fileName, source] : scripts) item["scripts"].push_back(fileName);
    if (!models.empty())
    {
        item["models"] = Json::array();
        for (const auto& [id, text] : models) item["models"].push_back(id);
    }
    if (!controls.empty()) item["controls"] = std::move(controls);

    fs::create_directories(target / kScriptFolder, error);
    if (error) return "Couldn't make the folder " + target.string() + ".";
    for (const auto& [fileName, source] : scripts)
        if (!WriteText(target / kScriptFolder / fileName, source->Text()))
            return "Couldn't write " + fileName + " into " + target.string() + ".";
    if (!models.empty()) fs::create_directories(target / kModelFolder, error);
    for (const auto& [id, text] : models)
        if (!WriteText(target / kModelFolder / (id + ".asset.json"), text))
            return "Couldn't write the " + id + " model into " + target.string() + ".";
    if (!WriteText(target / kItemFile, item.dump(2) + "\n"))
        return "Couldn't write " + (target / kItemFile).string() + ".";
    if (saved) *saved = target;
    return {};
}

std::vector<std::string> BackpackFolders(const fs::path& backpack)
{
    std::vector<std::string> folders;
    std::error_code error;
    for (const auto& entry : fs::directory_iterator(backpack, error))
    {
        const auto name = entry.path().filename().string();
        if (!entry.is_directory(error) || name.empty() || name.front() == '.' ||
            entry.path().extension() == kItemExtension) continue;
        folders.push_back(name);
    }
    std::sort(folders.begin(), folders.end());
    return folders;
}

std::string ChangeSavedPart(const KitItem& part, const KitSaveOptions& to, const fs::path& backpack, fs::path* moved)
{
    if (part.folder.empty()) return part.displayName + " is not in My Kit.";
    const auto folderName = FolderName(to.name);
    if (folderName.empty()) return "The name needs at least one letter.";
    const auto group = CleanFolder(to.folder);
    if (!to.folder.empty() && group.empty()) return "The folder name needs at least one letter.";
    const auto target = (group.empty() ? backpack : backpack / group) / (folderName + kItemExtension);
    std::error_code error;
    if (fs::equivalent(target, part.folder, error) == false && fs::exists(target, error))
        return "My Kit already has " + to.name + (group.empty() ? "." : " in " + group + ".");
    const auto text = ReadText(part.folder / kItemFile);
    if (!text) return part.displayName + " can't be read.";
    auto item = Json::parse(*text, nullptr, false);
    if (!item.is_object()) return part.displayName + " can't be read.";
    item["name"] = to.name;
    item["description"] = to.description;
    if (!WriteText(part.folder / kItemFile, item.dump(2) + "\n")) return "Couldn't change " + part.displayName + ".";
    if (target != part.folder)
    {
        fs::create_directories(target.parent_path(), error);
        fs::rename(part.folder, target, error);
        if (error) return "Couldn't move " + part.displayName + ": " + error.message();
    }
    if (moved) *moved = target;
    return {};
}

fs::path DeleteSavedPart(const KitItem& part, const fs::path& backpack, std::string* problem)
{
    std::error_code error;
    if (part.folder.empty() || !fs::is_directory(part.folder, error))
    {
        if (problem) *problem = part.displayName + " is not in My Kit.";
        return {};
    }
    const auto stamp = std::to_string(std::chrono::system_clock::now().time_since_epoch().count());
    const auto group = part.folder.parent_path() == backpack ? std::string{} : part.folder.parent_path().filename().string();
    const auto bin = backpack / kBinFolder / stamp;
    fs::create_directories(bin, error);
    const auto binned = bin / part.folder.filename();
    fs::rename(part.folder, binned, error);
    if (error)
    {
        if (problem) *problem = "Couldn't delete " + part.displayName + ": " + error.message();
        return {};
    }
    (void)WriteText(bin / "from.txt", group);
    // The bin keeps the last few.
    std::vector<fs::path> old;
    for (const auto& entry : fs::directory_iterator(backpack / kBinFolder, error))
        if (entry.is_directory(error)) old.push_back(entry.path());
    std::sort(old.begin(), old.end());
    while (old.size() > 10)
    {
        fs::remove_all(old.front(), error);
        old.erase(old.begin());
    }
    return binned;
}

std::string RestoreSavedPart(const fs::path& binned, const fs::path& backpack)
{
    std::error_code error;
    if (binned.empty() || !fs::is_directory(binned, error)) return "That part is no longer in the bin.";
    const auto group = ReadText(binned.parent_path() / "from.txt").value_or("");
    const auto target = (group.empty() ? backpack : backpack / group) / binned.filename();
    if (fs::exists(target, error)) return "My Kit already has a part called " + target.stem().string() + ".";
    fs::create_directories(target.parent_path(), error);
    fs::rename(binned, target, error);
    if (error) return "Couldn't bring it back: " + error.message();
    fs::remove_all(binned.parent_path(), error);
    return {};
}

std::vector<int> SavedVersions(const KitItem& part)
{
    std::vector<int> versions;
    std::error_code error;
    for (const auto& entry : fs::directory_iterator(part.folder / kVersionFolder, error))
    {
        const auto name = entry.path().filename().string();
        if (entry.is_directory(error) && !name.empty() &&
            std::all_of(name.begin(), name.end(), [](unsigned char c) { return std::isdigit(c); }) &&
            fs::is_regular_file(entry.path() / kItemFile, error))
            versions.push_back(std::stoi(name));
    }
    std::sort(versions.rbegin(), versions.rend());
    return versions;
}

std::string RestoreSavedVersion(const KitItem& part, int version)
{
    std::error_code error;
    const auto kept = part.folder / kVersionFolder / std::to_string(version);
    if (!fs::is_regular_file(kept / kItemFile, error)) return "That version is not kept.";
    // The current one becomes a version too, so the step can be taken back.
    if (auto problem = KeepVersion(part.folder); !problem.empty()) return problem;
    const auto scratch = part.folder.parent_path() / (part.folder.filename().string() + ".restoring");
    fs::remove_all(scratch, error);
    if (!CopyFolder(kept, scratch)) return "Couldn't read that version.";
    ClearPartFolder(part.folder);
    for (const auto& entry : fs::directory_iterator(scratch, error))
        fs::rename(entry.path(), part.folder / entry.path().filename(), error);
    fs::remove_all(scratch, error);
    // The restored one is the newest now.
    const auto text = ReadText(part.folder / kItemFile);
    auto item = Json::parse(text.value_or("{}"), nullptr, false);
    if (item.is_object())
    {
        const auto versions = SavedVersions(part);
        item["version"] = (versions.empty() ? 0 : versions.front()) + 1;
        (void)WriteText(part.folder / kItemFile, item.dump(2) + "\n");
    }
    return {};
}

std::string ExportSavedPart(const KitItem& part, const fs::path& file)
{
    const auto text = ReadText(part.folder / kItemFile);
    if (part.folder.empty() || !text) return part.displayName + " is not in My Kit.";
    auto item = Json::parse(*text, nullptr, false);
    if (!item.is_object()) return part.displayName + " can't be read.";
    Json bundle = {{"format", kPartFileFormat}, {"schemaVersion", 1}, {"item", item},
                   {"scripts", Json::object()}, {"models", Json::object()}};
    for (const auto& script : part.scripts) bundle["scripts"][script.fileName] = script.source;
    if (!item.contains("objects") || !item["objects"].is_array()) return "The part has no objects.";
    const auto failure = CheckPartContents(item, [&](const std::string& id)
    {
        auto model = ReadText(part.folder / kModelFolder / (id + ".asset.json"));
        if (!model || !MatchesModel(id, *model)) return false;
        bundle["models"][id] = std::move(*model);
        return true;
    });
    if (!failure.empty()) return failure;
    if (const auto picture = ReadText(part.folder / kKitItemPictureFile)) bundle["picture"] = Base64Encode(*picture);
    if (!WriteText(file, bundle.dump() + "\n")) return "Couldn't write " + file.string() + ".";
    return {};
}

namespace
{
std::string StorePartBundle(const Json& bundle, const fs::path& file, const fs::path& backpack,
                            const std::string& folder, std::string* imported)
{
    auto item = bundle["item"];
    if (!item.contains("objects") || !item["objects"].is_array() || item["objects"].empty())
        return file.filename().string() + " has no objects.";
    // Validate the complete inventory before creating even the destination folder.
    const auto models = bundle.find("models");
    if (models != bundle.end() && !models->is_object()) return "Expected a set of model sources.";
    const auto failure = CheckPartContents(item, [&](const std::string& id)
    {
        return models != bundle.end() && models->contains(id) && models->at(id).is_string() &&
               MatchesModel(id, models->at(id).get_ref<const std::string&>());
    });
    if (!failure.empty()) return failure;
    if (models != bundle.end() && models->size() != (item.contains("models") ? item["models"].size() : 0))
        return "The file contains a model the part does not list.";
    const auto base = item.value("name", file.stem().string());
    const auto group = CleanFolder(folder);
    const auto parent = group.empty() ? backpack : backpack / group;
    // Beside a part of the same name anywhere in My Kit, not over it.
    std::set<std::string> taken;
    for (const auto& part : LoadBackpack(backpack)) taken.insert(part.displayName);
    std::string name = base;
    std::error_code error;
    for (int number = 2; taken.contains(name) || fs::exists(parent / (FolderName(name) + kItemExtension), error);
         ++number)
        name = base + " " + std::to_string(number);
    if (FolderName(name).empty()) return file.filename().string() + " has no name.";
    item["name"] = name;
    item["version"] = 1;
    const auto target = parent / (FolderName(name) + kItemExtension);
    fs::create_directories(target / kScriptFolder, error);
    if (error) return "Couldn't make the folder " + target.string() + ".";
    // Only plain file names come in, so nothing lands outside the part.
    item["scripts"] = Json::array();
    if (bundle.contains("scripts") && bundle["scripts"].is_object())
        for (const auto& [fileName, source] : bundle["scripts"].items())
        {
            const auto clean = fs::path(fileName).filename().string();
            if (clean.empty() || clean != fileName || !source.is_string() || !clean.ends_with(".cs")) continue;
            if (!WriteText(target / kScriptFolder / clean, source.get<std::string>())) return "Couldn't write " + clean + ".";
            item["scripts"].push_back(clean);
        }
    if (models != bundle.end() && !models->empty())
    {
        fs::create_directories(target / kModelFolder, error);
        if (error) return "Couldn't create the model folder.";
        for (const auto& [id, model] : models->items())
            if (!WriteText(target / kModelFolder / (id + ".asset.json"), model.get_ref<const std::string&>()))
                return "Couldn't write the " + id + " model.";
    }
    if (bundle.contains("picture") && bundle["picture"].is_string())
        if (const auto picture = Base64Decode(bundle["picture"].get<std::string>()))
            (void)WriteText(target / kKitItemPictureFile, *picture);
    if (!WriteText(target / kItemFile, item.dump(2) + "\n")) return "Couldn't write " + target.string() + ".";
    if (imported) *imported = name;
    return {};
}
} // namespace

std::string SaveCanvasPart(const KitItem& part, const fs::path& backpack, std::string* saved)
{
    if (backpack.empty() || FolderName(part.displayName).empty()) return "Choose a name for your model.";
    Json item = {{"schemaVersion", 1}, {"name", part.displayName}, {"description", ""},
                 {"objects", Json::array()}, {"models", Json::array()}};
    Json models = Json::object();
    for (const auto& model : part.models)
    {
        item["models"].push_back(model.id);
        models[model.id] = model.assetJson;
    }
    for (const auto& object : part.objects)
    {
        auto components = Json::parse(object.componentsJson, nullptr, false);
        if (!components.is_array()) return "Invalid model components.";
        Json child = {{"name", object.name}, {"components", std::move(components)}};
        if (object.parent) child["parent"] = *object.parent;
        item["objects"].push_back(std::move(child));
    }
    return StorePartBundle({{"item", std::move(item)}, {"models", std::move(models)}},
                           "Canvas", backpack, {}, saved);
}

std::string ImportPartFile(const fs::path& file, const fs::path& backpack, const std::string& folder,
                           std::string* imported)
{
    const auto text = ReadText(file);
    if (!text) return "Couldn't read " + file.filename().string() + ".";
    const auto bundle = Json::parse(*text, nullptr, false);
    if (!bundle.is_object() || bundle.value("format", std::string{}) != kPartFileFormat ||
        bundle.value("schemaVersion", 0) != 1 || !bundle.contains("item") || !bundle["item"].is_object())
        return file.filename().string() + " is not a Saga part.";
    return StorePartBundle(bundle, file, backpack, folder, imported);
}

} // namespace SagaEditor
