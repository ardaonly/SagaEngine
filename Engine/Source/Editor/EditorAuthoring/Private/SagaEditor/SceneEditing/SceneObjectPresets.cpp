// SPDX-License-Identifier: MPL-2.0
/// @file SceneObjectPresets.cpp
/// @brief The built-in ready-made scene objects.

#include "SagaEditor/SceneEditing/SceneObjectPresets.h"
#include "SagaEditor/SceneEditing/Tilemap.h"

#include <cctype>
#include <initializer_list>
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
// A 2D picture: the engine's white square, one meter across, in the middle
// layer. A sprite imported from a picture names its own asset.
constexpr const char* kSprite =
    R"({"type":"Sprite","spriteAssetId":"saga.primitive.sprite-square","color":[1,1,1,1],)"
    R"("flipX":false,"flipY":false,"layer":"Middle","order":0})";

// A body that falls, rolls and is pushed: a one-metre box by default.
constexpr const char* kRigidBody =
    R"({"type":"RigidBody","bodyType":"Dynamic","mass":1,"linearDamping":0.05,)"
    R"("angularDamping":0.05,"gravityScale":1,"fixedRotation":false})";
constexpr const char* kBoxCollider =
    R"({"type":"Collider","shape":"Box","size":[1,1,1],"center":[0,0,0],)"
    R"("friction":0.6,"restitution":0.1,"isTrigger":false,"layer":0})";
// A person's size: the capsule a character walks with.
constexpr const char* kCharacterCollider =
    R"({"type":"Collider","shape":"Capsule","size":[1,1,1],"center":[0,0,0],)"
    R"("friction":0,"restitution":0,"isTrigger":false,"layer":0})";
constexpr const char* kTriggerVolume =
    R"({"type":"TriggerVolume","bounds":[2,2,2],"enabled":true,"acceptedCategory":"Player"})";

std::string Transform(const std::string& height, const std::string& scale = "1,1,1")
{
    return R"({"type":"Transform","position":[0,)" + height +
        R"(,0],"rotation":[0,0,0,1],"scale":[)" + scale + "]}";
}

std::string Components(const std::string& extra = {}, const std::string& height = "0",
                       const std::string& scale = "1,1,1")
{
    return "[" + Transform(height, scale) + (extra.empty() ? "" : "," + extra) + "]";
}

std::string Join(std::initializer_list<const char*> parts)
{
    std::string joined;
    for (const char* part : parts) joined += (joined.empty() ? "" : ",") + std::string(part);
    return joined;
}
}

const std::vector<SceneObjectPreset>& BuiltinSceneObjectPresets()
{
    static const std::vector<SceneObjectPreset> presets{
        {"empty", "Empty", Components(), "Group"},
        {"cube", "Cube", Components(kCube, "0.5"), "Part"}, // Rests on the ground.
        {"plane", "Plane", Components(kPlane), "Part"},
        {"sprite", "Sprite", Components(kSprite), "Sprite"},
        {"physics-body", "Physics body", Components(Join({kCube, kRigidBody, kBoxCollider}), "0.5"),
         "PhysicsBody"},
        // Stands on the ground: the capsule's middle is half its height up.
        {"character", "Character", Components(Join({kCube, kCharacterCollider}), "0.9", "0.8,1.8,0.8"),
         "Character"},
        {"player-start", "Player start", Components(), "PlayerStart"},
        {"trigger-zone", "Trigger zone", Components(kTriggerVolume, "1"), "TriggerZone"},
        {"camera", "Camera", Components(kCamera), "Camera"},
        {"light", "Light", Components(kLight), "Light"},
    };
    return presets;
}

std::vector<SceneKindComponent> ComponentsForKind(std::string_view kind)
{
    if (kind == "Part") return {{"MeshRenderer", kCube}};
    if (kind == "Sprite") return {{"Sprite", kSprite}};
    if (kind == "PhysicsBody") return {{"MeshRenderer", kCube}, {"RigidBody", kRigidBody}, {"Collider", kBoxCollider}};
    if (kind == "Character") return {{"Collider", kCharacterCollider}};
    if (kind == "TriggerZone") return {{"TriggerVolume", kTriggerVolume}};
    if (kind == "Camera") return {{"Camera", kCamera}};
    if (kind == "Light") return {{"DirectionalLight", kLight}};
    if (kind == "Tilemap") return {{"Tilemap", TilemapJson(DefaultTilemap())}};
    return {};
}

const std::vector<SceneComponentPreset>& BuiltinComponentPresets()
{
    static const std::vector<SceneComponentPreset> presets{
        {"MeshRenderer", "Shape", kCube},
        {"Camera", "Camera", kCamera},
        {"DirectionalLight", "Light", kLight},
        // A 2D scene's camera follows the player, eases and keeps pixel art sharp.
        {"Camera2D", "2D camera",
         R"({"type":"Camera2D","followEntityId":"player","smoothing":0.15,"offset":[0,1],"deadZone":[1,0.5],)"
         R"("pixelsPerUnit":0})"},
        // A far layer moves less with the camera.
        {"Parallax", "Parallax", R"({"type":"Parallax","factor":[0.5,0.5]})"},
        // The screen darkens as the game leaves the scene and clears as it arrives.
        {"SceneFade", "Scene fade", R"({"type":"SceneFade","fadeOut":0.35,"fadeIn":0.35,"color":[0,0,0]})"},
        // Seen from above nothing falls; a side view can pull another way.
        {"Gravity2D", "2D gravity", R"({"type":"Gravity2D","gravity":[0,0]})"},
        // Hangs the object on another, or on the world: a door, a rope, a lift.
        {"Joint2D", "2D joint", R"({"type":"Joint2D","joint":"Hinge","connectedEntityId":"","anchor":[0,0]})"},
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
        {"SpriteAnimation", "Animation"},
        {"CharacterAnimation", "Character animation"},
        {"Camera2D", "2D camera"},
        {"SceneFade", "Scene fade"},
        {"Gravity2D", "2D gravity"},
        {"Joint2D", "2D joint"},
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
        {"spriteAssetId", "Picture"},
        {"flipX", "Flip across"},
        {"flipY", "Flip up and down"},
        {"clips", "Animations"},
        {"playing", "Plays"},
        {"rigAssetId", "Character"},
        {"transition", "Change seconds"},
        {"followMotion", "Follows movement"},
        {"faceMovement", "Faces movement"},
        {"view", "Seen from"},
        {"sortByY", "Lower is in front"},
        {"events", "Events"},
        {"followEntityId", "Follows"},
        {"deadZone", "Free area"},
        {"pixelsPerUnit", "Pixels per meter"},
        {"factor", "Moves with camera"},
        {"fadeOut", "Fade out"},
        {"fadeIn", "Fade in"},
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
