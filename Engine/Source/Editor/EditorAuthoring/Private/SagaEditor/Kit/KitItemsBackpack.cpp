// SPDX-License-Identifier: MPL-2.0
/// @file KitItemsBackpack.cpp
/// @brief Kit parts: saving parts to the backpack, their versions, and moving
///        them in and out as part files.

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
constexpr const char* kVersionFolder = "versions";
constexpr const char* kBinFolder = ".bin";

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

bool WriteText(const fs::path& path, const std::string& text)
{
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    file << text;
    file.close();
    return static_cast<bool>(file);
}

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
            else if (component.type == "CharacterAnimation")
            {
                const auto rig = value.value("rigAssetId", std::string{});
                if (rig.size() > 4 && rig.ends_with(".rig")) modelIds.insert(rig.substr(0, rig.size() - 4));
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
