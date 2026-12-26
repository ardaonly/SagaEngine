// SPDX-License-Identifier: MPL-2.0
/// @file KitItems.cpp
/// @brief Kit parts: the built-in ones, the saved ones and adding them.

#include "SagaEditor/Kit/KitItems.h"

#include "SagaEditor/Kit/KitLibrary.h"

#include "SagaEditor/Commands/UndoRedoStack.h"
#include "SagaEditor/SceneEditing/GameplayPieces.h"
#include "SagaEditor/SceneEditing/SceneDocumentTransaction.h"
#include "SagaEditor/SceneEditing/SceneObjectPresets.h"
#include "SagaEditor/Scripting/NewBehavior.h"
#include "SagaEditor/Workspace/EditorDocumentWorkspace.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <cctype>
#include <utility>
#include <cstdlib>
#include <fstream>
#include <map>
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
    return static_cast<bool>(file);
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
        if (preset.id == "empty") continue;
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
    for (const auto& entry : fs::directory_iterator(folder, error))
    {
        if (!entry.is_directory(error) || entry.path().extension() != kItemExtension) continue;
        std::string problem;
        if (auto item = ReadSavedItem(entry.path(), problem)) items.push_back(std::move(*item));
        else if (problems) problems->push_back(problem);
    }
    std::sort(items.begin(), items.end(), [](const KitItem& a, const KitItem& b)
        { return a.displayName < b.displayName; });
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
std::string ControlsNote(EditorDocumentWorkspace& workspace, const KitItem& item, bool sayWhenMissing = true)
{
    std::vector<std::string> wanted;
    if (item.steeredWithMove) wanted.push_back("Move");
    wanted.insert(wanted.end(), item.controls.begin(), item.controls.end());
    if (wanted.empty()) return {};
    const auto& maps = workspace.InputMaps();
    if (maps.empty())
        return sayWhenMissing ? " This project has no controls file yet, so it can't be steered." : "";
    std::vector<std::string> added;
    const auto updated = InputMapWithActions(maps.front()->Text(), wanted, &added);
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
    for (const auto& script : item.scripts)
        if (!workspace.CreateOrOpenScript(script.fileName, script.source))
        {
            placement.failure = "Couldn't make " + script.fileName +
                " in the project's script folder, so nothing was added.";
            return placement;
        }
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
        tree.push_back(std::move(entry));
    }
    SceneDocumentTransaction edit(*scene, journal);
    placement.entityId = edit.CreateEntityTree(parent, tree.dump());
    if (!placement.entityId)
    {
        placement.failure = "Couldn't add " + item.displayName +
            " here. It may refer to objects this scene does not have.";
        return placement;
    }
    placement.note = item.description.empty() ? item.displayName + " added."
                                              : item.displayName + ": " + item.description;
    placement.note += ControlsNote(workspace, item);
    return placement;
}

KitPlacement GiveKitItemTo(EditorDocumentWorkspace& workspace, UndoRedoStack& journal, const KitItem& item,
                           const std::string& entityId)
{
    KitPlacement result;
    auto* scene = workspace.ActiveScene();
    const auto* entity = scene ? scene->FindEntity(entityId) : nullptr;
    if (!entity) { result.failure = "Select an object in the scene first."; return result; }
    const auto name = entity->name.empty() ? entityId : entity->name;
    if (item.objects.empty()) { result.failure = item.displayName + " has no objects."; return result; }
    Json components;
    try { components = Json::parse(item.objects.front().componentsJson); }
    catch (const Json::exception&) { result.failure = item.displayName + " is damaged."; return result; }
    if (!components.is_array()) { result.failure = item.displayName + " is damaged."; return result; }

    std::vector<Json> behaviors;
    const Json* shape = nullptr;
    for (const auto& component : components)
    {
        if (!component.is_object()) continue;
        const auto type = component.value("type", std::string{});
        if (type == "BehaviorAttachment") behaviors.push_back(component);
        else if (type == "MeshRenderer") shape = &component;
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

KitItem KitItemWithoutBehavior(const KitItem& item)
{
    KitItem plain = item;
    plain.scripts.clear();
    plain.steeredWithMove = false;
    plain.controls.clear();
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

std::string SaveToBackpack(const EditorDocumentWorkspace& workspace, const std::string& entityId,
                           const std::string& name, const fs::path& folder)
{
    const auto* scene = workspace.ActiveScene();
    if (!scene || !scene->FindEntity(entityId)) return "Select an object in the scene first.";
    const auto folderName = FolderName(name);
    if (folderName.empty()) return "The name needs at least one letter.";

    // The object first, then its children, each after its parent.
    std::vector<const SceneEntityReadModel*> order{scene->FindEntity(entityId)};
    std::map<std::string, std::size_t> place{{entityId, 0}};
    for (std::size_t next = 0; next < order.size(); ++next)
        for (const auto& entity : scene->Entities())
            if (entity.parentEntityId == order[next]->entityId && !place.contains(entity.entityId))
            {
                place.emplace(entity.entityId, order.size());
                order.push_back(&entity);
            }

    Json objects = Json::array();
    std::map<std::string, const CSharpSourceDocument*> scripts;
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
            components.push_back(std::move(value));
        }
        Json object = {{"name", entity.name}, {"components", std::move(components)}};
        if (index > 0) object["parent"] = place.at(*entity.parentEntityId);
        objects.push_back(std::move(object));
    }

    Json item = {{"schemaVersion", 1}, {"name", name}, {"description", std::string{}},
                 {"objects", std::move(objects)}, {"scripts", Json::array()}};
    for (const auto& [fileName, source] : scripts) item["scripts"].push_back(fileName);

    const auto target = folder / (folderName + kItemExtension);
    std::error_code error;
    fs::remove_all(target, error);
    fs::create_directories(target / kScriptFolder, error);
    if (error) return "Couldn't make the folder " + target.string() + ".";
    for (const auto& [fileName, source] : scripts)
        if (!WriteText(target / kScriptFolder / fileName, source->Text()))
            return "Couldn't write " + fileName + " into " + target.string() + ".";
    if (!WriteText(target / kItemFile, item.dump(2) + "\n"))
        return "Couldn't write " + (target / kItemFile).string() + ".";
    return {};
}

} // namespace SagaEditor
