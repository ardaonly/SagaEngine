// SPDX-License-Identifier: MPL-2.0
/// @file RuntimePlayContractsScene.cpp
/// @brief Reading the verified scene artifact a Play runs.

#include "SagaEngine/Core/Platform/ErrorText.h"
#include "SagaRuntime/Play/RuntimePlayContractsDetail.h"

#include <SagaEngine/Input/Mapping/DigitalActionMap.h>
#include "SagaRuntime/Play/RuntimePlayContracts.hpp"
#include <nlohmann/json.hpp>
#include <openssl/evp.h>
#include <algorithm>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <limits>
#include <set>
#include <sstream>
#include <tuple>
namespace SagaRuntime::Play
{
using namespace RuntimePlayContractsDetail;

namespace
{
/// Empty when it is not whole.
[[nodiscard]] std::optional<RuntimeCharacterAnimation> ReadCharacterAnimation(const Json& component)
{
    const auto speed = FiniteNumberOr(component, "speed", -1.0);
    const auto transition = FiniteNumberOr(component, "transition", -1.0);
    if (!ExactFields(component, {"clips", "playing", "rigAssetId", "rigHash", "speed", "transition", "type"}) ||
        !NonEmptyString(component, "rigAssetId") || !IsSha256(component.value("rigHash", std::string{})) ||
        !NonEmptyString(component, "playing") || !(speed > 0.0 && speed <= 10.0) ||
        !(transition >= 0.0 && transition <= 5.0) || !component.contains("clips") ||
        !component["clips"].is_array() || component["clips"].empty() || component["clips"].size() > 256)
        return std::nullopt;
    RuntimeCharacterAnimation animation;
    std::set<std::string> names;
    for (const auto& clip : component["clips"])
    {
        if (!ExactFields(clip, {"loop", "name"}) || !NonEmptyString(clip, "name") || !clip.contains("loop") ||
            !clip["loop"].is_boolean() || !names.insert(clip["name"].get<std::string>()).second)
            return std::nullopt;
        animation.clips.push_back({clip["name"].get<std::string>(), clip["loop"].get<bool>()});
    }
    animation.rig = {component["rigAssetId"].get<std::string>(), component["rigHash"].get<std::string>()};
    animation.playing = component["playing"].get<std::string>();
    animation.speed = speed;
    animation.transition = transition;
    if (!names.contains(animation.playing)) return std::nullopt;
    return animation;
}

/// A string field holding one of `allowed`.
bool OneOfString(const Json& value, std::string_view name, std::initializer_list<std::string_view> allowed)
{
    if (!NonEmptyString(value, name)) return false;
    const auto& text = value.at(std::string(name)).get_ref<const std::string&>();
    return std::find(allowed.begin(), allowed.end(), text) != allowed.end();
}

/// The kinds of scene object (scene schema 3), as the packager writes them.
constexpr std::initializer_list<std::string_view> kRuntimeSceneKinds{
    "Group", "Part", "Sprite", "PhysicsBody", "Character", "PlayerStart",
    "TriggerZone", "Camera", "Light", "Tilemap"};

template <std::size_t N>
bool NumberArray(const Json& value, std::string_view name, std::array<double, N>& output)
{
    const auto iterator = value.find(std::string(name));
    if (iterator == value.end() || !iterator->is_array() || iterator->size() != N) return false;
    for (std::size_t index = 0; index < N; ++index)
    {
        if (!(*iterator)[index].is_number()) return false;
        output[index] = (*iterator)[index].get<double>();
        if (!std::isfinite(output[index])) return false;
    }
    return true;
}

/// A Joint2D component, or nothing when it breaks a rule. `self` is its
/// own object's id, which it may not join.
std::optional<RuntimeJoint2D> ReadJoint2D(const Json& component, const std::string& self)
{
    RuntimeJoint2D joint;
    if (!ExactFields(component, {"anchor", "axis", "breakForce", "collideConnected", "connectedAnchor",
                                 "connectedEntityId", "joint", "limit", "motor", "spring", "type"}) ||
        !OneOfString(component, "joint", {"Hinge", "Distance", "Slider", "Wheel", "Weld"}) ||
        !component.contains("connectedEntityId") || !component["connectedEntityId"].is_string() ||
        !NumberArray(component, "anchor", joint.anchor))
        return std::nullopt;
    joint.joint = component["joint"].get<std::string>();
    joint.connectedEntityId = component["connectedEntityId"].get<std::string>();
    if (joint.connectedEntityId == self) return std::nullopt;
    const bool distance = joint.joint == "Distance";
    const bool sliding = joint.joint == "Slider" || joint.joint == "Wheel";
    const auto far = [](const std::array<double, 2>& point)
    { return std::fabs(point[0]) > 10000.0 || std::fabs(point[1]) > 10000.0; };
    if (far(joint.anchor)) return std::nullopt;
    if (component.contains("connectedAnchor") &&
        (!distance || !NumberArray(component, "connectedAnchor", joint.connectedAnchor) || far(joint.connectedAnchor)))
        return std::nullopt;
    if (component.contains("axis") &&
        (!sliding || !NumberArray(component, "axis", joint.axis) || far(joint.axis) ||
         std::hypot(joint.axis[0], joint.axis[1]) < 1e-6))
        return std::nullopt;
    if (component.contains("collideConnected"))
    {
        if (!component["collideConnected"].is_boolean()) return std::nullopt;
        joint.collideConnected = component["collideConnected"].get<bool>();
    }
    std::array<double, 2> pair{};
    if (component.contains("limit"))
    {
        // A Hinge turns at most about 178 degrees each way.
        const double most = joint.joint == "Hinge" ? 3.1 : 10000.0;
        if (joint.joint == "Weld" || !NumberArray(component, "limit", pair) || pair[0] > pair[1] ||
            pair[0] < -most || pair[1] > most || (distance && pair[0] < 0.0))
            return std::nullopt;
        joint.limit = pair;
    }
    if (component.contains("motor"))
    {
        if (joint.joint == "Weld" || !NumberArray(component, "motor", pair) || std::fabs(pair[0]) > 1000.0 ||
            pair[1] < 0.0 || pair[1] > 1.0e7)
            return std::nullopt;
        joint.motor = pair;
    }
    if (component.contains("spring"))
    {
        if (!NumberArray(component, "spring", pair) || pair[0] < 0.0 || pair[0] > 60.0 || pair[1] < 0.0 ||
            pair[1] > 10.0)
            return std::nullopt;
        joint.spring = pair;
    }
    joint.breakForce = FiniteNumberOr(component, "breakForce", 0.0);
    if (component.contains("breakForce") &&
        (!component["breakForce"].is_number() || !(joint.breakForce >= 0.0) || joint.breakForce > 1.0e9))
        return std::nullopt;
    return joint;
}

} // namespace

ArtifactLoadResult<RuntimeSceneArtifact> LoadRuntimeSceneArtifact(
    const std::filesystem::path& path, const ContentPack* pack)
{
    std::error_code error;
    const auto bytes = pack ? pack->Read(path, error) : ReadFile(path, error);
    if (error && pack) return ArtifactFailure<RuntimeSceneArtifact>(
        "Runtime.Content.ObjectInvalid", "Content.pak has a missing or damaged object.", path);
    if (error) return ArtifactFailure<RuntimeSceneArtifact>("Runtime.Scene.ReadFailed", SagaEngine::Core::ErrorText(error), path);
    Json root;
    try { root = Json::parse(bytes); }
    catch (const Json::exception& exception)
    { return ArtifactFailure<RuntimeSceneArtifact>("Runtime.Scene.JsonInvalid", exception.what(), path); }
    ArtifactLoadResult<RuntimeSceneArtifact> result;
    if (!ValidateWrapper(root, "runtime.scene", result.diagnostics)) return result;
    const auto& payload = root["payload"];
    const auto sceneSchema = payload.value("schemaVersion", 1);
    const bool payloadFieldsValid = sceneSchema == 1
        ? ExactFields(payload, {"entities", "sceneId"}) ||
          ExactFields(payload, {"entities", "sceneId", "schemaVersion"})
        : sceneSchema == 2
        ? ExactFields(payload, {"entities", "sceneId", "schemaVersion"})
        : sceneSchema == 3 &&
          ExactFields(payload, {"dimension", "entities", "sceneId", "schemaVersion"}) &&
          OneOfString(payload, "dimension", {"2D", "3D"});
    if (!payloadFieldsValid || !NonEmptyString(payload, "sceneId") ||
        !payload.contains("entities") || !payload["entities"].is_array())
    {
        result.diagnostics.push_back(Error("Runtime.Scene.PayloadInvalid",
            "Runtime scene payload requires only sceneId and entities."));
        return result;
    }
    RuntimeSceneArtifact scene;
    scene.schemaVersion = static_cast<std::uint32_t>(sceneSchema);
    scene.twoDimensional = sceneSchema == 3 && payload["dimension"] == "2D";
    scene.artifactId = root["artifactId"].get<std::string>();
    scene.contentHash = root["contentHash"].get<std::string>();
    scene.sourceHash = root["sourceHash"].get<std::string>();
    std::set<std::string> entityIds;
    std::set<std::string> attachmentIds;
    std::map<std::string, std::string> parents;
    for (const auto& source : payload["entities"])
    {
        const bool fields = sceneSchema >= 3
            ? ExactFields(source, {"components", "entityId", "kind", "name", "parentEntityId", "place"}) &&
              OneOfString(source, "kind", kRuntimeSceneKinds) &&
              OneOfString(source, "place", {"World", "ServerStorage", "PlayerTemplate"})
            : ExactFields(source, {"components", "entityId", "name", "parentEntityId"});
        if (!fields ||
            !NonEmptyString(source, "entityId") || !NonEmptyString(source, "name") ||
            !source.contains("components") || !source["components"].is_array())
        {
            result.diagnostics.push_back(Error("Runtime.Scene.EntityInvalid",
                "Runtime entity identity, name, kind, place, parent, or component array is invalid."));
            continue;
        }
        RuntimeSceneEntity entity;
        entity.entityId = source["entityId"].get<std::string>();
        entity.name = source["name"].get<std::string>();
        if (sceneSchema >= 3)
        {
            entity.kind = source["kind"].get<std::string>();
            const auto& place = source["place"].get_ref<const std::string&>();
            entity.place = place == "ServerStorage" ? RuntimeScenePlace::ServerStorage
                : place == "PlayerTemplate" ? RuntimeScenePlace::PlayerTemplate
                : RuntimeScenePlace::World;
        }
        if (!entityIds.insert(entity.entityId).second)
            result.diagnostics.push_back(Error("Runtime.Scene.EntityDuplicate",
                "Runtime scene entity ids must be unique.", entity.entityId));
        if (!source["parentEntityId"].is_null())
        {
            if (!source["parentEntityId"].is_string() || source["parentEntityId"].get_ref<const std::string&>().empty())
                result.diagnostics.push_back(Error("Runtime.Scene.ParentInvalid",
                    "Runtime parent identity must be null or a non-empty string.", entity.entityId));
            else
            {
                entity.parentEntityId = source["parentEntityId"].get<std::string>();
                parents[entity.entityId] = *entity.parentEntityId;
            }
        }
        std::set<std::string> componentTypes;
        for (const auto& component : source["components"])
        {
            if (!NonEmptyString(component, "type"))
            { result.diagnostics.push_back(Error("Runtime.Scene.ComponentInvalid", "Component type is required.", entity.entityId)); continue; }
            const auto type = component["type"].get<std::string>();
            const bool repeatable = type == "ScriptActionBinding" ||
                type == "ScriptEventBinding" || type == "BehaviorAttachment" || type == "Joint2D";
            if (!repeatable && !componentTypes.insert(type).second)
            { result.diagnostics.push_back(Error("Runtime.Scene.ComponentDuplicate", "Singular component type is duplicated.", entity.entityId + "#" + type)); continue; }
            if (type == "Transform")
            {
                if (!ExactFields(component, {"position", "rotation", "scale", "type"}) ||
                    !NumberArray(component, "position", entity.transform.position) ||
                    !NumberArray(component, "rotation", entity.transform.rotation) ||
                    !NumberArray(component, "scale", entity.transform.scale))
                    result.diagnostics.push_back(Error("Runtime.Scene.TransformInvalid", "Transform vectors are malformed or non-finite.", entity.entityId));
            }
            else if (type == "MeshRenderer")
            {
                if (!ExactFields(component, {"materialAssetId", "materialHash", "meshAssetId", "meshHash", "type"}) ||
                    !NonEmptyString(component, "meshAssetId") || !NonEmptyString(component, "materialAssetId") ||
                    !IsSha256(component.value("meshHash", std::string{})) ||
                    !IsSha256(component.value("materialHash", std::string{})))
                    result.diagnostics.push_back(Error("Runtime.Scene.MeshRendererInvalid", "MeshRenderer identities and hashes are invalid.", entity.entityId));
                else entity.meshRenderer = RuntimeMeshRenderer{
                    {component["meshAssetId"].get<std::string>(), component["meshHash"].get<std::string>()},
                    {component["materialAssetId"].get<std::string>(), component["materialHash"].get<std::string>()}};
            }
            else if (type == "Sprite" && sceneSchema >= 2)
            {
                RuntimeSprite sprite;
                const auto layer = FiniteNumberOr(component, "layer", -1.0);
                const auto order = FiniteNumberOr(component, "order", std::numeric_limits<double>::quiet_NaN());
                if (!ExactFields(component, {"color", "flipX", "flipY", "layer", "order", "sortByY", "type"}) ||
                    (component.contains("sortByY") && !component["sortByY"].is_boolean()) ||
                    !NumberArray(component, "color", sprite.color) ||
                    std::any_of(sprite.color.begin(), sprite.color.end(),
                        [](const double value) { return value < 0.0; }) ||
                    !component.contains("flipX") || !component["flipX"].is_boolean() ||
                    !component.contains("flipY") || !component["flipY"].is_boolean() ||
                    !(layer >= 0.0 && layer <= 2.0) || std::floor(layer) != layer ||
                    !std::isfinite(order) || std::floor(order) != order || std::fabs(order) > 1.0e6)
                    result.diagnostics.push_back(Error("Runtime.Scene.SpriteInvalid",
                        "Sprite needs color[4], flipX, flipY, a layer from 0 to 2 and a whole order.",
                        entity.entityId));
                else
                {
                    sprite.flipX = component["flipX"].get<bool>();
                    sprite.flipY = component["flipY"].get<bool>();
                    sprite.layer = static_cast<std::int32_t>(layer);
                    sprite.order = static_cast<std::int32_t>(order);
                    sprite.sortByY = component.value("sortByY", false);
                    entity.sprite = sprite;
                }
            }
            else if (type == "SpriteAnimation" && sceneSchema >= 2)
            {
                RuntimeSpriteAnimation animation;
                const auto view = !component.contains("view") ? std::string{"Side"}
                    : component["view"].is_string() ? component["view"].get<std::string>() : std::string{};
                bool valid = ExactFields(component, {"clips", "faceMovement", "followMotion", "playing", "type", "view"}) &&
                    (view == "Side" || view == "TopDown") &&
                    component.contains("clips") && component["clips"].is_array() &&
                    !component["clips"].empty() && component["clips"].size() <= 64 &&
                    NonEmptyString(component, "playing") &&
                    component.contains("followMotion") && component["followMotion"].is_boolean() &&
                    component.contains("faceMovement") && component["faceMovement"].is_boolean();
                std::set<std::string> names;
                for (const auto& clip : valid ? component["clips"] : Json::array())
                {
                    RuntimeSpriteClip parsed;
                    const auto fps = FiniteNumberOr(clip, "framesPerSecond", -1.0);
                    if (!ExactFields(clip, {"events", "frames", "framesPerSecond", "loop", "name"}) || !NonEmptyString(clip, "name") ||
                        !(fps > 0.0 && fps <= 120.0) || !clip.contains("loop") || !clip["loop"].is_boolean() ||
                        !clip.contains("frames") || !clip["frames"].is_array() || clip["frames"].empty() ||
                        clip["frames"].size() > 256)
                    { valid = false; break; }
                    parsed.name = clip["name"].get<std::string>();
                    parsed.framesPerSecond = fps;
                    parsed.loop = clip["loop"].get<bool>();
                    for (const auto& frame : clip["frames"])
                    {
                        if (!ExactFields(frame, {"materialAssetId", "materialHash", "meshAssetId", "meshHash"}) ||
                            !NonEmptyString(frame, "meshAssetId") || !NonEmptyString(frame, "materialAssetId") ||
                            !IsSha256(frame.value("meshHash", std::string{})) ||
                            !IsSha256(frame.value("materialHash", std::string{})))
                        { valid = false; break; }
                        parsed.frames.push_back(RuntimeMeshRenderer{
                            {frame["meshAssetId"].get<std::string>(), frame["meshHash"].get<std::string>()},
                            {frame["materialAssetId"].get<std::string>(), frame["materialHash"].get<std::string>()}});
                    }
                    if (valid && clip.contains("events"))
                    {
                        const auto& events = clip["events"];
                        valid = events.is_array() && events.size() <= 16;
                        for (const auto& event : valid ? events : Json::array())
                        {
                            const auto at = FiniteNumberOr(event, "frame", -1.0);
                            if (!ExactFields(event, {"frame", "name"}) || !NonEmptyString(event, "name") ||
                                !(at >= 1.0 && at <= static_cast<double>(parsed.frames.size())) ||
                                std::floor(at) != at)
                            { valid = false; break; }
                            parsed.events.push_back({static_cast<std::size_t>(at), event["name"].get<std::string>()});
                        }
                    }
                    if (!valid || !names.insert(parsed.name).second) { valid = false; break; }
                    animation.clips.push_back(std::move(parsed));
                }
                if (valid)
                {
                    animation.playing = component["playing"].get<std::string>();
                    animation.followMotion = component["followMotion"].get<bool>();
                    animation.faceMovement = component["faceMovement"].get<bool>();
                    animation.topDown = view == "TopDown";
                    valid = names.contains(animation.playing);
                }
                if (!valid)
                    result.diagnostics.push_back(Error("Runtime.Scene.SpriteAnimationInvalid",
                        "SpriteAnimation needs named clips of 1 to 256 frames at 0 to 120 frames a second, at most 16 events on their frames each, plays one of them and is seen from the Side or TopDown.",
                        entity.entityId));
                else entity.spriteAnimation = std::move(animation);
            }
            else if (type == "CharacterAnimation" && sceneSchema >= 2 && !scene.twoDimensional)
            {
                entity.characterAnimation = ReadCharacterAnimation(component);
                if (!entity.characterAnimation)
                    result.diagnostics.push_back(Error("Runtime.Scene.CharacterAnimationInvalid",
                        "CharacterAnimation needs its joints, 1 to 256 clips with names of their own, one of them playing at a speed above 0 and up to 10, and 0 to 5 seconds between them.",
                        entity.entityId));
            }
            else if (type == "Camera2D" && sceneSchema >= 2)
            {
                RuntimeCamera2D camera;
                const auto smoothing = FiniteNumberOr(component, "smoothing", -1.0);
                const auto pixels = FiniteNumberOr(component, "pixelsPerUnit", -1.0);
                bool valid = ExactFields(component, {"bounds", "deadZone", "followEntityId", "offset",
                                                     "pixelsPerUnit", "smoothing", "type"}) &&
                    component.contains("followEntityId") && component["followEntityId"].is_string() &&
                    smoothing >= 0.0 && smoothing <= 10.0 && pixels >= 0.0 && pixels <= 10000.0 &&
                    NumberArray(component, "offset", camera.offset) &&
                    NumberArray(component, "deadZone", camera.deadZone) &&
                    camera.deadZone[0] >= 0.0 && camera.deadZone[1] >= 0.0;
                if (valid && component.contains("bounds"))
                {
                    const auto& bounds = component["bounds"];
                    valid = ExactFields(bounds, {"max", "min"}) && NumberArray(bounds, "min", camera.boundsMin) &&
                        NumberArray(bounds, "max", camera.boundsMax) &&
                        camera.boundsMin[0] < camera.boundsMax[0] && camera.boundsMin[1] < camera.boundsMax[1];
                    camera.bounded = valid;
                }
                if (!valid)
                    result.diagnostics.push_back(Error("Runtime.Scene.Camera2DInvalid",
                        "Camera2D needs who it follows, smoothing from 0 to 10, offset[2], a dead zone of at least 0, "
                        "pixels per meter of at least 0 and, when bounded, min below max.", entity.entityId));
                else
                {
                    camera.followEntityId = component["followEntityId"].get<std::string>();
                    camera.smoothing = smoothing;
                    camera.pixelsPerUnit = pixels;
                    entity.camera2D = std::move(camera);
                }
            }
            else if (type == "Foldlight" && sceneSchema >= 3)
            {
                entity.foldlight = ReadFoldlight(component, scene.twoDimensional);
                if (!entity.foldlight)
                    result.diagnostics.push_back(Error("Runtime.Scene.FoldlightInvalid",
                        "Foldlight requires finite depth in 2D or a boolean upright in 3D.", entity.entityId));
            }
            else if (type == "Parallax" && sceneSchema >= 2)
            {
                std::array<double, 2> factor{1.0, 1.0};
                if (!ExactFields(component, {"factor", "type"}) || !NumberArray(component, "factor", factor) ||
                    factor[0] < 0.0 || factor[0] > 2.0 || factor[1] < 0.0 || factor[1] > 2.0)
                    result.diagnostics.push_back(Error("Runtime.Scene.ParallaxInvalid",
                        "Parallax needs factor[2], each from 0 to 2.", entity.entityId));
                else entity.parallax = factor;
            }
            else if (type == "SceneFade" && sceneSchema >= 2)
            {
                RuntimeSceneFade fade;
                fade.fadeOut = FiniteNumberOr(component, "fadeOut", -1.0);
                fade.fadeIn = FiniteNumberOr(component, "fadeIn", -1.0);
                if (!ExactFields(component, {"color", "fadeIn", "fadeOut", "type"}) ||
                    fade.fadeOut < 0.0 || fade.fadeOut > 5.0 || fade.fadeIn < 0.0 || fade.fadeIn > 5.0 ||
                    !NumberArray(component, "color", fade.color) ||
                    std::any_of(fade.color.begin(), fade.color.end(),
                        [](const double value) { return value < 0.0 || value > 1.0; }))
                    result.diagnostics.push_back(Error("Runtime.Scene.SceneFadeInvalid",
                        "SceneFade needs fadeOut and fadeIn from 0 to 5 seconds and color[3], each from 0 to 1.",
                        entity.entityId));
                else entity.sceneFade = fade;
            }
            else if (type == "Gravity2D" && sceneSchema >= 2)
            {
                std::array<double, 2> gravity{};
                if (!ExactFields(component, {"gravity", "type"}) || !NumberArray(component, "gravity", gravity) ||
                    std::any_of(gravity.begin(), gravity.end(),
                        [](const double value) { return std::fabs(value) > 1000.0; }))
                    result.diagnostics.push_back(Error("Runtime.Scene.Gravity2DInvalid",
                        "Gravity2D needs gravity[2], across and up, each from -1000 to 1000.", entity.entityId));
                else entity.gravity2D = gravity;
            }
            else if (type == "Joint2D" && sceneSchema >= 2)
            {
                auto joint = ReadJoint2D(component, entity.entityId);
                if (!scene.twoDimensional || !joint || entity.joints2D.size() >= kMaxJoints2DPerEntity)
                    result.diagnostics.push_back(Error("Runtime.Scene.Joint2DInvalid",
                        "Joint2D works in a 2D scene, at most 8 to an object: a Hinge, Distance, Slider, Wheel or "
                        "Weld to another object or to the world, with an anchor, and a limit, motor, spring and "
                        "break force each in range.", entity.entityId));
                else entity.joints2D.push_back(std::move(*joint));
            }
            else if (type == "BehaviorAttachment")
            {
                if (!ExactFields(component, {"attachmentId", "behaviorModuleId", "enabled",
                                              "instanceConfiguration", "requiredCapabilities",
                                              "scriptArtifactLogicalId", "type"}) ||
                    !NonEmptyString(component, "attachmentId") ||
                    !NonEmptyString(component, "behaviorModuleId") ||
                    !NonEmptyString(component, "scriptArtifactLogicalId") ||
                    !component.contains("enabled") || !component["enabled"].is_boolean() ||
                    !component.contains("instanceConfiguration") || !component["instanceConfiguration"].is_object() ||
                    !component.contains("requiredCapabilities") || !component["requiredCapabilities"].is_array())
                    result.diagnostics.push_back(Error("Runtime.Scene.BehaviorAttachmentInvalid", "BehaviorAttachment logical runtime contract is invalid.", entity.entityId));
                else
                {
                    RuntimeScriptBehavior behavior;
                    behavior.attachmentId = component["attachmentId"].get<std::string>();
                    behavior.behaviorModuleId = component["behaviorModuleId"].get<std::string>();
                    if (!attachmentIds.insert(behavior.attachmentId).second ||
                        !behavior.behaviorModuleId.starts_with("behavior://"))
                        result.diagnostics.push_back(Error(
                            "Runtime.Scene.BehaviorAttachmentIdentityInvalid",
                            "Attachment ids must be unique and module ids must use behavior://.",
                            entity.entityId));
                    behavior.scriptArtifactLogicalId = component["scriptArtifactLogicalId"].get<std::string>();
                    behavior.enabled = component["enabled"].get<bool>();
                    behavior.instanceConfigurationCanonicalJson = Canonical(component["instanceConfiguration"]);
                    for (const auto& capability : component["requiredCapabilities"])
                        if (capability.is_string() && !capability.get_ref<const std::string&>().empty())
                            behavior.requiredCapabilities.push_back(capability.get<std::string>());
                        else result.diagnostics.push_back(Error("Runtime.Scene.CapabilityInvalid", "Script capability is invalid.", entity.entityId));
                    // Instances are keyed by entity and module: one of each per entity.
                    if (FindScriptBehavior(entity.scriptBehaviors, behavior.behaviorModuleId))
                        result.diagnostics.push_back(Error("Runtime.Scene.BehaviorAttachmentModuleDuplicate",
                            "An entity holds each behavior module at most once.", entity.entityId));
                    entity.scriptBehaviors.push_back(std::move(behavior));
                }
            }
            else if (type == "ScriptBehavior")
            {
                if (!ExactFields(component, {"behaviorTypeId", "instanceConfiguration",
                                              "requiredCapabilities", "scriptArtifactLogicalId",
                                              "type"}) ||
                    !NonEmptyString(component, "behaviorTypeId") ||
                    !NonEmptyString(component, "scriptArtifactLogicalId") ||
                    !component.contains("instanceConfiguration") ||
                    !component["instanceConfiguration"].is_object() ||
                    !component.contains("requiredCapabilities") ||
                    !component["requiredCapabilities"].is_array())
                    result.diagnostics.push_back(Error("Runtime.Scene.ScriptBehaviorInvalid",
                        "Legacy ScriptBehavior runtime contract is invalid.", entity.entityId));
                else
                {
                    RuntimeScriptBehavior behavior;
                    behavior.behaviorModuleId = component["behaviorTypeId"].get<std::string>();
                    behavior.attachmentId = "legacy-attachment://" + entity.entityId + "/" +
                        behavior.behaviorModuleId;
                    behavior.scriptArtifactLogicalId =
                        component["scriptArtifactLogicalId"].get<std::string>();
                    behavior.instanceConfigurationCanonicalJson =
                        Canonical(component["instanceConfiguration"]);
                    behavior.legacyCSharpTypeIdentity = true;
                    for (const auto& capability : component["requiredCapabilities"])
                        if (capability.is_string() &&
                            !capability.get_ref<const std::string&>().empty())
                            behavior.requiredCapabilities.push_back(capability.get<std::string>());
                        else result.diagnostics.push_back(Error("Runtime.Scene.CapabilityInvalid",
                            "Script capability is invalid.", entity.entityId));
                    if (FindScriptBehavior(entity.scriptBehaviors, behavior.behaviorModuleId))
                        result.diagnostics.push_back(Error("Runtime.Scene.BehaviorAttachmentModuleDuplicate",
                            "An entity holds each behavior module at most once.", entity.entityId));
                    entity.scriptBehaviors.push_back(std::move(behavior));
                }
            }
            else if (type == "ScriptActionBinding")
            {
                const bool legacy = component.contains("behaviorTypeId");
                const bool shape = legacy
                    ? ExactFields(component, {"behaviorTypeId", "inputActionId",
                                               "namedActionId", "type"})
                    : ExactFields(component, {"behaviorModuleId", "inputActionId",
                                               "namedActionId", "targetAttachmentId", "type"});
                if (!shape ||
                    !(legacy ? NonEmptyString(component, "behaviorTypeId") :
                        NonEmptyString(component, "behaviorModuleId") &&
                        NonEmptyString(component, "targetAttachmentId")) ||
                    !NonEmptyString(component, "inputActionId") ||
                    !NonEmptyString(component, "namedActionId"))
                    result.diagnostics.push_back(Error("Runtime.Scene.ActionBindingInvalid", "Script action binding identities are required.", entity.entityId));
                else entity.actionBindings.push_back({component["inputActionId"].get<std::string>(),
                    component[legacy ? "behaviorTypeId" : "behaviorModuleId"].get<std::string>(),
                    legacy ? std::string{} : component["targetAttachmentId"].get<std::string>(),
                    component["namedActionId"].get<std::string>()});
            }
            else if (type == "TriggerParticipant" && sceneSchema >= 2)
            {
                RuntimeTriggerParticipant participant;
                if (!ExactFields(component, {"bounds", "category", "type"}) ||
                    !NumberArray(component, "bounds", participant.bounds) ||
                    std::any_of(participant.bounds.begin(), participant.bounds.end(),
                        [](const double value) { return value <= 0.0; }) ||
                    !NonEmptyString(component, "category"))
                    result.diagnostics.push_back(Error("Runtime.Scene.TriggerParticipantInvalid",
                        "TriggerParticipant requires positive bounds and category.", entity.entityId));
                else
                {
                    participant.category = component["category"].get<std::string>();
                    entity.triggerParticipant = std::move(participant);
                }
            }
            else if (type == "TriggerVolume" && sceneSchema >= 2)
            {
                RuntimeTriggerVolume volume;
                if (!ExactFields(component, {"acceptedCategory", "bounds", "enabled", "type"}) ||
                    !NumberArray(component, "bounds", volume.bounds) ||
                    std::any_of(volume.bounds.begin(), volume.bounds.end(),
                        [](const double value) { return value <= 0.0; }) ||
                    !component.contains("enabled") || !component["enabled"].is_boolean() ||
                    !NonEmptyString(component, "acceptedCategory"))
                    result.diagnostics.push_back(Error("Runtime.Scene.TriggerVolumeInvalid",
                        "TriggerVolume requires positive bounds, enabled, and acceptedCategory.",
                        entity.entityId));
                else
                {
                    volume.enabled = component["enabled"].get<bool>();
                    volume.acceptedCategory =
                        component["acceptedCategory"].get<std::string>();
                    entity.triggerVolume = std::move(volume);
                }
            }
            else if (type == "ScriptEventBinding" && sceneSchema >= 2)
            {
                const bool legacy = component.contains("behaviorTypeId");
                const bool shape = legacy
                    ? ExactFields(component, {"behaviorTypeId", "eventType", "namedActionId",
                                               "sourceEntityId", "targetEntityId", "type"})
                    : ExactFields(component, {"behaviorModuleId", "eventType", "namedActionId",
                                               "sourceEntityId", "targetAttachmentId",
                                               "targetEntityId", "type"});
                if (!shape ||
                    !(legacy ? NonEmptyString(component, "behaviorTypeId") :
                        NonEmptyString(component, "behaviorModuleId") &&
                        NonEmptyString(component, "targetAttachmentId")) ||
                    !NonEmptyString(component, "namedActionId") ||
                    !NonEmptyString(component, "sourceEntityId") ||
                    !NonEmptyString(component, "targetEntityId") ||
                    (component.value("eventType", std::string{}) != "TriggerEnter" &&
                     component.value("eventType", std::string{}) != "TriggerExit" &&
                     component.value("eventType", std::string{}) != "FocusLost"))
                    result.diagnostics.push_back(Error("Runtime.Scene.EventBindingInvalid",
                        "ScriptEventBinding identities and event type are invalid.",
                        entity.entityId));
                else entity.eventBindings.push_back({
                    component["eventType"].get<std::string>(),
                    component["sourceEntityId"].get<std::string>(),
                    component["targetEntityId"].get<std::string>(),
                    component[legacy ? "behaviorTypeId" : "behaviorModuleId"].get<std::string>(),
                    legacy ? std::string{} : component["targetAttachmentId"].get<std::string>(),
                    component["namedActionId"].get<std::string>()});
            }
            else if (type == "RigidBody" && sceneSchema >= 2)
            {
                RuntimeRigidBody body;
                const auto finite = [&](const char* name, double& out)
                {
                    out = FiniteNumberOr(component, name, std::numeric_limits<double>::quiet_NaN());
                    return std::isfinite(out);
                };
                if (!ExactFields(component, {"angularDamping", "bodyType", "fixedRotation",
                                              "gravityScale", "linearDamping", "mass", "type"}) ||
                    !NonEmptyString(component, "bodyType") ||
                    !finite("mass", body.mass) || !finite("linearDamping", body.linearDamping) ||
                    !finite("angularDamping", body.angularDamping) ||
                    !finite("gravityScale", body.gravityScale) ||
                    !component["fixedRotation"].is_boolean() ||
                    body.mass <= 0.0 || body.linearDamping < 0.0 || body.angularDamping < 0.0)
                    result.diagnostics.push_back(Error("Runtime.Scene.RigidBodyInvalid",
                        "RigidBody values are malformed or out of range.", entity.entityId));
                else
                {
                    body.bodyType = component["bodyType"].get<std::string>();
                    body.fixedRotation = component["fixedRotation"].get<bool>();
                    if (body.bodyType != "Dynamic" && body.bodyType != "Kinematic" &&
                        body.bodyType != "Static")
                        result.diagnostics.push_back(Error("Runtime.Scene.RigidBodyInvalid",
                            "RigidBody bodyType must be Dynamic, Kinematic, or Static.", entity.entityId));
                    else entity.rigidBody = std::move(body);
                }
            }
            else if (type == "Collider" && sceneSchema >= 2)
            {
                RuntimeCollider collider;
                const auto friction = FiniteNumberOr(component, "friction", -1.0);
                const auto restitution = FiniteNumberOr(component, "restitution", -1.0);
                const auto layer = FiniteNumberOr(component, "layer", -1.0);
                if (!ExactFields(component, {"center", "friction", "isTrigger", "layer", "oneWay",
                                              "points", "restitution", "shape", "size", "type"}) ||
                    !NonEmptyString(component, "shape") ||
                    !NumberArray(component, "size", collider.size) ||
                    !NumberArray(component, "center", collider.center) ||
                    std::any_of(collider.size.begin(), collider.size.end(),
                        [](const double value) { return !(value > 0.0); }) ||
                    !std::isfinite(friction) || friction < 0.0 ||
                    !std::isfinite(restitution) || restitution < 0.0 || restitution > 1.0 ||
                    !std::isfinite(layer) || layer < 0.0 || layer > 31.0 || std::floor(layer) != layer ||
                    !component["isTrigger"].is_boolean())
                    result.diagnostics.push_back(Error("Runtime.Scene.ColliderInvalid",
                        "Collider values are malformed or out of range.", entity.entityId));
                else
                {
                    collider.shape = component["shape"].get<std::string>();
                    collider.friction = friction;
                    collider.restitution = restitution;
                    collider.layer = static_cast<std::uint32_t>(layer);
                    collider.isTrigger = component["isTrigger"].get<bool>();
                    // A polygon's corners or an edge's line, on the X/Y plane.
                    bool pointsValid = true;
                    if (const auto points = component.find("points"); points != component.end())
                    {
                        pointsValid = points->is_array();
                        for (const auto& point : pointsValid ? *points : Json::array())
                        {
                            if (!point.is_array() || point.size() != 2 || !point[0].is_number() ||
                                !point[1].is_number() || !std::isfinite(point[0].get<double>()) ||
                                !std::isfinite(point[1].get<double>()))
                            {
                                pointsValid = false;
                                break;
                            }
                            collider.points.push_back({point[0].get<double>(), point[1].get<double>()});
                        }
                    }
                    if (const auto oneWay = component.find("oneWay"); oneWay != component.end())
                    {
                        pointsValid = pointsValid && oneWay->is_boolean();
                        collider.oneWay = oneWay->is_boolean() && oneWay->get<bool>();
                    }
                    const auto pointCount = collider.points.size();
                    const bool planar = collider.shape == "Polygon" || collider.shape == "Edge";
                    if (collider.shape != "Box" && collider.shape != "Sphere" &&
                        collider.shape != "Capsule" && !planar)
                        result.diagnostics.push_back(Error("Runtime.Scene.ColliderInvalid",
                            "Collider shape must be Box, Sphere, Capsule, Polygon or Edge.", entity.entityId));
                    else if (!pointsValid ||
                             (collider.shape == "Polygon" && (pointCount < 3 || pointCount > 8)) ||
                             (collider.shape == "Edge" && (pointCount < 2 || pointCount > 256)) ||
                             (!planar && pointCount != 0))
                        result.diagnostics.push_back(Error("Runtime.Scene.ColliderInvalid",
                            "A Polygon collider needs 3 to 8 points and an Edge 2 to 256, each [x, y]; "
                            "other shapes have none.", entity.entityId));
                    else entity.collider = std::move(collider);
                }
            }
            else if ((type == "PointLight" || type == "SpotLight") && sceneSchema >= 2)
            {
                RuntimeLocalLight light;
                light.spot = type == "SpotLight";
                light.intensity = FiniteNumberOr(component, "intensity", -1.0);
                light.range = FiniteNumberOr(component, "range", -1.0);
                light.innerConeDegrees = light.spot ? FiniteNumberOr(component, "innerConeDegrees", -1.0) : 0.0;
                light.outerConeDegrees = light.spot ? FiniteNumberOr(component, "outerConeDegrees", -1.0) : 1.0;
                const bool shape = light.spot
                    ? ExactFields(component, {"color", "innerConeDegrees", "intensity",
                                               "outerConeDegrees", "range", "type"})
                    : ExactFields(component, {"color", "intensity", "range", "type"});
                if (!shape || !NumberArray(component, "color", light.color) ||
                    std::any_of(light.color.begin(), light.color.end(), [](double value) { return value < 0.0; }) ||
                    !std::isfinite(light.intensity) || light.intensity < 0.0 ||
                    !std::isfinite(light.range) || light.range <= 0.0 ||
                    !std::isfinite(light.innerConeDegrees) || !std::isfinite(light.outerConeDegrees) ||
                    light.innerConeDegrees < 0.0 || light.outerConeDegrees <= light.innerConeDegrees ||
                    light.outerConeDegrees >= 180.0)
                    result.diagnostics.push_back(Error("Runtime.Scene.LocalLightInvalid",
                        "Point or spot light values are malformed or out of range.", entity.entityId));
                else if (entity.localLight)
                    result.diagnostics.push_back(Error("Runtime.Scene.ComponentDuplicate",
                        "An entity holds one point or spot light.", entity.entityId + "#" + type));
                else entity.localLight = std::move(light);
            }
            else if (type == "Camera")
            {
                // Perspective cameras have a field of view; orthographic
                // ones (2D games) a size, half the height they show.
                const bool orthographic = component.value("projection", std::string{}) == "Orthographic";
                const auto spread = component.value(
                    orthographic ? "orthographicSize" : "verticalFovDegrees", -1.0);
                const auto nearClip = component.value("nearClip", -1.0);
                const auto farClip = component.value("farClip", -1.0);
                const bool spreadValid = std::isfinite(spread) && (orthographic ? spread > 0.0 :
                    component.value("projection", std::string{}) == "Perspective" &&
                    spread > 0.0 && spread < 180.0);
                if (!ExactFields(component, {"farClip", "nearClip", "primary", "projection", "type",
                                              orthographic ? "orthographicSize" : "verticalFovDegrees"}) ||
                    !spreadValid ||
                    !component.contains("primary") || !component["primary"].is_boolean() ||
                    !std::isfinite(nearClip) || !std::isfinite(farClip) ||
                    nearClip <= 0.0 || farClip <= nearClip)
                    result.diagnostics.push_back(Error("Runtime.Scene.CameraInvalid",
                        "Runtime camera values are malformed or non-finite.", entity.entityId));
                else
                {
                    entity.primaryCamera = component["primary"].get<bool>();
                    if (orthographic) entity.orthographicSize = spread;
                    else entity.verticalFovDegrees = spread;
                    entity.nearClip = nearClip;
                    entity.farClip = farClip;
                }
            }
            else if (type == "DirectionalLight")
            {
                std::array<double, 3> color{};
                const auto intensity = component.value("intensity", -1.0);
                if (!ExactFields(component, {"castsShadows", "color", "intensity", "type"}) ||
                    !NumberArray(component, "color", color) ||
                    std::any_of(color.begin(), color.end(), [](double value) { return value < 0.0; }) ||
                    !std::isfinite(intensity) || intensity < 0.0 ||
                    !component.contains("castsShadows") || !component["castsShadows"].is_boolean())
                    result.diagnostics.push_back(Error("Runtime.Scene.DirectionalLightInvalid",
                        "Runtime directional-light values are malformed or non-finite.", entity.entityId));
                else
                {
                    entity.directionalLight = true;
                    entity.lightColor = color;
                    entity.lightIntensity = intensity;
                    entity.castsShadows = component["castsShadows"].get<bool>();
                }
            }
            else result.diagnostics.push_back(Error("Runtime.Scene.ComponentUnknown", "Unsupported runtime scene component.", type));
        }
        // Sprites cook to both a Sprite and its MeshRenderer, regardless of component order.
        if (entity.foldlight && (!entity.meshRenderer || scene.twoDimensional == entity.sprite.has_value()))
            result.diagnostics.push_back(Error("Runtime.Scene.FoldlightTarget",
                "Foldlight needs a model in 2D or a sprite in 3D.", entity.entityId));
        if (!componentTypes.contains("Transform")) result.diagnostics.push_back(Error(
            "Runtime.Scene.TransformMissing", "Every runtime entity requires Transform.", entity.entityId));
        scene.entities.push_back(std::move(entity));
    }
    for (const auto& [child, parent] : parents)
        if (!entityIds.contains(parent)) result.diagnostics.push_back(Error(
            "Runtime.Scene.ParentMissing", "Runtime parent entity does not exist.", child));
    for (const auto& entity : scene.entities)
        for (const auto& binding : entity.eventBindings)
        {
            if (!entityIds.contains(binding.sourceEntityId))
                result.diagnostics.push_back(Error("Runtime.Scene.EventSourceMissing",
                    "Script event source entity does not exist.", binding.sourceEntityId));
            if (!entityIds.contains(binding.targetEntityId))
                result.diagnostics.push_back(Error("Runtime.Scene.EventTargetMissing",
                    "Script event target entity does not exist.", binding.targetEntityId));
        }
    for (const auto& entity : scene.entities)
        for (const auto& joint : entity.joints2D)
            if (!joint.connectedEntityId.empty() && !entityIds.contains(joint.connectedEntityId))
                result.diagnostics.push_back(Error("Runtime.Scene.Joint2DTargetMissing",
                    "A Joint2D's connected object does not exist.", entity.entityId));
    for (const auto& id : entityIds)
    {
        std::set<std::string> visited;
        auto cursor = id;
        while (parents.contains(cursor))
        {
            cursor = parents.at(cursor);
            if (!visited.insert(cursor).second)
            { result.diagnostics.push_back(Error("Runtime.Scene.ParentCycle", "Runtime entity hierarchy contains a cycle.", id)); break; }
        }
    }
    if (result.diagnostics.empty()) result.value = std::move(scene);
    return result;
}

} // namespace SagaRuntime::Play
