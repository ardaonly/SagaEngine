// SPDX-License-Identifier: MPL-2.0
/// @file SceneObjectPresets.cpp
/// @brief The built-in ready-made scene objects.

#include "SagaEditor/SceneEditing/SceneObjectPresets.h"

#include <cctype>
#include <utility>

namespace SagaEditor
{
namespace
{
constexpr const char* kCamera =
    R"({"type":"Camera","projection":"Perspective","primary":false,)"
    R"("verticalFovDegrees":60,"nearClip":0.1,"farClip":200})";
constexpr const char* kLight =
    R"({"type":"DirectionalLight","color":[1,1,1],"intensity":1,"castsShadows":true})";
// Shapes that come with the engine, so a project needs no asset file for them.
constexpr const char* kCube =
    R"({"type":"MeshRenderer","meshAssetId":"saga.primitive.cube.mesh",)"
    R"("materialAssetId":"saga.primitive.cube.material"})";
constexpr const char* kPlane =
    R"({"type":"MeshRenderer","meshAssetId":"saga.primitive.plane.mesh",)"
    R"("materialAssetId":"saga.primitive.plane.material"})";

std::string Transform(const std::string& height)
{
    return R"({"type":"Transform","position":[0,)" + height +
        R"(,0],"rotation":[0,0,0,1],"scale":[1,1,1]})";
}

std::string Components(const std::string& extra = {}, const std::string& height = "0")
{
    return "[" + Transform(height) + (extra.empty() ? "" : "," + extra) + "]";
}
}

const std::vector<SceneObjectPreset>& BuiltinSceneObjectPresets()
{
    static const std::vector<SceneObjectPreset> presets{
        {"empty", "Empty", Components()},
        {"cube", "Cube", Components(kCube, "0.5")}, // Rests on the ground.
        {"plane", "Plane", Components(kPlane)},
        {"camera", "Camera", Components(kCamera)},
        {"light", "Light", Components(kLight)},
    };
    return presets;
}

const std::vector<SceneComponentPreset>& BuiltinComponentPresets()
{
    static const std::vector<SceneComponentPreset> presets{
        {"MeshRenderer", "Shape", kCube},
        {"Camera", "Camera", kCamera},
        {"DirectionalLight", "Light", kLight},
    };
    return presets;
}

namespace
{
// "castsShadows" -> "Casts shadows", "SwingDoor" -> "Swing door".
std::string SplitWords(std::string_view name)
{
    std::string words;
    for (std::size_t index = 0; index < name.size(); ++index)
    {
        const auto character = static_cast<unsigned char>(name[index]);
        const bool upper = std::isupper(character) != 0;
        const bool afterLower = index > 0 && std::islower(static_cast<unsigned char>(name[index - 1])) != 0;
        if (upper && afterLower) words.push_back(' ');
        if (character == '_' || character == '-') { words.push_back(' '); continue; }
        words.push_back(static_cast<char>(words.empty() ? std::toupper(character) : std::tolower(character)));
    }
    return words;
}
}

std::string ComponentDisplayName(std::string_view type)
{
    for (const auto& preset : BuiltinComponentPresets())
        if (preset.type == type) return preset.displayName;
    static const std::pair<std::string_view, std::string_view> names[] = {
        {"Transform", "Transform"},
        {"BehaviorAttachment", "Behavior"},
        {"ScriptBehavior", "Behavior"},
        {"ScriptActionBinding", "Input action"},
        {"ScriptEventBinding", "Trigger action"},
        {"TriggerVolume", "Trigger zone"},
        {"TriggerParticipant", "Trigger body"},
        {"RigidBody", "Physics body"},
        {"ReplicatedBody", "Networked body"},
        {"Tilemap", "Tiles"},
    };
    for (const auto& [engineName, shownName] : names)
        if (engineName == type) return std::string(shownName);
    return SplitWords(type);
}

std::string ComponentFieldDisplayName(std::string_view type, std::string_view key)
{
    if (type == "DirectionalLight" && key == "intensity") return "Brightness";
    if (type == "TriggerVolume" && key == "acceptedCategory") return "Lets in";
    static const std::pair<std::string_view, std::string_view> names[] = {
        {"castsShadows", "Casts shadows"},
        {"meshAssetId", "Shape"},
        {"materialAssetId", "Material"},
        {"primary", "Main camera"},
        {"verticalFovDegrees", "Field of view"},
        {"behaviorModuleId", "Script"},
        {"behaviorTypeId", "Script"},
        {"attachmentId", "Behavior name"},
        {"targetAttachmentId", "Behavior"},
        {"instanceConfiguration", "Settings"},
        {"requiredCapabilities", "Uses"},
        {"inputActionId", "When input"},
        {"namedActionId", "Runs"},
        {"eventType", "When"},
        {"sourceEntityId", "Zone"},
        {"targetEntityId", "Object"},
        {"bounds", "Size"},
    };
    for (const auto& [engineName, shownName] : names)
        if (engineName == key) return std::string(shownName);
    auto trimmed = key;
    if (trimmed.size() > 2 && trimmed.substr(trimmed.size() - 2) == "Id")
        trimmed.remove_suffix(2);
    return SplitWords(trimmed);
}

const SceneObjectPreset* FindSceneObjectPreset(const std::string& id)
{
    for (const auto& preset : BuiltinSceneObjectPresets())
        if (preset.id == id) return &preset;
    return nullptr;
}

} // namespace SagaEditor
