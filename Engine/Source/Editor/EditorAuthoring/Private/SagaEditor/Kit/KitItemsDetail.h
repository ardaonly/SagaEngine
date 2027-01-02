// SPDX-License-Identifier: MPL-2.0
/// @file KitItemsDetail.h
/// @brief The names and file helpers the KitItems*.cpp files share. Private to
///        them.

#pragma once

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

namespace SagaEditor::KitItemsDetail
{
using Json = nlohmann::json;
namespace fs = std::filesystem;

constexpr const char* kItemFile = "item.json";
constexpr const char* kScriptFolder = "scripts";
constexpr const char* kItemExtension = ".sagaitem";
constexpr const char* kModelFolder = "models";

inline std::optional<std::string> ReadText(const fs::path& path)
{
    std::ifstream file(path, std::ios::binary);
    if (!file) return std::nullopt;
    std::ostringstream text;
    text << file.rdbuf();
    return text.str();
}

// The packager checks geometry. Here the part, its source and the target
// registration must agree on which model the bytes belong to.
inline bool MatchesModelFields(const std::string& id, const Json& model)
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

inline bool MatchesModel(const std::string& id, const std::string& bytes)
{
    return MatchesModelFields(id, Json::parse(bytes, nullptr, false));
}

inline std::string CheckPartContents(Json& item, const auto& checkSource)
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
            if (!component.contains("type") ||
                (component["type"] != "MeshRenderer" && component["type"] != "CharacterAnimation")) continue;
            for (const auto* field : {"meshAssetId", "materialAssetId", "rigAssetId"})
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

/// Adds the controls `item` reads to the project's controls file, and says
/// which keys were added: " W A S D and the arrow keys were added to the
/// project's controls." Empty when nothing was needed.
inline std::string ControlsNoteFor(EditorDocumentWorkspace& workspace, const KitItem& item, bool sayWhenMissing,
                            std::vector<std::string>& problems);

/// Puts the input actions a saved part carries into the project's
/// controls file when it lacks them. A key another action uses stays with
/// that action. The ids that were added. `problems` gets each carried
/// control that still won't work, in plain words.
inline std::vector<std::string> AddCarriedControls(EditorDocumentWorkspace& workspace, const KitItem& item,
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
inline std::string BringModels(EditorDocumentWorkspace& workspace, const KitItem& item,
                               const std::function<std::string()>& place = {})
{
    std::map<std::string, std::string_view> sources;
    for (const auto& model : item.models)
        if (!sources.emplace(model.id, model.assetJson).second)
            return "The part repeats the model " + model.id + ".";
    return workspace.RegisterStaticModels(sources, place);
}

inline std::string ControlsNote(EditorDocumentWorkspace& workspace, const KitItem& item, bool sayWhenMissing = true)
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

inline std::string ControlsNoteFor(EditorDocumentWorkspace& workspace, const KitItem& item, bool sayWhenMissing,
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

inline std::string ScreenObjectId(const SceneDocument& scene, const std::string& behaviorId)
{
    const auto quoted = "\"" + behaviorId + "\"";
    for (const auto& entity : scene.Entities())
        for (const auto& component : entity.components)
            if (component.type == "BehaviorAttachment" && component.canonicalProperties.find(quoted) != std::string::npos)
                return entity.entityId;
    return {};
}

/// A behavior's calls to the UI package: Ui.Something( with no name part before Ui.
inline const std::regex& UiCall()
{
    static const std::regex call(R"re((^|[^A-Za-z0-9_.])Ui\.[A-Za-z]+\()re");
    return call;
}

/// The controls a behavior shows a button for, as Ui.ShowButton("Jump") names them.
inline const std::regex& UiButtonCall()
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

inline ScreenContent ScreenFor(const KitItem& item)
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

inline const KitItem* ScreenPart()
{
    const auto& parts = KitLibraryParts();
    const auto screen = std::find_if(parts.begin(), parts.end(),
        [](const KitItem& part) { return part.key == kGameScreenKey; });
    return screen == parts.end() ? nullptr : &*screen;
}

inline std::string ApplyScreenContent(EditorDocumentWorkspace& workspace, UndoRedoStack& journal,
                               const ScreenContent& content, bool added, std::string* failure);

inline CSharpSourceDocument* FindScript(EditorDocumentWorkspace& workspace, std::string_view stem)
{
    for (const auto& script : workspace.Scripts())
        if (script->Snapshot().canonicalSourcePath.stem().string() == stem) return script.get();
    return nullptr;
}

/// The line the Screen writes a number with, every frame.
inline std::string NumberLine(const std::string& key)
{
    return "Screen.Number(\"" + key + "\", (int)MathF.Ceiling(Shared.Get(\"" + key + "\")));";
}

/// Adds the line under the one that writes what the game says. False when
/// the script no longer has that line, so it was changed by hand.
inline bool AddNumberLine(CSharpSourceDocument& script, const std::string& key)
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

/// The call the Screen draws the UI package's blocks with, every frame.
constexpr const char* kUiCall = "Ui.ShowHere(";

/// The line for the Screen: Ui.ShowHere("Jump", "Use"); names the control of
/// each button place in order, so the right button shows.
inline std::string UiLine(const std::vector<std::string>& slots)
{
    std::string line = kUiCall;
    for (std::size_t index = 0; index < slots.size(); ++index)
        line += (index == 0 ? "\"" : ", \"") + slots[index] + "\"";
    return line + ");";
}

/// Puts the UI package's line under the Screen's numbers, or brings the one
/// there up to date. False when the script no longer has the line that
/// writes what the game says, so it was changed by hand.
inline bool AddUiLine(CSharpSourceDocument& script, const std::vector<std::string>& slots)
{
    const auto& text = script.Text();
    const auto line = UiLine(slots);
    if (const auto at = text.find(kUiCall); at != std::string::npos)
    {
        const auto end = text.find('\n', at);
        auto close = text.find(");", at);
        if (close == std::string::npos || (end != std::string::npos && close > end)) return false;
        close += 2;
        if (text.compare(at, close - at, line) == 0) return true;
        auto next = text;
        next.replace(at, close - at, line);
        return script.ReplaceText(std::move(next)) && script.Save() == DocumentSaveStatus::Saved;
    }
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
    next.insert(end + 1, indent + line + "\n");
    return script.ReplaceText(std::move(next)) && script.Save() == DocumentSaveStatus::Saved;
}

/// True when the project's controls have a button by that name with a key,
/// which the screen's button shows, such as "Space: Jump".
inline bool IsButtonControl(EditorDocumentWorkspace& workspace, const std::string& control)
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

inline std::string ApplyScreenContent(EditorDocumentWorkspace& workspace, UndoRedoStack& journal,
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
        std::vector<std::string> kept;
        for (const auto& control : content.buttons)
        {
            if (IsButtonControl(workspace, control)) kept.push_back(control);
            else
                problem = "The project's controls have no button named \"" + control +
                    "\" with a key, so it has no button on the screen. Add it to the controls first.";
        }
        std::vector<std::string> slots;
        if (auto why = ShowUiScreen(root, {behaviorId, entityId, kept}, &slots); !why.empty()) problem = why;
        if (!AddUiLine(*script, slots)) problem = "GameScreen.cs was changed by hand, so Saga left it as it is.";
        else uiShown = problem.empty();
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

} // namespace SagaEditor::KitItemsDetail
