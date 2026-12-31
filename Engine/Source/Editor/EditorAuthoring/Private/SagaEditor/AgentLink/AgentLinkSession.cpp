// SPDX-License-Identifier: MPL-2.0

#include "SagaEditor/AgentLink/AgentLinkSession.h"

#include "SagaEditor/AgentLink/AgentLinkTools.h"

#include "SagaEditor/Commands/UndoRedoStack.h"
#include "SagaEditor/Documents/SourceDocumentTransaction.h"
#include "SagaEditor/Kit/KitItems.h"
#include "SagaEditor/SceneEditing/SceneDocumentTransaction.h"
#include "SagaEditor/SceneEditing/SceneObjectKinds.h"
#include "SagaEditor/SceneEditing/SceneObjectPresets.h"
#include "SagaEditor/SceneEditing/SceneSelectionIdentity.h"
#include "SagaEditor/Scripting/NewBehavior.h"
#include "SagaEditor/Selection/SelectionManager.h"
#include "SagaEditor/Workspace/EditorDocumentWorkspace.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <exception>
#include <filesystem>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace SagaEditor
{
using namespace AgentLinkDetail;

// ─── Session ─────────────────────────────────────────────────────────────────

struct AgentLinkSession::Impl
{
    struct Tool
    {
        std::string name;
        std::string title;
        std::string description;
        Json inputSchema;
        bool changes = false; ///< Writes to the project; refused in look-only mode.
        std::function<ToolResult(const Json&)> run;
    };

    EditorDocumentWorkspace& workspace;
    UndoRedoStack& journal;
    AgentLinkHooks hooks;
    bool readOnly = false;
    std::deque<AgentLinkChange> changes;
    std::function<void(const AgentLinkChange&)> onChange;
    std::string clientName;
    std::vector<Tool> tools;

    Impl(EditorDocumentWorkspace& w, UndoRedoStack& j, AgentLinkHooks h)
        : workspace(w), journal(j), hooks(std::move(h))
    {
        RegisterTools();
    }

    // ── Shared checks ──────────────────────────────────────────────────────

    SceneDocument& Scene()
    {
        if (!workspace.IsOpen()) Refuse("No project is open in the editor.");
        auto* scene = workspace.ActiveScene();
        if (!scene) Refuse("The project has no scene open. Make one with saga_create_scene.");
        return *scene;
    }

    SceneDocument& SceneById(const std::optional<std::string>& sceneId)
    {
        if (!sceneId) return Scene();
        if (!workspace.IsOpen()) Refuse("No project is open in the editor.");
        for (const auto& scene : workspace.Scenes())
            if (scene->SceneId() == *sceneId) return *scene;
        Refuse("The project has no scene \"" + *sceneId + "\". saga_get_project lists its scenes.");
    }

    const SceneEntityReadModel& Entity(SceneDocument& scene, const std::string& id)
    {
        const auto* entity = scene.FindEntity(id);
        if (!entity)
            Refuse("The scene \"" + scene.SceneId() + "\" has no object \"" + id +
                   "\". saga_get_scene lists its objects.");
        return *entity;
    }

    void MayChange()
    {
        if (readOnly) Refuse("The creator set the Saga connection to look only: nothing can be changed.");
        if (hooks.isPlaying && hooks.isPlaying())
            Refuse("The game is playing. Stop it first with saga_stop, then make the change.");
    }

    void Record(const std::string& tool, std::string summary)
    {
        AgentLinkChange change{tool, std::move(summary)};
        changes.push_back(change);
        while (changes.size() > kMaxChanges) changes.pop_front();
        if (onChange) onChange(change);
    }

    void Select(const SceneDocument& scene, const std::string& entityId)
    {
        if (hooks.selection) hooks.selection->SetSelection(SceneSelectionId(scene.SceneId(), entityId));
    }

    CSharpSourceDocument* FindScript(const std::string& fileName)
    {
        for (const auto& script : workspace.Scripts())
            if (ScriptFileName(*script) == fileName) return script.get();
        return nullptr;
    }

    // ── Tools ──────────────────────────────────────────────────────────────

    void Add(std::string name, std::string title, std::string description, Json schema, bool change,
             std::function<ToolResult(const Json&)> run)
    {
        if (!schema.contains("type")) schema["type"] = "object";
        if (!schema.contains("properties")) schema["properties"] = Json::object();
        tools.push_back({std::move(name), std::move(title), std::move(description), std::move(schema),
                         change, std::move(run)});
    }

    static Json Vec3Schema(const char* what)
    {
        return {{"type", "array"}, {"items", {{"type", "number"}}}, {"minItems", 3}, {"maxItems", 3},
                {"description", what}};
    }

    void RegisterTools()
    {
        const Json objectId = {{"type", "string"}, {"description", "The object's id, from saga_get_scene."}};

        Add("saga_get_project", "Read the project",
            "The open project: its name, its scenes (which one is shown, which one the game starts in, 2D "
            "or 3D), its C# scripts, and whether changes are allowed right now.",
            {}, false, [this](const Json&) { return GetProject(); });

        Add("saga_get_scene", "Read a scene",
            "Every object of a scene with its id, name, kind, place, parent and transform (position, "
            "rotation in degrees, scale). With details=true each object's components and their values "
            "come too. Without sceneId, the scene the editor shows.",
            {{"properties", {{"sceneId", {{"type", "string"}}},
                             {"details", {{"type", "boolean"}, {"description", "Include every component."}}}}}},
            false, [this](const Json& a) { return GetScene(a); });

        Add("saga_get_object", "Read an object",
            "One object of the shown scene with all of its components and their values.",
            {{"properties", {{"objectId", objectId}}}, {"required", Json::array({"objectId"})}},
            false, [this](const Json& a)
            {
                auto& scene = Scene();
                return Answer(EntityJson(Entity(scene, RequiredString(a, "objectId")), true));
            });

        Add("saga_list_catalog", "List what can be added",
            "What Saga offers to add. what=\"parts\": ready-made game pieces with their behavior "
            "(player, coins, doors...), for saga_add_part. what=\"objects\": plain object presets for "
            "saga_create_object. what=\"components\": components with their default values, for "
            "saga_add_component. what=\"kinds\": object kinds and places.",
            {{"properties", {{"what", {{"type", "string"}, {"enum", Json::array({"parts", "objects", "components", "kinds"})}}}}},
             {"required", Json::array({"what"})}},
            false, [this](const Json& a) { return ListCatalog(a); });

        Add("saga_list_scripts", "List the scripts",
            "The project's C# scripts, the behavior ids each one answers to, and which objects of the "
            "shown scene run it.",
            {}, false, [this](const Json&) { return ListScripts(); });

        Add("saga_read_script", "Read a script",
            "The whole text of one of the project's C# scripts, by file name such as \"Door.cs\".",
            {{"properties", {{"fileName", {{"type", "string"}}}}}, {"required", Json::array({"fileName"})}},
            false, [this](const Json& a)
            {
                const auto name = CheckedScriptName(RequiredString(a, "fileName"));
                auto* script = FindScript(name);
                if (!script) Refuse("The project has no script " + name + ". saga_list_scripts lists them.");
                return Answer({{"fileName", name}, {"text", script->Text()}});
            });

        Add("saga_get_problems", "Read the Problems list",
            "What the editor's Problems list shows now: script errors, Play failures and scene problems.",
            {}, false, [this](const Json&) { return GetProblems(); });

        Add("saga_get_play_state", "Is the game playing",
            "Whether the game is playing in the editor right now.",
            {}, false, [this](const Json&)
            {
                const bool playing = hooks.isPlaying && hooks.isPlaying();
                return Answer({{"playing", playing}});
            });

        Add("saga_create_object", "Add an object",
            "Adds one object to the shown scene as one Undo step. Start from a preset "
            "(saga_list_catalog what=\"objects\") or a kind (Part, Sprite, PhysicsBody, Character, "
            "PlayerStart, TriggerZone, Camera, Light, Group), and add or override components. Give its "
            "place with position, rotationDegrees and scale. Returns the new object's id.",
            {{"properties", {
                {"name", {{"type", "string"}}},
                {"preset", {{"type", "string"}, {"description", "A preset id such as \"cube\" or \"camera\"."}}},
                {"kind", {{"type", "string"}}},
                {"place", {{"type", "string"}, {"enum", Json::array({"World", "ServerStorage", "PlayerTemplate"})}}},
                {"parentId", {{"type", "string"}, {"description", "Put it under this object."}}},
                {"position", Vec3Schema("Where it stands, in meters.")},
                {"rotationDegrees", Vec3Schema("Pitch, yaw, roll in degrees.")},
                {"scale", Vec3Schema("Its size factor on each axis.")},
                {"components", {{"type", "array"}, {"items", {{"type", "object"}}},
                                {"description", "Components such as {\"type\":\"DirectionalLight\",\"intensity\":2}."}}}}},
             {"required", Json::array({"name"})}},
            true, [this](const Json& a) { return CreateObject(a); });

        Add("saga_add_part", "Add a ready-made part",
            "Adds a ready-made game piece from saga_list_catalog what=\"parts\" (its objects, and the C# "
            "files it needs in the Scripts folder) to the shown scene as one Undo step.",
            {{"properties", {
                {"partKey", {{"type", "string"}, {"description", "Such as \"saga/coin\"."}}},
                {"parentId", {{"type", "string"}}},
                {"position", Vec3Schema("Where it stands.")},
                {"turnDegrees", {{"type", "number"}, {"description", "Its turn around the up axis (in 2D, on the screen)."}}}}},
             {"required", Json::array({"partKey"})}},
            true, [this](const Json& a) { return AddPart(a); });

        Add("saga_update_object", "Change an object",
            "Renames, moves, turns, resizes, re-parents, re-kinds or moves an object to another place. "
            "Give only what changes. parentId null puts it at the top level. Each change is one Undo step.",
            {{"properties", {
                {"objectId", objectId},
                {"name", {{"type", "string"}}},
                {"position", Vec3Schema("New position.")},
                {"rotationDegrees", Vec3Schema("New rotation in degrees.")},
                {"scale", Vec3Schema("New scale.")},
                {"parentId", {{"type", Json::array({"string", "null"})}}},
                {"kind", {{"type", "string"}}},
                {"place", {{"type", "string"}, {"enum", Json::array({"World", "ServerStorage", "PlayerTemplate"})}}}}},
             {"required", Json::array({"objectId"})}},
            true, [this](const Json& a) { return UpdateObject(a); });

        Add("saga_delete_objects", "Delete objects",
            "Deletes objects and everything under them from the shown scene, as one Undo step. Refused "
            "while another object still refers to one of them.",
            {{"properties", {{"objectIds", {{"type", "array"}, {"items", {{"type", "string"}}}}}}},
             {"required", Json::array({"objectIds"})}},
            true, [this](const Json& a) { return DeleteObjects(a); });

        Add("saga_duplicate_object", "Duplicate an object",
            "Copies an object with everything under it next to itself. Returns the copy's id.",
            {{"properties", {{"objectId", objectId}}}, {"required", Json::array({"objectId"})}},
            true, [this](const Json& a) { return DuplicateObject(a); });

        Add("saga_add_component", "Add a component",
            "Adds a component to an object, such as {\"type\":\"RigidBody\"}. saga_list_catalog "
            "what=\"components\" gives each type with its default values. An object holds one of each "
            "type, except behaviors.",
            {{"properties", {{"objectId", objectId}, {"component", {{"type", "object"}}}}},
             {"required", Json::array({"objectId", "component"})}},
            true, [this](const Json& a) { return AddComponent(a); });

        Add("saga_remove_component", "Remove a component",
            "Removes the component of a type from an object. The Transform stays. For a behavior, "
            "attachmentId picks which one.",
            {{"properties", {{"objectId", objectId}, {"type", {{"type", "string"}}},
                             {"attachmentId", {{"type", "string"}}}}},
             {"required", Json::array({"objectId", "type"})}},
            true, [this](const Json& a) { return RemoveComponent(a); });

        Add("saga_set_property", "Set a component value",
            "Sets one value of one component, such as a light's intensity or a sprite's color. The scene "
            "refuses a value its rules do not allow.",
            {{"properties", {{"objectId", objectId}, {"componentType", {{"type", "string"}}},
                             {"property", {{"type", "string"}}}, {"value", Json::object()},
                             {"attachmentId", {{"type", "string"}}}}},
             {"required", Json::array({"objectId", "componentType", "property", "value"})}},
            true, [this](const Json& a) { return SetProperty(a); });

        Add("saga_add_behavior", "Give an object a script",
            "Makes Scripts/<Name>.cs (or reuses it) and makes the object run it. Without text the script "
            "starts as Saga's ready-made one; with text, that is the script. It shows as visual blocks "
            "in the Code Box too. Returns the script's file name.",
            {{"properties", {{"objectId", objectId},
                             {"name", {{"type", "string"}, {"description", "Such as \"Door Opener\"."}}},
                             {"text", {{"type", "string"}, {"description", "The whole C# file, optional."}}}}},
             {"required", Json::array({"objectId", "name"})}},
            true, [this](const Json& a) { return AddBehavior(a); });

        Add("saga_write_script", "Write a script",
            "Writes the whole text of a C# script in the project's Scripts folder: a new file, or new text "
            "for one that is there (one Undo step). Only plain file names such as \"Door.cs\".",
            {{"properties", {{"fileName", {{"type", "string"}}}, {"text", {{"type", "string"}}}}},
             {"required", Json::array({"fileName", "text"})}},
            true, [this](const Json& a) { return WriteScript(a); });

        Add("saga_create_scene", "Make a scene",
            "Adds a new 2D or 3D scene to the project, with a camera, and shows it.",
            {{"properties", {{"name", {{"type", "string"}}},
                             {"dimension", {{"type", "string"}, {"enum", Json::array({"2D", "3D"})}}}}},
             {"required", Json::array({"name", "dimension"})}},
            true, [this](const Json& a) { return CreateScene(a); });

        Add("saga_open_scene", "Show a scene",
            "Shows another scene of the project in the editor; the tools then work on it.",
            {{"properties", {{"sceneId", {{"type", "string"}}}}}, {"required", Json::array({"sceneId"})}},
            false, [this](const Json& a) { return OpenScene(a); });

        Add("saga_select_object", "Point the creator at an object",
            "Selects an object in the editor, so the creator sees which one you mean.",
            {{"properties", {{"objectId", objectId}}}, {"required", Json::array({"objectId"})}},
            false, [this](const Json& a)
            {
                auto& scene = Scene();
                const auto id = RequiredString(a, "objectId");
                (void)Entity(scene, id);
                if (!hooks.selection) Refuse("Selecting is not available here.");
                Select(scene, id);
                return Done("Selected " + id + ".");
            });

        Add("saga_save", "Save all",
            "Saves every unsaved change of the project to its files, as the editor's Save All does "
            "(the creator's own unsaved changes too).",
            {}, true, [this](const Json&)
            {
                if (!workspace.IsOpen()) Refuse("No project is open in the editor.");
                if (!workspace.SaveAll()) Refuse("Saving failed. saga_get_problems may say why.");
                Record("saga_save", "Saved the project");
                return Done("Saved.");
            });

        Add("saga_play", "Play the game",
            "Starts the game the way the editor's Play button does (it saves first). Use "
            "saga_get_play_state and saga_get_problems to see how it went, and saga_stop to end it.",
            {}, true, [this](const Json&) { return Play(); });

        Add("saga_stop", "Stop the game",
            "Stops the game the editor is playing.",
            {}, false, [this](const Json&)
            {
                if (!hooks.runCommand) Refuse("Play is not available here.");
                if (!(hooks.isPlaying && hooks.isPlaying())) return Done("The game is not playing.");
                if (!hooks.runCommand("saga.command.world.stop")) Refuse("The editor did not stop the game.");
                Record("saga_stop", "Stopped the game");
                return Done("Stopping the game.");
            });
    }

    // ── Read tools ─────────────────────────────────────────────────────────

    ToolResult GetProject()
    {
        if (!workspace.IsOpen()) Refuse("No project is open in the editor.");
        const auto* info = workspace.Project();
        const auto* shown = workspace.ActiveScene();
        const auto* start = workspace.StartScene();
        Json scenes = Json::array();
        for (const auto& scene : workspace.Scenes())
            scenes.push_back({{"id", scene->SceneId()},
                              {"dimension", DimensionName(scene->Dimension())},
                              {"shown", scene.get() == shown},
                              {"start", scene.get() == start},
                              {"objects", scene->Entities().size()},
                              {"unsaved", scene->Snapshot().dirty}});
        Json scripts = Json::array();
        for (const auto& script : workspace.Scripts()) scripts.push_back(ScriptFileName(*script));
        const bool playing = hooks.isPlaying && hooks.isPlaying();
        return Answer({{"name", info ? info->name : std::string{}},
                       {"scenes", std::move(scenes)},
                       {"scripts", std::move(scripts)},
                       {"playing", playing},
                       {"canChange", !readOnly && !playing},
                       {"lookOnly", readOnly}});
    }

    ToolResult GetScene(const Json& args)
    {
        auto& scene = SceneById(OptionalString(args, "sceneId"));
        const auto& details = Field(args, "details");
        const bool withComponents = details.is_boolean() && details.get<bool>();
        Json objects = Json::array();
        for (const auto& entity : scene.Entities()) objects.push_back(EntityJson(entity, withComponents));
        return Answer({{"sceneId", scene.SceneId()},
                       {"dimension", DimensionName(scene.Dimension())},
                       {"objects", std::move(objects)}});
    }

    ToolResult ListCatalog(const Json& args)
    {
        const auto what = RequiredString(args, "what");
        Json list = Json::array();
        if (what == "parts")
        {
            const auto* scene = workspace.ActiveScene();
            const bool twoD = scene && scene->Dimension() == SceneDimension::TwoD;
            for (const auto& item : SagaKitItems())
            {
                if (twoD ? !item.fits2D : !item.fits3D) continue;
                list.push_back({{"key", item.key}, {"name", item.displayName},
                                {"does", item.description.empty() ? item.tagline : item.description},
                                {"scripts", item.scripts.size()}});
            }
        }
        else if (what == "objects")
        {
            for (const auto& preset : BuiltinSceneObjectPresets())
                list.push_back({{"preset", preset.id}, {"name", preset.displayName}, {"kind", preset.kind}});
        }
        else if (what == "components")
        {
            for (const auto& preset : BuiltinComponentPresets())
            {
                auto defaults = Json::parse(preset.componentJson, nullptr, false);
                list.push_back({{"type", preset.type}, {"name", preset.displayName},
                                {"defaults", defaults.is_discarded() ? Json::object() : defaults}});
            }
        }
        else if (what == "kinds")
        {
            Json kinds = Json::array();
            for (const auto kind : kSceneObjectKinds) kinds.push_back(std::string(kind));
            Json places = Json::array();
            for (const auto place : kScenePlaces) places.push_back(std::string(place));
            return Answer({{"kinds", std::move(kinds)}, {"places", std::move(places)}});
        }
        else
        {
            Refuse("\"what\" is one of parts, objects, components or kinds.");
        }
        return Answer({{what, std::move(list)}});
    }

    ToolResult ListScripts()
    {
        if (!workspace.IsOpen()) Refuse("No project is open in the editor.");
        const auto* scene = workspace.ActiveScene();
        Json list = Json::array();
        for (const auto& script : workspace.Scripts())
        {
            const auto ids = BehaviorIdsOfScript(script->Text(), ScriptStem(*script));
            Json runBy = Json::array();
            if (scene)
                for (const auto& entity : scene->Entities())
                    for (const auto& component : entity.components)
                        if (component.type == "BehaviorAttachment" &&
                            std::find(ids.begin(), ids.end(), BehaviorModuleOf(component)) != ids.end())
                        {
                            runBy.push_back(entity.entityId);
                            break;
                        }
            list.push_back({{"fileName", ScriptFileName(*script)}, {"behaviorIds", ids},
                            {"runBy", std::move(runBy)}, {"unsaved", script->Snapshot().dirty}});
        }
        return Answer({{"scripts", std::move(list)}});
    }

    ToolResult GetProblems()
    {
        if (!hooks.problems) Refuse("The Problems list is not available here.");
        Json list = Json::array();
        for (const auto& problem : hooks.problems())
        {
            Json entry = {{"severity", problem.severity}, {"source", problem.source}, {"message", problem.message}};
            if (!problem.file.empty()) entry["file"] = problem.file;
            if (problem.line) entry["line"] = problem.line;
            list.push_back(std::move(entry));
        }
        return Answer({{"problems", std::move(list)}});
    }

    // ── Write tools ────────────────────────────────────────────────────────

    ToolResult CreateObject(const Json& args)
    {
        MayChange();
        auto& scene = Scene();
        const auto name = CheckedName(RequiredString(args, "name"));
        auto kind = OptionalString(args, "kind").value_or(std::string{});
        if (!kind.empty() && !IsSceneObjectKind(kind))
            Refuse("\"" + kind + "\" is not a kind. saga_list_catalog with what=\"kinds\" lists them.");
        const auto place = OptionalString(args, "place").value_or(std::string{});
        if (!place.empty() && !IsScenePlace(place)) Refuse("\"place\" is World, ServerStorage or PlayerTemplate.");
        const auto parent = OptionalString(args, "parentId");
        if (parent) (void)Entity(scene, *parent);
        const auto components = BuildObjectComponents(args, kind);

        SceneDocumentTransaction transaction(scene, journal);
        const auto id = transaction.CreateEntity(name, parent, components.dump(), kind, place);
        if (!id) Refuse(SceneProblem(scene, "The scene refused the object."));
        Select(scene, *id);
        Record("saga_create_object", "Added " + name + " (" + *id + ") to " + scene.SceneId());
        return Done("Added " + name + ".", {{"objectId", *id}});
    }

    ToolResult AddPart(const Json& args)
    {
        MayChange();
        auto& scene = Scene();
        const auto key = RequiredString(args, "partKey");
        const auto items = SagaKitItems();
        const auto item = std::find_if(items.begin(), items.end(), [&](const KitItem& i) { return i.key == key; });
        if (item == items.end())
            Refuse("There is no part \"" + key + "\". saga_list_catalog with what=\"parts\" lists them.");
        const auto parent = OptionalString(args, "parentId");
        if (parent) (void)Entity(scene, *parent);
        std::optional<KitPlacementAt> at;
        const auto position = OptionalVector(args, "position");
        const auto& turn = Field(args, "turnDegrees");
        if (!turn.is_null() && (!turn.is_number() || !std::isfinite(turn.get<double>())))
            Refuse("\"turnDegrees\" must be a number.");
        if (position || turn.is_number())
        {
            KitPlacementAt place;
            if (position)
                place.position = {static_cast<float>((*position)[0]), static_cast<float>((*position)[1]),
                                  static_cast<float>((*position)[2])};
            if (turn.is_number()) place.turnDegrees = static_cast<float>(turn.get<double>());
            place.twoDimensional = scene.Dimension() == SceneDimension::TwoD;
            at = place;
        }
        const auto placement = PlaceKitItem(workspace, journal, *item, parent, at);
        if (!placement.failure.empty() || !placement.entityId) Refuse(placement.failure.empty()
            ? std::string("The part could not be added.") : placement.failure);
        auto* shown = workspace.ActiveScene();
        if (shown) Select(*shown, *placement.entityId);
        Record("saga_add_part", "Added " + item->displayName + " (" + *placement.entityId + ")");
        Json out = {{"objectId", *placement.entityId}};
        if (!placement.note.empty()) out["note"] = placement.note;
        return Done("Added " + item->displayName + ".", std::move(out));
    }

    ToolResult UpdateObject(const Json& args)
    {
        MayChange();
        auto& scene = Scene();
        const auto id = RequiredString(args, "objectId");
        const auto& before = Entity(scene, id);
        // Check everything before changing anything.
        const auto name = OptionalString(args, "name");
        if (name) (void)CheckedName(*name);
        const auto position = OptionalVector(args, "position");
        const auto degrees = OptionalVector(args, "rotationDegrees");
        const auto scale = OptionalVector(args, "scale");
        const auto kind = OptionalString(args, "kind");
        if (kind && !IsSceneObjectKind(*kind)) Refuse("\"" + *kind + "\" is not a kind.");
        const auto place = OptionalString(args, "place");
        if (place && !IsScenePlace(*place)) Refuse("\"place\" is World, ServerStorage or PlayerTemplate.");
        const bool parentGiven = args.is_object() && args.contains("parentId");
        std::optional<std::string> parent;
        if (parentGiven)
        {
            parent = OptionalString(args, "parentId");
            if (parent)
            {
                if (*parent == id) Refuse("An object can not be its own parent.");
                (void)Entity(scene, *parent);
            }
        }
        if ((position || degrees || scale) && !before.transform)
            Refuse("This object has no Transform to change.");

        SceneDocumentTransaction transaction(scene, journal);
        std::vector<std::string> did;
        auto fail = [&](const std::string& what)
        {
            std::string message = SceneProblem(scene, "The scene refused to change " + what + ".");
            if (!did.empty()) message += " Already changed: " + [&]
            {
                std::string joined;
                for (const auto& d : did) joined += (joined.empty() ? "" : ", ") + d;
                return joined;
            }() + ".";
            Refuse(message);
        };
        if (name && *name != before.name)
        {
            if (!transaction.RenameEntity(id, *name)) fail("the name");
            did.push_back("name");
        }
        if (position || degrees || scale)
        {
            auto transform = *scene.FindEntity(id)->transform;
            if (position) transform.position = *position;
            if (degrees) transform.rotation = EulerDegreesToRotation(*degrees);
            if (scale) transform.scale = *scale;
            if (!transaction.SetTransform(id, transform)) fail("the transform");
            did.push_back("transform");
        }
        if (parentGiven && scene.FindEntity(id)->parentEntityId != parent)
        {
            if (!transaction.SetParent(id, parent)) fail("the parent");
            did.push_back("parent");
        }
        if (kind && *kind != scene.FindEntity(id)->kind)
        {
            if (!transaction.SetKind(id, *kind)) fail("the kind");
            did.push_back("kind");
        }
        if (place && *place != scene.FindEntity(id)->place)
        {
            if (!transaction.SetPlace(id, *place)) fail("the place");
            did.push_back("place");
        }
        if (did.empty()) return Done("Nothing to change.", {{"objectId", id}});
        std::string summary;
        for (const auto& d : did) summary += (summary.empty() ? "" : ", ") + d;
        Record("saga_update_object", "Changed " + id + ": " + summary);
        return Done("Changed " + summary + ".", {{"objectId", id}});
    }

    ToolResult DeleteObjects(const Json& args)
    {
        MayChange();
        auto& scene = Scene();
        const auto& value = Field(args, "objectIds");
        if (!value.is_array() || value.empty()) Refuse("\"objectIds\" is a list of object ids.");
        if (value.size() > kMaxObjectsPerCall) Refuse("At most 500 objects can be deleted at once.");
        std::vector<std::string> ids;
        std::set<std::string> seen;
        for (const auto& id : value)
        {
            if (!id.is_string()) Refuse("\"objectIds\" is a list of object ids.");
            const auto text = id.get<std::string>();
            (void)Entity(scene, text);
            if (seen.insert(text).second) ids.push_back(text);
        }
        SceneDocumentTransaction transaction(scene, journal);
        if (!transaction.DeleteEntities(ids))
            Refuse(SceneProblem(scene, "The scene refused to delete them; another object may still refer to one."));
        std::string summary;
        for (const auto& id : ids) summary += (summary.empty() ? "" : ", ") + id;
        Record("saga_delete_objects", "Deleted " + summary);
        return Done("Deleted " + std::to_string(ids.size()) + " object(s).");
    }

    ToolResult DuplicateObject(const Json& args)
    {
        MayChange();
        auto& scene = Scene();
        const auto id = RequiredString(args, "objectId");
        (void)Entity(scene, id);
        SceneDocumentTransaction transaction(scene, journal);
        const auto copy = transaction.DuplicateEntity(id);
        if (!copy) Refuse(SceneProblem(scene, "The scene refused the copy."));
        Select(scene, *copy);
        Record("saga_duplicate_object", "Copied " + id + " as " + *copy);
        return Done("Copied.", {{"objectId", *copy}});
    }

    ToolResult AddComponent(const Json& args)
    {
        MayChange();
        auto& scene = Scene();
        const auto id = RequiredString(args, "objectId");
        (void)Entity(scene, id);
        const auto& component = Field(args, "component");
        if (!component.is_object() || !component.contains("type") || !component["type"].is_string())
            Refuse("\"component\" is an object with its \"type\", such as {\"type\": \"RigidBody\"}.");
        const auto type = component["type"].get<std::string>();
        if (type == "Transform") Refuse("Every object has a Transform; change it with saga_update_object.");
        // A known type starts from its defaults; the agent's values win.
        Json full = component;
        for (const auto& preset : BuiltinComponentPresets())
            if (preset.type == type)
            {
                auto defaults = Json::parse(preset.componentJson, nullptr, false);
                if (defaults.is_object())
                {
                    defaults.update(component);
                    full = std::move(defaults);
                }
                break;
            }
        SceneDocumentTransaction transaction(scene, journal);
        if (!transaction.AddComponent(id, full.dump()))
            Refuse(SceneProblem(scene, "The scene refused the " + type + " component."));
        Record("saga_add_component", "Gave " + id + " a " + type);
        return Done("Added " + type + " to " + id + ".");
    }

    ToolResult RemoveComponent(const Json& args)
    {
        MayChange();
        auto& scene = Scene();
        const auto id = RequiredString(args, "objectId");
        (void)Entity(scene, id);
        const auto type = RequiredString(args, "type");
        if (type == "Transform") Refuse("The Transform stays on every object.");
        const auto attachment = OptionalString(args, "attachmentId").value_or(std::string{});
        SceneDocumentTransaction transaction(scene, journal);
        if (!transaction.RemoveComponent(id, type, attachment))
            Refuse(SceneProblem(scene, "The object has no " + type + " to remove, or the scene refused it."));
        Record("saga_remove_component", "Took the " + type + " off " + id);
        return Done("Removed " + type + " from " + id + ".");
    }

    ToolResult SetProperty(const Json& args)
    {
        MayChange();
        auto& scene = Scene();
        const auto id = RequiredString(args, "objectId");
        (void)Entity(scene, id);
        const auto type = RequiredString(args, "componentType");
        const auto property = RequiredString(args, "property");
        if (!args.contains("value")) Refuse("\"value\" is required.");
        const auto attachment = OptionalString(args, "attachmentId").value_or(std::string{});
        SceneDocumentTransaction transaction(scene, journal);
        if (!transaction.SetComponentProperty(id, type, property, args["value"].dump(), attachment))
            Refuse(SceneProblem(scene, "The scene refused " + type + "." + property + " = " +
                                       args["value"].dump() + "."));
        Record("saga_set_property", "Set " + id + " " + type + "." + property);
        return Done("Set " + type + "." + property + " on " + id + ".");
    }

    ToolResult AddBehavior(const Json& args)
    {
        MayChange();
        auto& scene = Scene();
        const auto id = RequiredString(args, "objectId");
        const auto& entity = Entity(scene, id);
        const auto typed = CheckedName(RequiredString(args, "name"));
        const auto plan = PlanNewBehavior(typed, id);
        if (plan.className.empty()) Refuse("The name needs at least one letter.");
        std::optional<std::string> text;
        if (Field(args, "text").is_string()) text = CheckedScriptText(args);
        const bool runsIt = std::any_of(entity.components.begin(), entity.components.end(),
            [&](const SceneComponentReadModel& c)
            { return c.type == "BehaviorAttachment" && BehaviorModuleOf(c) == plan.behaviorModuleId; });

        auto* existing = FindScript(plan.fileName);
        auto* script = existing ? existing
                                : workspace.CreateOrOpenScript(plan.fileName,
                                      text ? *text : NewBehaviorSource(plan.className));
        if (!script) Refuse("Could not make " + plan.fileName + " in the project's Scripts folder.");
        if (existing && text && existing->Text() != *text)
        {
            CSharpDocumentTransaction edit(*existing, journal);
            if (!edit.ReplaceText(*text)) Refuse("Could not write the new text into " + plan.fileName + ".");
        }
        auto* shown = workspace.ActiveScene();
        if (!shown || !shown->FindEntity(id)) Refuse("The object went away while the script was made.");
        if (!runsIt)
        {
            SceneDocumentTransaction transaction(*shown, journal);
            if (!transaction.AddComponent(id, NewBehaviorAttachmentJson(plan)))
                Refuse(SceneProblem(*shown, "Could not make " + id + " run " + plan.className + "."));
        }
        Select(*shown, id);
        Record("saga_add_behavior", id + " runs " + plan.fileName);
        return Done(runsIt ? id + " already runs " + plan.className + "." : id + " now runs " + plan.className + ".",
                    {{"fileName", plan.fileName}, {"className", plan.className},
                     {"behaviorId", plan.behaviorModuleId}});
    }

    ToolResult WriteScript(const Json& args)
    {
        MayChange();
        if (!workspace.IsOpen()) Refuse("No project is open in the editor.");
        const auto name = CheckedScriptName(RequiredString(args, "fileName"));
        const auto text = CheckedScriptText(args);
        if (auto* script = FindScript(name))
        {
            if (script->Text() == text) return Done(name + " already has this text.", {{"fileName", name}});
            CSharpDocumentTransaction edit(*script, journal);
            if (!edit.ReplaceText(text)) Refuse("Could not write the new text into " + name + ".");
            Record("saga_write_script", "Changed " + name);
            return Done("Changed " + name + ".", {{"fileName", name}});
        }
        if (!workspace.CreateOrOpenScript(name, text))
            Refuse("Could not make " + name + " in the project's Scripts folder (a file of that name that is "
                   "not one of the project's scripts may be in the way).");
        Record("saga_write_script", "Made " + name);
        return Done("Made " + name + ".", {{"fileName", name}});
    }

    ToolResult CreateScene(const Json& args)
    {
        MayChange();
        if (!workspace.IsOpen()) Refuse("No project is open in the editor.");
        const auto name = CheckedName(RequiredString(args, "name"));
        const auto dimension = RequiredString(args, "dimension");
        if (dimension != "2D" && dimension != "3D") Refuse("\"dimension\" is 2D or 3D.");
        const auto made = workspace.CreateScene(name, dimension == "2D" ? SceneDimension::TwoD : SceneDimension::ThreeD);
        if (!made.scene) Refuse(made.problem.empty() ? std::string("The scene could not be made.") : made.problem);
        Record("saga_create_scene", "Made the " + dimension + " scene " + made.scene->SceneId());
        return Done("Made and showed the scene.", {{"sceneId", made.scene->SceneId()}});
    }

    ToolResult OpenScene(const Json& args)
    {
        if (hooks.isPlaying && hooks.isPlaying()) Refuse("The game is playing. Stop it first with saga_stop.");
        if (!workspace.IsOpen()) Refuse("No project is open in the editor.");
        const auto id = RequiredString(args, "sceneId");
        if (!workspace.SetActiveScene(id))
            Refuse("The project has no scene \"" + id + "\". saga_get_project lists its scenes.");
        return Done("Showing " + id + ".", {{"sceneId", id}});
    }

    ToolResult Play()
    {
        if (readOnly) Refuse("The creator set the Saga connection to look only: Play stays with them.");
        if (!hooks.runCommand) Refuse("Play is not available here.");
        if (!workspace.IsOpen()) Refuse("No project is open in the editor.");
        if (hooks.isPlaying && hooks.isPlaying()) return Done("The game is already playing.");
        // Play saves first, as in the editor.
        if (!hooks.runCommand("saga.command.world.play")) Refuse("The editor did not start Play.");
        Record("saga_play", "Started Play");
        return Done("Play is starting. Check saga_get_play_state and saga_get_problems in a few seconds.");
    }

    // ── Protocol ───────────────────────────────────────────────────────────

    const Tool* FindTool(const std::string& name) const
    {
        for (const auto& tool : tools)
            if (tool.name == name) return &tool;
        return nullptr;
    }

    Json ToolList() const
    {
        Json list = Json::array();
        for (const auto& tool : tools)
        {
            if (readOnly && tool.changes) continue;
            list.push_back({{"name", tool.name},
                            {"title", tool.title},
                            {"description", tool.description},
                            {"inputSchema", tool.inputSchema},
                            {"annotations", {{"title", tool.title},
                                             {"readOnlyHint", !tool.changes},
                                             {"destructiveHint", tool.name == "saga_delete_objects"},
                                             {"openWorldHint", false}}}});
        }
        return list;
    }

    Json CallTool(const Json& params)
    {
        if (!params.is_object() || !params.contains("name") || !params["name"].is_string())
            throw std::invalid_argument("tools/call needs the tool's name.");
        const auto name = params["name"].get<std::string>();
        const auto* tool = FindTool(name);
        if (!tool) throw std::invalid_argument("There is no tool " + name + ".");
        const Json args = params.contains("arguments") && params["arguments"].is_object()
            ? params["arguments"] : Json::object();
        ToolResult result;
        try
        {
            if (readOnly && tool->changes)
                Refuse("The creator set the Saga connection to look only: nothing can be changed.");
            result = tool->run(args);
        }
        catch (const ToolRefusal& refusal)
        {
            result.text = refusal.message;
            result.structured = Json();
            result.isError = true;
        }
        catch (const std::exception& error)
        {
            result.text = std::string("The editor could not do that: ") + error.what();
            result.structured = Json();
            result.isError = true;
        }
        Json text = Json::object();
        text["type"] = "text";
        text["text"] = result.text;
        Json reply = Json::object();
        reply["content"] = Json::array({std::move(text)});
        reply["isError"] = result.isError;
        if (!result.isError && result.structured.is_object()) reply["structuredContent"] = result.structured;
        return reply;
    }

    static Json Error(const Json& id, int code, std::string message)
    {
        return {{"jsonrpc", "2.0"}, {"id", id}, {"error", {{"code", code}, {"message", std::move(message)}}}};
    }

    /// One request or notification; null when nothing is to be sent back.
    Json HandleOne(const Json& message)
    {
        if (!message.is_object() || message.value("jsonrpc", std::string{}) != "2.0" ||
            !message.contains("method") || !message["method"].is_string())
        {
            // A reply from the client to us, or something malformed.
            if (message.is_object() && (message.contains("result") || message.contains("error")))
                return nullptr;
            return Error(nullptr, -32600, "Not a JSON-RPC 2.0 request.");
        }
        const bool isNotification = !message.contains("id");
        const Json id = isNotification ? Json(nullptr) : message["id"];
        const auto method = message["method"].get<std::string>();
        const Json params = message.contains("params") ? message["params"] : Json::object();
        try
        {
            Json result;
            if (method == "initialize")
            {
                std::string version(kProtocolVersions.front());
                if (params.is_object() && params.contains("protocolVersion") && params["protocolVersion"].is_string())
                {
                    const auto asked = params["protocolVersion"].get<std::string>();
                    if (std::find(kProtocolVersions.begin(), kProtocolVersions.end(), asked) != kProtocolVersions.end())
                        version = asked;
                }
                if (params.is_object() && params.contains("clientInfo") && params["clientInfo"].is_object())
                    clientName = params["clientInfo"].value("name", std::string{}).substr(0, 80);
                result = {{"protocolVersion", version},
                          {"capabilities", {{"tools", {{"listChanged", false}}}}},
                          {"serverInfo", {{"name", kServerName}, {"title", "Saga Editor"}, {"version", kServerVersion}}},
                          {"instructions", kInstructions}};
            }
            else if (method == "ping") result = Json::object();
            else if (method == "tools/list") result = {{"tools", ToolList()}};
            else if (method == "tools/call") result = CallTool(params);
            else if (method == "resources/list") result = {{"resources", Json::array()}};
            else if (method == "resources/templates/list") result = {{"resourceTemplates", Json::array()}};
            else if (method == "prompts/list") result = {{"prompts", Json::array()}};
            else if (method.rfind("notifications/", 0) == 0) return nullptr;
            else
            {
                if (isNotification) return nullptr;
                return Error(id, -32601, "Saga does not know the method " + method + ".");
            }
            if (isNotification) return nullptr;
            return {{"jsonrpc", "2.0"}, {"id", id}, {"result", std::move(result)}};
        }
        catch (const std::exception& error)
        {
            if (isNotification) return nullptr;
            return Error(id, -32602, error.what());
        }
    }
};

AgentLinkSession::AgentLinkSession(EditorDocumentWorkspace& workspace, UndoRedoStack& journal,
                                   AgentLinkHooks hooks)
    : impl_(std::make_unique<Impl>(workspace, journal, std::move(hooks)))
{
}

AgentLinkSession::~AgentLinkSession() = default;

void AgentLinkSession::SetReadOnly(bool readOnly) noexcept { impl_->readOnly = readOnly; }
bool AgentLinkSession::ReadOnly() const noexcept { return impl_->readOnly; }

std::string AgentLinkSession::HandleMessage(std::string_view message)
{
    try
    {
        const auto parsed = Json::parse(message, nullptr, false);
        if (parsed.is_discarded())
            return Impl::Error(nullptr, -32700, "The message is not JSON.").dump();
        if (parsed.is_array())
        {
            if (parsed.empty()) return Impl::Error(nullptr, -32600, "An empty batch.").dump();
            Json replies = Json::array();
            for (const auto& one : parsed)
            {
                auto reply = impl_->HandleOne(one);
                if (!reply.is_null()) replies.push_back(std::move(reply));
            }
            return replies.empty() ? std::string{} : replies.dump();
        }
        const auto reply = impl_->HandleOne(parsed);
        return reply.is_null() ? std::string{} : reply.dump();
    }
    catch (...)
    {
        return Impl::Error(nullptr, -32603, "The editor could not read the message.").dump();
    }
}

std::vector<std::string> AgentLinkSession::ToolNames() const
{
    std::vector<std::string> names;
    for (const auto& tool : impl_->tools)
        if (!(impl_->readOnly && tool.changes)) names.push_back(tool.name);
    return names;
}

const std::deque<AgentLinkChange>& AgentLinkSession::Changes() const noexcept { return impl_->changes; }

void AgentLinkSession::SetOnChange(std::function<void(const AgentLinkChange&)> changed)
{
    impl_->onChange = std::move(changed);
}

const std::string& AgentLinkSession::ClientName() const noexcept { return impl_->clientName; }

} // namespace SagaEditor
