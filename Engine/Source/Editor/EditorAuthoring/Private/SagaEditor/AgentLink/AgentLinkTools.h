// SPDX-License-Identifier: MPL-2.0
/// @file AgentLinkTools.h
/// @brief What the agent connection's tools share: reading a call's
///        arguments, refusing a bad one, and the project as JSON.
///        Private to AgentLinkSession.cpp.

#pragma once

#include "SagaEditor/SceneEditing/SceneDocument.h"
#include "SagaEditor/SceneEditing/SceneObjectPresets.h"
#include "SagaEditor/Documents/SourceDocuments.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace SagaEditor::AgentLinkDetail
{
using Json = nlohmann::json;

constexpr const char* kServerName = "saga-editor";
constexpr const char* kServerVersion = "1";
/// Newest first. A client asking for one of these gets it back.
constexpr std::array<std::string_view, 4> kProtocolVersions{
    "2025-11-25", "2025-06-18", "2025-03-26", "2024-11-05"};
constexpr std::size_t kMaxChanges = 200;
constexpr std::size_t kMaxNameLength = 200;
constexpr std::size_t kMaxScriptBytes = 512 * 1024;
constexpr std::size_t kMaxObjectsPerCall = 500;
constexpr std::size_t kMaxComponents = 64;
constexpr double kMaxCoordinate = 1.0e6;

constexpr const char* kInstructions =
    "You are connected to the Saga editor, with the creator's project open. "
    "Everything you do here changes the open project only, the same way the "
    "creator's own clicks do: each change shows at once and the creator can "
    "take it back with Undo. You can never reach engine or editor files.\n"
    "\n"
    "Start with saga_get_project and saga_get_scene. Objects are named by "
    "their id (\"door\", \"coin-2\"); keep the ids the tools give back.\n"
    "Ready-made game pieces (player, coins, doors, lights...) come from "
    "saga_list_catalog with what=\"parts\" and go in with saga_add_part. Plain "
    "objects go in with saga_create_object, from a preset or a kind.\n"
    "A 2D scene lays objects out on X (right) and Y (up); Z only orders them. "
    "A 3D scene has Y up.\n"
    "Behavior is C#: saga_add_behavior gives an object a script in the "
    "project's Scripts folder, and saga_write_script changes it. Saga shows "
    "each script as visual blocks too, so write plain high-level C# in the "
    "style of the script saga_add_behavior starts with (a sealed class "
    "deriving from SagaBehavior, with OnStart and OnUpdate). After changing "
    "scripts, saga_play runs the game and saga_get_problems lists what went "
    "wrong.\n"
    "Changes are kept in memory until saved: saga_save writes them, as the "
    "editor's Save All does. Nothing can be changed while the game plays.";

/// A mistake in the call itself: the agent reads the message.
struct ToolRefusal
{
    std::string message;
};

[[noreturn]] inline void Refuse(std::string message) { throw ToolRefusal{std::move(message)}; }

struct ToolResult
{
    std::string text;
    Json structured;     ///< Machine-readable copy of the answer, when there is one.
    bool isError = false;
};

inline ToolResult Answer(Json value)
{
    ToolResult result;
    result.text = value.dump(1);
    result.structured = std::move(value);
    return result;
}

inline ToolResult Done(std::string text, Json value = Json::object())
{
    ToolResult result;
    value["message"] = text;
    result.text = value.dump(1);
    result.structured = std::move(value);
    return result;
}

// ─── Reading the call's arguments ───────────────────────────────────────────

inline const Json& Field(const Json& args, const char* name)
{
    static const Json kNull;
    if (!args.is_object()) return kNull;
    const auto it = args.find(name);
    return it == args.end() ? kNull : *it;
}

inline std::string RequiredString(const Json& args, const char* name)
{
    const auto& value = Field(args, name);
    if (!value.is_string() || value.get_ref<const std::string&>().empty())
        Refuse(std::string("\"") + name + "\" is required and must be text.");
    return value.get<std::string>();
}

std::optional<std::string> OptionalString(const Json& args, const char* name)
{
    const auto& value = Field(args, name);
    if (value.is_null()) return std::nullopt;
    if (!value.is_string()) Refuse(std::string("\"") + name + "\" must be text.");
    return value.get<std::string>();
}

inline std::string CheckedName(std::string name)
{
    if (name.size() > kMaxNameLength) Refuse("A name can be at most 200 characters long.");
    if (std::any_of(name.begin(), name.end(), [](char c) { return c == '\n' || c == '\r' || c == '\0'; }))
        Refuse("A name is one line of text.");
    return name;
}

std::optional<std::array<double, 3>> OptionalVector(const Json& args, const char* name)
{
    const auto& value = Field(args, name);
    if (value.is_null()) return std::nullopt;
    if (!value.is_array() || value.size() != 3)
        Refuse(std::string("\"") + name + "\" must be three numbers, such as [0, 1, 0].");
    std::array<double, 3> result{};
    for (std::size_t i = 0; i < 3; ++i)
    {
        if (!value[i].is_number()) Refuse(std::string("\"") + name + "\" must be three numbers.");
        result[i] = value[i].get<double>();
        if (!std::isfinite(result[i]) || std::abs(result[i]) > kMaxCoordinate)
            Refuse(std::string("\"") + name + "\" has a number that is too large or not a number.");
    }
    return result;
}

/// Plain C# file names only: "Door.cs", never a folder or a path.
inline std::string CheckedScriptName(std::string name)
{
    if (name.size() < 4 || name.size() > 120 || name.substr(name.size() - 3) != ".cs")
        Refuse("A script is named like \"Door.cs\": letters, digits and _ followed by .cs.");
    const auto stem = std::string_view(name).substr(0, name.size() - 3);
    const auto first = stem.front();
    const bool startsWell = (first >= 'A' && first <= 'Z') || (first >= 'a' && first <= 'z') || first == '_';
    const bool plain = std::all_of(stem.begin(), stem.end(), [](char c)
    {
        return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_';
    });
    if (!startsWell || !plain)
        Refuse("A script is named like \"Door.cs\": letters, digits and _ followed by .cs. "
               "Folders and paths are not allowed.");
    return name;
}

inline std::string CheckedScriptText(const Json& args)
{
    const auto& value = Field(args, "text");
    if (!value.is_string()) Refuse("\"text\" is required: the whole C# file.");
    auto text = value.get<std::string>();
    if (text.size() > kMaxScriptBytes) Refuse("A script can be at most 512 KB.");
    if (text.find('\0') != std::string::npos) Refuse("A script is text.");
    return text;
}

// ─── Reading the project ────────────────────────────────────────────────────

inline const char* DimensionName(SceneDimension dimension)
{
    return dimension == SceneDimension::TwoD ? "2D" : "3D";
}

inline Json RoundedVector(const std::array<double, 3>& v)
{
    Json out = Json::array();
    for (double x : v) out.push_back(std::round(x * 10000.0) / 10000.0);
    return out;
}

inline Json TransformJson(const SceneTransformReadModel& transform)
{
    return {
        {"position", RoundedVector(transform.position)},
        {"rotationDegrees", RoundedVector(RotationToEulerDegrees(transform.rotation))},
        {"scale", RoundedVector(transform.scale)},
    };
}

inline Json ComponentJson(const SceneComponentReadModel& component)
{
    auto parsed = Json::parse(component.canonicalProperties, nullptr, false);
    if (parsed.is_discarded() || !parsed.is_object()) parsed = Json::object();
    parsed["type"] = component.type;
    return parsed;
}

inline Json EntityJson(const SceneEntityReadModel& entity, bool withComponents)
{
    Json out = {
        {"id", entity.entityId},
        {"name", entity.name},
        {"kind", entity.kind},
        {"place", entity.place},
        {"parentId", entity.parentEntityId ? Json(*entity.parentEntityId) : Json(nullptr)},
    };
    if (entity.transform) out["transform"] = TransformJson(*entity.transform);
    if (withComponents)
    {
        Json components = Json::array();
        for (const auto& component : entity.components)
            if (component.type != "Transform") components.push_back(ComponentJson(component));
        out["components"] = std::move(components);
    }
    else
    {
        Json types = Json::array();
        for (const auto& component : entity.components)
            if (component.type != "Transform") types.push_back(component.type);
        out["componentTypes"] = std::move(types);
    }
    return out;
}

inline std::string SceneProblem(const SceneDocument& scene, std::string fallback)
{
    const auto& diagnostics = scene.Diagnostics();
    if (!diagnostics.empty() && !diagnostics.back().message.empty())
        return fallback + " " + diagnostics.back().message;
    return fallback;
}

inline std::string ScriptFileName(const CSharpSourceDocument& script)
{
    return script.Snapshot().canonicalSourcePath.filename().string();
}

inline std::string ScriptStem(const CSharpSourceDocument& script)
{
    return script.Snapshot().canonicalSourcePath.stem().string();
}

inline std::string BehaviorModuleOf(const SceneComponentReadModel& component)
{
    const auto parsed = Json::parse(component.canonicalProperties, nullptr, false);
    if (!parsed.is_object()) return {};
    return parsed.value("behaviorModuleId", std::string{});
}

/// The components of a new object, Transform first, set where asked.
inline Json BuildObjectComponents(const Json& args, std::string& kind)
{
    Json components = Json::array();
    if (const auto preset = OptionalString(args, "preset"))
    {
        const auto* found = FindSceneObjectPreset(*preset);
        if (!found)
            Refuse("There is no preset \"" + *preset + "\". saga_list_catalog with what=\"objects\" lists them.");
        components = Json::parse(found->componentsJson, nullptr, false);
        if (!components.is_array()) components = Json::array();
        if (kind.empty()) kind = found->kind;
    }
    else if (!kind.empty())
    {
        for (const auto& needed : ComponentsForKind(kind))
        {
            auto component = Json::parse(needed.json, nullptr, false);
            if (component.is_object()) components.push_back(std::move(component));
        }
    }

    const auto& extra = Field(args, "components");
    if (!extra.is_null())
    {
        if (!extra.is_array()) Refuse("\"components\" must be a list of components, each with its \"type\".");
        if (extra.size() > kMaxComponents) Refuse("An object can be given at most 64 components at once.");
        for (const auto& component : extra)
        {
            if (!component.is_object() || !component.contains("type") || !component["type"].is_string())
                Refuse("Each component needs its \"type\", such as {\"type\": \"RigidBody\"}.");
            const auto type = component["type"].get<std::string>();
            // A given component replaces the preset's of the same type;
            // behaviors are kept, an object may run several.
            if (type != "BehaviorAttachment")
                components.erase(std::remove_if(components.begin(), components.end(),
                    [&](const Json& c) { return c.is_object() && c.value("type", std::string{}) == type; }),
                    components.end());
            components.push_back(component);
        }
    }

    // Transform first, with the place the agent asked for.
    Json transform = {{"type", "Transform"}, {"position", {0, 0, 0}},
                      {"rotation", {0, 0, 0, 1}}, {"scale", {1, 1, 1}}};
    for (auto it = components.begin(); it != components.end(); ++it)
        if (it->is_object() && it->value("type", std::string{}) == "Transform")
        {
            transform.update(*it);
            components.erase(it);
            break;
        }
    if (const auto position = OptionalVector(args, "position"))
        transform["position"] = {(*position)[0], (*position)[1], (*position)[2]};
    if (const auto degrees = OptionalVector(args, "rotationDegrees"))
    {
        const auto q = EulerDegreesToRotation(*degrees);
        transform["rotation"] = {q[0], q[1], q[2], q[3]};
    }
    if (const auto scale = OptionalVector(args, "scale"))
        transform["scale"] = {(*scale)[0], (*scale)[1], (*scale)[2]};
    components.insert(components.begin(), std::move(transform));
    return components;
}

} // namespace SagaEditor::AgentLinkDetail
