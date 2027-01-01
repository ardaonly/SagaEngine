// SPDX-License-Identifier: MPL-2.0

#include "SagaEditor/SceneEditing/SceneDocument.h"
#include "SagaEditor/SceneEditing/SceneObjectKinds.h"
#include "SagaEditor/SceneEditing/SceneObjectPresets.h"
#include "SagaEditor/SceneEditing/CoopLinks.h"
#include "SagaEditor/SceneEditing/Tilemap.h"

#include "SagaEngine/Math/MathConstants.h"
#include "SagaEngine/Math/Quat.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <limits>
#include <set>
#include <map>
#include <string_view>
#include <unordered_map>

namespace SagaEditor
{
namespace
{
using Json = nlohmann::json;

bool FiniteArray(const Json& value, std::size_t size)
{
    if (!value.is_array() || value.size() != size) return false;
    for (const auto& item : value)
        if (!item.is_number() || !std::isfinite(item.get<double>())) return false;
    return true;
}

bool FiniteArrayAt(const Json& object, std::string_view key, std::size_t size)
{
    const auto it = object.find(key);
    return it != object.end() && FiniteArray(*it, size);
}

bool PositiveFiniteArray(const Json& value, std::size_t size)
{
    if (!FiniteArray(value, size)) return false;
    for (const auto& item : value)
        if (item.get<double>() <= 0) return false;
    return true;
}

bool ContainsOnly(const Json& value, std::initializer_list<std::string_view> allowed)
{
    for (const auto& [key, ignored] : value.items())
    {
        (void)ignored;
        bool found = false;
        for (const auto candidate : allowed)
            if (key == candidate) { found = true; break; }
        if (!found) return false;
    }
    return true;
}

bool NonEmptyString(const Json& value, std::string_view key)
{
    const auto iterator = value.find(key);
    return iterator != value.end() && iterator->is_string() &&
        !iterator->get_ref<const std::string&>().empty();
}

bool StringArray(const Json& value)
{
    if (!value.is_array()) return false;
    for (const auto& item : value)
        if (!item.is_string() || item.get_ref<const std::string&>().empty()) return false;
    return true;
}

/// The number under `key`, or NaN, which no range check accepts.
double NumberAt(const Json& value, std::string_view key)
{
    const auto iterator = value.find(key);
    return iterator != value.end() && iterator->is_number()
        ? iterator->get<double>() : std::numeric_limits<double>::quiet_NaN();
}

bool BooleanAt(const Json& value, std::string_view key)
{
    const auto iterator = value.find(key);
    return iterator != value.end() && iterator->is_boolean();
}

bool OneOf(const Json& value, std::string_view key, std::initializer_list<std::string_view> allowed)
{
    return NonEmptyString(value, key) &&
        std::ranges::find(allowed, value.at(key).get_ref<const std::string&>()) != allowed.end();
}

/// "DoorRoot: " for an object that has a readable name, so a broken scene
/// file says which object to look at.
std::string ObjectLabel(const Json& entity)
{
    if (entity.is_object() && NonEmptyString(entity, "name"))
        return "\"" + entity["name"].get<std::string>() + "\": ";
    return "An object: ";
}

// The scene file is written by the editor, so these only show when it was
// edited by hand or saved halfway. They say what is wrong in the words the
// Inspector uses; the code keeps the exact rule.
std::vector<DocumentDiagnostic> ValidateScene(const Json& root)
{
    std::vector<DocumentDiagnostic> diagnostics;
    const auto schemaVersion = root.is_object()
        ? root.value("schemaVersion", -1)
        : -1;
    if (!root.is_object() || !ContainsOnly(root, {"schemaVersion", "sceneId", "dimension", "entities"}) ||
        (schemaVersion != 1 && schemaVersion != 2 && schemaVersion != 3) ||
        !root.contains("sceneId") || !root["sceneId"].is_string() ||
        root["sceneId"].get<std::string>().empty() ||
        !root.contains("entities") || !root["entities"].is_array())
        return {{"Scene.SchemaInvalid", "The scene file is not in a format this version of Saga can open."}};
    if (root.contains("dimension") &&
        (!root["dimension"].is_string() ||
         (root["dimension"] != "2D" && root["dimension"] != "3D")))
        return {{"Scene.DimensionInvalid", "The scene says it is neither 2D nor 3D."}};
    // From schema 3 every object says what it is and where it lives.
    const bool kinds = schemaVersion >= 3;
    if (kinds && !root.contains("dimension"))
        return {{"Scene.DimensionInvalid", "The scene does not say whether it is 2D or 3D."}};
    std::unordered_map<std::string, std::string> places;

    std::set<std::string> ids;
    std::set<std::string> attachmentIds;
    std::unordered_map<std::string, std::string> parents;
    std::vector<std::pair<std::string, std::string>> eventReferences;
    std::vector<std::string> jointReferences;
    const bool twoD = root.value("dimension", std::string{}) == "2D";
    for (const auto& entity : root["entities"])
    {
        if (!entity.is_object() ||
            !(kinds ? ContainsOnly(entity, {"entityId", "name", "kind", "place", "parentEntityId", "components"})
                    : ContainsOnly(entity, {"entityId", "name", "parentEntityId", "components"})) ||
            !NonEmptyString(entity, "entityId") || !NonEmptyString(entity, "name") ||
            !entity.contains("components") || !entity["components"].is_array())
            return {{"Scene.EntityInvalid", "An object in the scene file is missing its id, name or components."}};
        const auto id = entity["entityId"].get<std::string>();
        if (id.empty() || !ids.insert(id).second)
            return {{"Scene.EntityIdDuplicate", ObjectLabel(entity) + "another object in the scene has the same id."}};
        if (kinds)
        {
            if (!NonEmptyString(entity, "kind") || !IsSceneObjectKind(entity["kind"].get<std::string>()))
                return {{"Scene.KindInvalid", ObjectLabel(entity) + "it does not say what kind of object it is."}};
            if (!NonEmptyString(entity, "place") || !IsScenePlace(entity["place"].get<std::string>()))
                return {{"Scene.PlaceInvalid", ObjectLabel(entity) + "it does not say where it lives."}};
            places[id] = entity["place"].get<std::string>();
            const auto has = [&entity](std::string_view type)
            {
                for (const auto& component : entity["components"])
                    if (component.is_object() && component.value("type", std::string{}) == type) return true;
                return false;
            };
            const auto kind = entity["kind"].get<std::string>();
            if (const auto missing = MissingForKind(kind, has))
                return {{"Scene.KindIncomplete", ObjectLabel(entity) + "a " +
                    std::string(SceneObjectKindLabel(kind)) + " needs " + *missing + "."}};
        }
        if (entity.contains("parentEntityId"))
        {
            if (!entity["parentEntityId"].is_string())
                return {{"Scene.ParentInvalid", ObjectLabel(entity) + "its parent is written wrongly."}};
            parents[id] = entity["parentEntityId"].get<std::string>();
        }
        std::set<std::string> componentTypes;
        std::set<std::string> behaviorModules;
        std::size_t joints = 0;
        for (const auto& component : entity["components"])
        {
            if (!component.is_object() || !component.contains("type") || !component["type"].is_string())
                return {{"Scene.ComponentInvalid", ObjectLabel(entity) + "a component has no type."}};
            const auto type = component["type"].get<std::string>();
            // An object may run several behaviors; each is its own component.
            if (type != "BehaviorAttachment" && type != "Joint2D" && !componentTypes.insert(type).second)
                return {{"Scene.ComponentDuplicate", ObjectLabel(entity) + "has " + ComponentDisplayName(type) + " twice."}};
            if (type == "Transform")
            {
                if (!ContainsOnly(component, {"type", "position", "rotation", "scale"}) ||
                    !FiniteArrayAt(component, "position", 3) ||
                    !FiniteArrayAt(component, "rotation", 4) ||
                    !FiniteArrayAt(component, "scale", 3))
                    return {{"Scene.TransformInvalid", ObjectLabel(entity) + "Transform position, rotation or scale has a value that is not a number."}};
            }
            else if (type == "Camera")
            {
                // A perspective camera has a field of view; an orthographic
                // (2D) camera has a size, half the height it shows.
                const bool orthographic = component.value("projection", std::string{}) == "Orthographic";
                const std::string spread = orthographic ? "orthographicSize" : "verticalFovDegrees";
                const std::string message = orthographic
                    ? "Camera settings are out of range. Size must be above 0, and far must be beyond near."
                    : "Camera settings are out of range. Field of view must be between 0 and 180, and far must be beyond near.";
                if (!ContainsOnly(component, {"type", "projection", "primary", spread, "nearClip", "farClip"}) ||
                    (!orthographic && component.value("projection", std::string{}) != "Perspective") ||
                    !component.contains("primary") || !component["primary"].is_boolean() ||
                    !component.contains(spread) || !component[spread].is_number() ||
                    !component.contains("nearClip") || !component["nearClip"].is_number() ||
                    !component.contains("farClip") || !component["farClip"].is_number())
                    return {{"Scene.CameraInvalid", ObjectLabel(entity) + message}};
                const auto value = component[spread].get<double>();
                const auto nearClip = component["nearClip"].get<double>();
                const auto farClip = component["farClip"].get<double>();
                if (!std::isfinite(value) || !std::isfinite(nearClip) || !std::isfinite(farClip) ||
                    value <= 0 || (!orthographic && value >= 180) || nearClip <= 0 || farClip <= nearClip)
                    return {{"Scene.CameraInvalid", ObjectLabel(entity) + message}};
            }
            else if (type == "DirectionalLight")
            {
                if (!ContainsOnly(component, {"type", "color", "intensity", "castsShadows"}) ||
                    !FiniteArrayAt(component, "color", 3) ||
                    !component.contains("intensity") || !component["intensity"].is_number() ||
                    !std::isfinite(component["intensity"].get<double>()) ||
                    component["intensity"].get<double>() < 0 ||
                    !component.contains("castsShadows") || !component["castsShadows"].is_boolean())
                    return {{"Scene.DirectionalLightInvalid", ObjectLabel(entity) + "Light color, brightness or shadow setting is missing or out of range."}};
                for (const auto& channel : component["color"])
                    if (channel.get<double>() < 0)
                        return {{"Scene.DirectionalLightInvalid", ObjectLabel(entity) + "Light color cannot be below zero."}};
            }
            else if (type == "MeshRenderer")
            {
                if (!ContainsOnly(component, {"type", "meshAssetId", "materialAssetId"}) ||
                    !NonEmptyString(component, "meshAssetId") ||
                    !NonEmptyString(component, "materialAssetId"))
                    return {{"Scene.MeshRendererInvalid", ObjectLabel(entity) + "Shape needs a shape and a material."}};
            }
            else if (type == "ScriptBehavior")
            {
                if (!ContainsOnly(component, {"type", "behaviorTypeId", "authoringSource", "instanceConfiguration", "requiredCapabilities"}) ||
                    !NonEmptyString(component, "behaviorTypeId") ||
                    !NonEmptyString(component, "authoringSource") ||
                    !component.contains("instanceConfiguration") || !component["instanceConfiguration"].is_object() ||
                    !component.contains("requiredCapabilities") || !StringArray(component["requiredCapabilities"]))
                    return {{"Scene.ScriptBehaviorInvalid", ObjectLabel(entity) + "Behavior is missing its script or settings."}};
            }
            else if (type == "BehaviorAttachment")
            {
                if (!ContainsOnly(component, {"type", "attachmentId", "behaviorModuleId",
                        "instanceConfiguration", "requiredCapabilities", "enabled"}) ||
                    !NonEmptyString(component, "attachmentId") ||
                    !NonEmptyString(component, "behaviorModuleId") ||
                    component["behaviorModuleId"].get<std::string>().find("behavior://") != 0 ||
                    !component.contains("instanceConfiguration") ||
                    !component["instanceConfiguration"].is_object() ||
                    !component.contains("requiredCapabilities") ||
                    !StringArray(component["requiredCapabilities"]) ||
                    !component.contains("enabled") || !component["enabled"].is_boolean())
                    return {{"Scene.BehaviorAttachmentInvalid",
                        ObjectLabel(entity) + "Behavior is missing its script, name or settings."}};
                if (!attachmentIds.insert(component["attachmentId"].get<std::string>()).second)
                    return {{"Scene.BehaviorAttachmentDuplicate",
                        ObjectLabel(entity) + "another Behavior in the scene has the same behavior name."}};
                if (!behaviorModules.insert(component["behaviorModuleId"].get<std::string>()).second)
                    return {{"Scene.BehaviorAttachmentSameScript",
                        ObjectLabel(entity) + "runs the same script twice."}};
            }
            else if (type == "ScriptActionBinding")
            {
                const bool legacy = component.contains("behaviorTypeId");
                if ((legacy && !ContainsOnly(component,
                         {"type", "inputActionId", "behaviorTypeId", "namedActionId"})) ||
                    (!legacy && !ContainsOnly(component, {"type", "inputActionId",
                         "behaviorModuleId", "targetAttachmentId", "namedActionId"})) ||
                    !NonEmptyString(component, "inputActionId") ||
                    !(legacy ? NonEmptyString(component, "behaviorTypeId") :
                        NonEmptyString(component, "behaviorModuleId") &&
                        NonEmptyString(component, "targetAttachmentId")) ||
                    !NonEmptyString(component, "namedActionId"))
                    return {{"Scene.ScriptActionBindingInvalid", ObjectLabel(entity) + "Input action needs an input, a behavior and an action to run."}};
            }
            else if (type == "TriggerParticipant" && schemaVersion >= 2)
            {
                if (!ContainsOnly(component, {"type", "bounds", "category"}) ||
                    !PositiveFiniteArray(component.value("bounds", Json{}), 3) ||
                    !NonEmptyString(component, "category"))
                    return {{"Scene.TriggerParticipantInvalid",
                        ObjectLabel(entity) + "Trigger body needs a size above zero and a category."}};
            }
            else if (type == "TriggerVolume" && schemaVersion >= 2)
            {
                if (!ContainsOnly(component,
                        {"type", "bounds", "enabled", "acceptedCategory"}) ||
                    !PositiveFiniteArray(component.value("bounds", Json{}), 3) ||
                    !component.contains("enabled") ||
                    !component["enabled"].is_boolean() ||
                    !NonEmptyString(component, "acceptedCategory"))
                    return {{"Scene.TriggerVolumeInvalid",
                        ObjectLabel(entity) + "Trigger zone needs a size above zero, on or off, and what it lets in."}};
            }
            // The physics and local light rules match what the packager and the
            // runtime accept, so a scene that plays also opens here.
            else if (type == "RigidBody" && schemaVersion >= 2)
            {
                if (!ContainsOnly(component, {"type", "bodyType", "mass", "linearDamping",
                        "angularDamping", "gravityScale", "fixedRotation"}) ||
                    !OneOf(component, "bodyType", {"Dynamic", "Kinematic", "Static"}) ||
                    !(NumberAt(component, "mass") > 0) ||
                    !(NumberAt(component, "linearDamping") >= 0) ||
                    !(NumberAt(component, "angularDamping") >= 0) ||
                    !std::isfinite(NumberAt(component, "gravityScale")) ||
                    !BooleanAt(component, "fixedRotation"))
                    return {{"Scene.RigidBodyInvalid",
                        ObjectLabel(entity) + "Physics body needs a body type, a mass above zero and damping that is not below zero."}};
            }
            else if (type == "Collider" && schemaVersion >= 2)
            {
                const auto restitution = NumberAt(component, "restitution");
                const auto layer = NumberAt(component, "layer");
                // Polygons and edges carry their points on the X/Y plane.
                const auto points = component.value("points", Json::array());
                const bool planar = OneOf(component, "shape", {"Polygon", "Edge"});
                const bool pointsValid = points.is_array() &&
                    std::ranges::all_of(points, [](const Json& point) { return FiniteArray(point, 2); }) &&
                    (planar ? points.size() >= (component.value("shape", std::string{}) == "Polygon" ? 3u : 2u) &&
                              points.size() <= (component.value("shape", std::string{}) == "Polygon" ? 8u : 256u)
                            : points.empty());
                if (!ContainsOnly(component, {"type", "shape", "size", "center", "friction",
                        "restitution", "isTrigger", "layer", "points", "oneWay"}) ||
                    !OneOf(component, "shape", {"Box", "Sphere", "Capsule", "Polygon", "Edge"}) ||
                    !pointsValid ||
                    (component.contains("oneWay") && !BooleanAt(component, "oneWay")) ||
                    !PositiveFiniteArray(component.value("size", Json{}), 3) ||
                    !FiniteArrayAt(component, "center", 3) ||
                    !(NumberAt(component, "friction") >= 0) ||
                    !(restitution >= 0 && restitution <= 1) ||
                    !(layer >= 0 && layer <= 31) || std::floor(layer) != layer ||
                    !BooleanAt(component, "isTrigger"))
                    return {{"Scene.ColliderInvalid",
                        ObjectLabel(entity) + "Collider needs a box, sphere, capsule, polygon or edge shape, a size above zero, bounce between 0 and 1 and a layer from 0 to 31. A polygon has 3 to 8 points and an edge 2 to 256."}};
            }
            // A picture drawn flat, see-through, in one of three layers.
            else if (type == "Sprite" && schemaVersion >= 2)
            {
                const auto order = NumberAt(component, "order");
                const auto layer = component.contains("layer") && component["layer"].is_string()
                    ? component["layer"].get<std::string>() : std::string{};
                bool colorValid = FiniteArrayAt(component, "color", 4);
                if (colorValid)
                    for (const auto& channel : component["color"])
                        colorValid = colorValid && channel.get<double>() >= 0 && channel.get<double>() <= 1;
                if (!ContainsOnly(component, {"type", "spriteAssetId", "color", "flipX", "flipY", "layer", "order", "sortByY"}) ||
                    (component.contains("sortByY") && !BooleanAt(component, "sortByY")) ||
                    !NonEmptyString(component, "spriteAssetId") || !colorValid ||
                    !BooleanAt(component, "flipX") || !BooleanAt(component, "flipY") ||
                    (layer != "Background" && layer != "Middle" && layer != "Foreground") ||
                    !std::isfinite(order) || std::floor(order) != order || std::fabs(order) > 1.0e6)
                    return {{"Scene.SpriteInvalid", ObjectLabel(entity) +
                        "Sprite needs a picture, a color from 0 to 1, a layer (Background, Middle or Foreground) and a whole order."}};
                if (std::any_of(entity["components"].begin(), entity["components"].end(),
                        [](const Json& other) { return other.is_object() && other.value("type", std::string{}) == "MeshRenderer"; }))
                    return {{"Scene.SpriteInvalid", ObjectLabel(entity) + "An object shows a Sprite or a Shape, not both."}};
            }
            // A 2D camera that follows, eases, keeps to bounds and to whole pixels.
            else if (type == "Camera2D" && schemaVersion >= 2)
            {
                const auto smoothing = NumberAt(component, "smoothing");
                const auto pixels = NumberAt(component, "pixelsPerUnit");
                bool valid = ContainsOnly(component, {"type", "followEntityId", "smoothing", "offset", "deadZone",
                                                      "pixelsPerUnit", "bounds"}) &&
                    component.contains("followEntityId") && component["followEntityId"].is_string() &&
                    smoothing >= 0 && smoothing <= 10 && pixels >= 0 && pixels <= 10000 &&
                    FiniteArrayAt(component, "offset", 2) && FiniteArrayAt(component, "deadZone", 2) &&
                    component["deadZone"][0].get<double>() >= 0 && component["deadZone"][1].get<double>() >= 0;
                if (valid && component.contains("bounds"))
                {
                    const auto& bounds = component["bounds"];
                    valid = bounds.is_object() && ContainsOnly(bounds, {"min", "max"}) &&
                        FiniteArrayAt(bounds, "min", 2) && FiniteArrayAt(bounds, "max", 2) &&
                        bounds["min"][0].get<double>() < bounds["max"][0].get<double>() &&
                        bounds["min"][1].get<double>() < bounds["max"][1].get<double>();
                }
                if (!valid)
                    return {{"Scene.Camera2DInvalid", ObjectLabel(entity) +
                        "2D camera needs who it follows, smoothing from 0 to 10, an offset, a dead zone of at least 0, "
                        "pixels per meter of at least 0 and, with bounds, a lowest corner below the highest."}};
            }
            else if (type == "Foldlight" && kinds)
            {
                if (!SagaRuntime::Play::ParseFoldlight(component.dump(), twoD))
                    return {{"Scene.FoldlightInvalid", ObjectLabel(entity) +
                        (twoD ? "Foldlight needs a finite depth." : "Foldlight needs an Upright switch.")}};
            }
            else if (type == "Parallax" && schemaVersion >= 2)
            {
                if (!ContainsOnly(component, {"type", "factor"}) || !FiniteArrayAt(component, "factor", 2) ||
                    !std::all_of(component["factor"].begin(), component["factor"].end(), [](const Json& value)
                        { return value.get<double>() >= 0 && value.get<double>() <= 2; }))
                    return {{"Scene.ParallaxInvalid", ObjectLabel(entity) + "Parallax needs how much it moves across and up, each from 0 to 2."}};
            }
            // How the screen fades out of the scene and into the next.
            else if (type == "SceneFade" && schemaVersion >= 2)
            {
                const auto fadeOut = NumberAt(component, "fadeOut");
                const auto fadeIn = NumberAt(component, "fadeIn");
                if (!ContainsOnly(component, {"type", "fadeOut", "fadeIn", "color"}) ||
                    !(fadeOut >= 0 && fadeOut <= 5) || !(fadeIn >= 0 && fadeIn <= 5) ||
                    !FiniteArrayAt(component, "color", 3) ||
                    !std::all_of(component["color"].begin(), component["color"].end(), [](const Json& value)
                        { return value.get<double>() >= 0 && value.get<double>() <= 1; }))
                    return {{"Scene.SceneFadeInvalid", ObjectLabel(entity) +
                        "Scene fade needs a fade out and a fade in from 0 to 5 seconds and a color with each part from 0 to 1."}};
            }
            // A hinge, rope, spring, slider, wheel or weld to another object or the world.
            else if (type == "Joint2D" && schemaVersion >= 2)
            {
                const auto pair = [&component](std::string_view key, double& first, double& second)
                {
                    if (!FiniteArrayAt(component, key, 2)) return false;
                    first = component[std::string(key)][0].get<double>();
                    second = component[std::string(key)][1].get<double>();
                    return true;
                };
                const auto joint = component.value("joint", std::string{});
                const bool distance = joint == "Distance";
                const bool sliding = joint == "Slider" || joint == "Wheel";
                double x = 0, y = 0;
                bool valid = twoD && ++joints <= 8 &&
                    ContainsOnly(component, {"type", "joint", "connectedEntityId", "anchor", "connectedAnchor",
                                             "axis", "collideConnected", "limit", "motor", "spring", "breakForce"}) &&
                    (joint == "Hinge" || distance || sliding || joint == "Weld") &&
                    component.contains("connectedEntityId") && component["connectedEntityId"].is_string() &&
                    component["connectedEntityId"].get<std::string>() != id &&
                    pair("anchor", x, y) && std::fabs(x) <= 10000 && std::fabs(y) <= 10000;
                if (valid && component.contains("connectedAnchor"))
                    valid = distance && pair("connectedAnchor", x, y) && std::fabs(x) <= 10000 && std::fabs(y) <= 10000;
                if (valid && component.contains("axis"))
                    valid = sliding && pair("axis", x, y) && std::fabs(x) <= 10000 && std::fabs(y) <= 10000 &&
                        std::hypot(x, y) >= 1e-6;
                if (valid && component.contains("collideConnected")) valid = BooleanAt(component, "collideConnected");
                if (valid && component.contains("limit"))
                {
                    const double most = joint == "Hinge" ? 3.1 : 10000;
                    valid = joint != "Weld" && pair("limit", x, y) && x <= y && x >= -most && y <= most &&
                        (!distance || x >= 0);
                }
                if (valid && component.contains("motor"))
                    valid = joint != "Weld" && pair("motor", x, y) && std::fabs(x) <= 1000 && y >= 0 && y <= 1e7;
                if (valid && component.contains("spring"))
                    valid = pair("spring", x, y) && x >= 0 && x <= 60 && y >= 0 && y <= 10;
                if (valid && component.contains("breakForce"))
                {
                    const auto newtons = NumberAt(component, "breakForce");
                    valid = newtons >= 0 && newtons <= 1e9;
                }
                if (!valid)
                    return {{"Scene.Joint2DInvalid", ObjectLabel(entity) +
                        "2D joint works in a 2D scene, at most 8 to an object: a Hinge, Distance, Slider, Wheel or "
                        "Weld to another object or the world, with an anchor and its limit, motor, spring and "
                        "break force in range."}};
                if (const auto& connected = component["connectedEntityId"].get_ref<const std::string&>(); !connected.empty())
                    jointReferences.push_back(connected);
            }
            // Which way things fall in a 2D scene; nothing falls seen from above.
            else if (type == "Gravity2D" && schemaVersion >= 2)
            {
                if (!ContainsOnly(component, {"type", "gravity"}) || !FiniteArrayAt(component, "gravity", 2) ||
                    !std::all_of(component["gravity"].begin(), component["gravity"].end(), [](const Json& value)
                        { return std::fabs(value.get<double>()) <= 1000; }))
                    return {{"Scene.Gravity2DInvalid", ObjectLabel(entity) +
                        "2D gravity needs how hard things fall across and up, each from -1000 to 1000."}};
            }
            // A flipbook of the sprite's pictures.
            else if (type == "SpriteAnimation" && schemaVersion >= 2)
            {
                const auto invalid = [&]
                {
                    return std::vector<DocumentDiagnostic>{{"Scene.SpriteAnimationInvalid", ObjectLabel(entity) +
                        "Animation needs 1 to 64 clips, each with its own name, 1 to 256 pictures, 0 to 120 frames a "
                        "second, loop and at most 16 events on its frames, plays one of them, and is seen from the "
                        "Side or TopDown."}};
                };
                const auto view = component.contains("view") && component["view"].is_string()
                    ? component["view"].get<std::string>() : component.contains("view") ? std::string{} : "Side";
                if (!ContainsOnly(component, {"type", "clips", "playing", "followMotion", "faceMovement", "view"}) ||
                    (view != "Side" && view != "TopDown") ||
                    !component.contains("clips") || !component["clips"].is_array() ||
                    component["clips"].empty() || component["clips"].size() > 64 ||
                    !NonEmptyString(component, "playing") ||
                    !BooleanAt(component, "followMotion") || !BooleanAt(component, "faceMovement"))
                    return invalid();
                std::set<std::string> names;
                for (const auto& clip : component["clips"])
                {
                    const auto fps = NumberAt(clip, "framesPerSecond");
                    if (!clip.is_object() || !ContainsOnly(clip, {"name", "frames", "framesPerSecond", "loop", "events"}) ||
                        !NonEmptyString(clip, "name") || !names.insert(clip["name"].get<std::string>()).second ||
                        !(fps > 0 && fps <= 120) || !BooleanAt(clip, "loop") ||
                        !clip.contains("frames") || !clip["frames"].is_array() ||
                        clip["frames"].empty() || clip["frames"].size() > 256 ||
                        !std::all_of(clip["frames"].begin(), clip["frames"].end(), [](const Json& frame)
                            { return frame.is_string() && !frame.get_ref<const std::string&>().empty(); }))
                        return invalid();
                    // A named moment on a frame, from 1, that scripts wait for.
                    if (clip.contains("events") &&
                        (!clip["events"].is_array() || clip["events"].size() > 16 ||
                         !std::all_of(clip["events"].begin(), clip["events"].end(), [&](const Json& event)
                         {
                             const auto at = NumberAt(event, "frame");
                             return event.is_object() && ContainsOnly(event, {"frame", "name"}) &&
                                 NonEmptyString(event, "name") && std::floor(at) == at && at >= 1 &&
                                 at <= static_cast<double>(clip["frames"].size());
                         })))
                        return invalid();
                }
                if (!names.contains(component["playing"].get<std::string>())) return invalid();
                if (!std::any_of(entity["components"].begin(), entity["components"].end(),
                        [](const Json& other) { return other.is_object() && other.value("type", std::string{}) == "Sprite"; }))
                    return {{"Scene.SpriteAnimationInvalid", ObjectLabel(entity) + "An animation plays on a Sprite; add a Sprite first."}};
            }
            // A grid of tiles; the packager turns its cells into objects.
            else if (type == "Tilemap" && schemaVersion >= 2)
            {
                if (const auto problem = TilemapProblem(component.dump()); !problem.empty())
                    return {{"Scene.TilemapInvalid", ObjectLabel(entity) + problem}};
            }
            else if ((type == "PointLight" || type == "SpotLight") && schemaVersion >= 2)
            {
                const bool spot = type == "SpotLight";
                const auto inner = spot ? NumberAt(component, "innerConeDegrees") : 0.0;
                const auto outer = spot ? NumberAt(component, "outerConeDegrees") : 1.0;
                const auto color = component.value("color", Json{});
                if (!(spot ? ContainsOnly(component, {"type", "color", "intensity", "range",
                                 "innerConeDegrees", "outerConeDegrees"})
                           : ContainsOnly(component, {"type", "color", "intensity", "range"})) ||
                    !FiniteArray(color, 3) ||
                    std::ranges::any_of(color, [](const Json& channel) { return channel.get<double>() < 0; }) ||
                    !(NumberAt(component, "intensity") >= 0) || !(NumberAt(component, "range") > 0) ||
                    !(inner >= 0 && outer > inner && outer < 180))
                    return {{"Scene.LocalLightInvalid",
                        ObjectLabel(entity) + "Light color, brightness, range or cone is missing or out of range."}};
                if (componentTypes.contains(spot ? "PointLight" : "SpotLight"))
                    return {{"Scene.LocalLightDuplicate",
                        ObjectLabel(entity) + "an object holds one point or spot light."}};
            }
            else if (type == "ScriptEventBinding" && schemaVersion >= 2)
            {
                const bool legacy = component.contains("behaviorTypeId");
                if ((legacy && !ContainsOnly(component, {"type", "eventType",
                         "sourceEntityId", "targetEntityId", "behaviorTypeId", "namedActionId"})) ||
                    (!legacy && !ContainsOnly(component, {"type", "eventType",
                         "sourceEntityId", "targetEntityId", "behaviorModuleId",
                         "targetAttachmentId", "namedActionId"})) ||
                    !NonEmptyString(component, "eventType") ||
                    !NonEmptyString(component, "sourceEntityId") ||
                    !NonEmptyString(component, "targetEntityId") ||
                    !(legacy ? NonEmptyString(component, "behaviorTypeId") :
                        NonEmptyString(component, "behaviorModuleId") &&
                        NonEmptyString(component, "targetAttachmentId")) ||
                    !NonEmptyString(component, "namedActionId"))
                    return {{"Scene.ScriptEventBindingInvalid",
                        ObjectLabel(entity) + "Trigger action needs a zone, an object, a behavior and an action to run."}};
                const auto eventType = component["eventType"].get<std::string>();
                if (eventType != "TriggerEnter" &&
                    eventType != "TriggerExit" && eventType != "FocusLost")
                    return {{"Scene.ScriptEventBindingInvalid",
                        ObjectLabel(entity) + "Trigger action can only run on enter, exit or focus lost."}};
                const auto source = component["sourceEntityId"].get<std::string>();
                if (source != id)
                    return {{"Scene.ScriptEventBindingInvalid",
                        ObjectLabel(entity) + "Trigger action must belong to the trigger zone it listens to."}};
                eventReferences.emplace_back(source,
                    component["targetEntityId"].get<std::string>());
            }
            else
                return {{"Scene.ComponentUnknown", ObjectLabel(entity) + "Saga does not know the component \"" + type +
                    "\". It may come from a package that is not turned on."}};
        }
        if (componentTypes.contains("Foldlight") && !componentTypes.contains(twoD ? "MeshRenderer" : "Sprite"))
            return {{"Scene.FoldlightTarget", ObjectLabel(entity) +
                (twoD ? "Foldlight needs a Shape in 2D." : "Foldlight needs a Sprite in 3D.")}};
    }
    for (const auto& [id, parent] : parents)
        if (!ids.contains(parent))
            return {{"Scene.ParentMissing", "An object's parent is not in the scene."}};
    for (const auto& [id, parent] : parents)
        if (kinds && places.at(id) != places.at(parent))
            return {{"Scene.PlaceMismatch", "An object lives somewhere else than its parent."}};
    for (const auto& [source, target] : eventReferences)
        if (!ids.contains(source) || !ids.contains(target))
            return {{"Scene.ScriptEventBindingReferenceMissing",
                "A Trigger action points to an object that is not in the scene."}};
    for (const auto& connected : jointReferences)
        if (!ids.contains(connected))
            return {{"Scene.Joint2DReferenceMissing", "A 2D joint holds on to an object that is not in the scene."}};
    for (const auto& [id, parent] : parents)
    {
        std::set<std::string> visited{id};
        auto current = parent;
        while (parents.contains(current))
        {
            if (!visited.insert(current).second)
                return {{"Scene.ParentCycle", "Some objects are parented to each other in a loop."}};
            current = parents.at(current);
        }
    }
    return diagnostics;
}

template <std::size_t N>
std::array<double, N> ReadArray(const Json& value)
{
    std::array<double, N> result{};
    for (std::size_t i = 0; i < N; ++i) result[i] = value[i].get<double>();
    return result;
}

Json* FindEntityJson(Json& root, std::string_view id)
{
    for (auto& entity : root["entities"])
        if (entity.value("entityId", std::string{}) == id) return &entity;
    return nullptr;
}

/// "Red Door" -> "red-door"; empty or symbol-only names become "entity".
std::string SlugFromName(std::string_view name)
{
    std::string slug;
    for (const unsigned char c : name)
    {
        if (std::isalnum(c)) slug.push_back(static_cast<char>(std::tolower(c)));
        else if (!slug.empty() && slug.back() != '-') slug.push_back('-');
    }
    while (!slug.empty() && slug.back() == '-') slug.pop_back();
    return slug.empty() ? std::string{"entity"} : slug;
}

std::string UniqueValue(const std::string& base, const std::set<std::string>& taken)
{
    if (!taken.contains(base)) return base;
    for (int index = 2;; ++index)
    {
        auto candidate = base + "-" + std::to_string(index);
        if (!taken.contains(candidate)) return candidate;
    }
}

/// "Door" -> "Door (1)", "Door (1)" -> "Door (2)", skipping names in use.
std::string NextCopyName(const std::string& name, const std::set<std::string>& taken)
{
    auto stem = name;
    if (stem.size() > 4 && stem.back() == ')')
    {
        const auto open = stem.rfind(" (");
        if (open != std::string::npos && open + 2 < stem.size() - 1 &&
            std::all_of(stem.begin() + static_cast<std::ptrdiff_t>(open) + 2, stem.end() - 1,
                [](unsigned char c) { return std::isdigit(c) != 0; }))
            stem = stem.substr(0, open);
    }
    for (int index = 1;; ++index)
    {
        auto candidate = stem + " (" + std::to_string(index) + ")";
        if (!taken.contains(candidate)) return candidate;
    }
}

std::set<std::string> EntityIds(const Json& root)
{
    std::set<std::string> ids;
    for (const auto& entity : root["entities"]) ids.insert(entity.value("entityId", std::string{}));
    return ids;
}

/// The entity and every entity parented under it, directly or not.
std::set<std::string> Subtree(const Json& root, const std::set<std::string>& roots)
{
    auto result = roots;
    for (bool grew = true; grew;)
    {
        grew = false;
        for (const auto& entity : root["entities"])
        {
            const auto parent = entity.value("parentEntityId", std::string{});
            if (!parent.empty() && result.contains(parent) &&
                result.insert(entity.value("entityId", std::string{})).second)
                grew = true;
        }
    }
    return result;
}

double CleanDegrees(double degrees) noexcept
{
    const double rounded = std::round(degrees * 1000.0) / 1000.0;
    return rounded == 0.0 ? 0.0 : rounded;
}
}

std::array<double, 3> RotationToEulerDegrees(const std::array<double, 4>& rotation) noexcept
{
    const SagaEngine::Math::Quat quat{static_cast<float>(rotation[0]), static_cast<float>(rotation[1]),
                                      static_cast<float>(rotation[2]), static_cast<float>(rotation[3])};
    const auto radians = quat.Normalized().ToEulerAngles();
    constexpr double toDegrees = 180.0 / SagaEngine::Math::kPiD;
    return {CleanDegrees(radians.x * toDegrees), CleanDegrees(radians.y * toDegrees),
            CleanDegrees(radians.z * toDegrees)};
}

std::array<double, 4> EulerDegreesToRotation(const std::array<double, 3>& degrees) noexcept
{
    constexpr double toRadians = SagaEngine::Math::kPiD / 180.0;
    const auto quat = SagaEngine::Math::Quat::FromEuler(static_cast<float>(degrees[0] * toRadians),
                                                        static_cast<float>(degrees[1] * toRadians),
                                                        static_cast<float>(degrees[2] * toRadians));
    return {quat.x, quat.y, quat.z, quat.w};
}

struct SceneDocument::Impl
{
    Json root;
    // Only set while ReplaceText synchronously validates a staged tree.
    std::optional<std::string> stagedBytes;
    TextDocument text;
    std::string sceneId;
    std::vector<SceneEntityReadModel> entities;
    // Views borrow entity IDs. Build after all vector growth, clear before mutation.
    std::unordered_map<std::string_view, std::size_t> byId;
    std::map<ChangeSubscription, ChangeCallback> callbacks;
    ChangeSubscription nextSubscription = 1;

    // The id is built before the path is moved: argument evaluation order is
    // unspecified, and MSVC moved the path first, leaving the id "scene:".
    explicit Impl(const std::filesystem::path& path)
        : text("scene:" + path.filename().string(), DocumentKind::Scene,
               path, 1, true, [this](const std::string& bytes) { return Validate(bytes); }) {}

    std::vector<DocumentDiagnostic> Validate(const std::string& bytes) const
    {
        try
        {
            // The same schema and reference checks run on every path. Only the exact
            // serialization of the current append can reuse the in-memory JSON.
            if (stagedBytes && *stagedBytes == bytes) return ValidateScene(root);
            return ValidateScene(Json::parse(bytes));
        }
        catch (const Json::exception& error)
        {
            return {{"Scene.JsonInvalid",
                std::string("The scene file is damaged and cannot be read. ") + error.what()}};
        }
    }

    bool AppendTree(Json& tree)
    {
        auto& target = root.at("entities");
        struct PendingAppend
        {
            Json& array;
            std::optional<std::string>& bytes;
            std::size_t originalSize;
            bool committed = false;

            ~PendingAppend()
            {
                bytes.reset();
                if (!committed) array.get_ref<Json::array_t&>().resize(originalSize);
            }
        } pending{target, stagedBytes, target.size()};

        target.get_ref<Json::array_t&>().reserve(target.size() + tree.size());
        for (auto& entity : tree) target.push_back(std::move(entity));
        stagedBytes = root.dump(2);
        stagedBytes->push_back('\n');
        pending.committed = text.ReplaceText(*stagedBytes);
        return pending.committed;
    }
};

SceneDocument::SceneDocument(std::filesystem::path sourcePath)
    : impl_(std::make_unique<Impl>(std::move(sourcePath))) {}
SceneDocument::~SceneDocument() = default;

const DocumentSnapshot& SceneDocument::Snapshot() const noexcept { return impl_->text.Snapshot(); }
const std::vector<DocumentDiagnostic>& SceneDocument::Diagnostics() const noexcept { return impl_->text.Diagnostics(); }
const std::string& SceneDocument::SceneId() const noexcept { return impl_->sceneId; }

SceneDimension SceneDocument::Dimension() const noexcept
{
    return impl_->root.is_object() && impl_->root.value("dimension", std::string{}) == "2D"
        ? SceneDimension::TwoD : SceneDimension::ThreeD;
}

SceneCameraTarget SceneDocument::CameraTarget() const
{
    using Kind = SceneCameraTarget::Kind;
    SceneCameraTarget target;
    if (!impl_->root.is_object() || !impl_->root.contains("entities")) return target;
    for (const auto& entity : impl_->root.at("entities"))
    {
        if (entity.contains("place") && entity.at("place") != "World") continue;
        for (const auto& component : entity.at("components"))
        {
            if (component.at("type") != "Camera") continue;
            if (target.kind == Kind::Empty) target.kind = Kind::NeedsPrimary;
            if (!component.at("primary").get<bool>()) continue;
            if (target.kind == Kind::Primary) return {Kind::NeedsPrimary, {}};
            target = {Kind::Primary, entity.at("entityId").get<std::string>()};
        }
    }
    return target;
}

bool SceneDocument::SetPrimaryCamera(std::string_view entityId)
{
    const auto* selected = FindEntity(entityId);
    if (!selected || selected->place != "World" || !selected->transform) return false;
    auto next = impl_->root;
    bool found = false;
    for (auto& entity : next.at("entities"))
    {
        if (entity.contains("place") && entity.at("place") != "World") continue;
        const bool primary = entity.at("entityId").get_ref<const std::string&>() == entityId;
        for (auto& component : entity.at("components"))
        {
            if (component.at("type") != "Camera") continue;
            component["primary"] = primary;
            if (primary) found = true;
        }
    }
    if (!found || next == impl_->root) return false;
    return impl_->text.ReplaceText(next.dump(2) + "\n") && RefreshReadModel();
}

CameraFrameResult SceneDocument::SetCameraFrame(std::string_view id, const SceneCameraFrame& frame)
{
    using Result = CameraFrameResult;
    const auto target = CameraTarget();
    if (target.kind == SceneCameraTarget::Kind::NeedsPrimary) return Result::NeedsPrimary;
    if (target.entityId != id || !impl_->root.is_object()) return Result::Rejected;

    const bool ortho = frame.orthographicSize > 0;
    const double spread = ortho ? frame.orthographicSize : frame.verticalFovDegrees;
    if (!std::isfinite(frame.orthographicSize) || frame.orthographicSize < 0 ||
        !std::isfinite(spread) || spread <= 0 || (!ortho && spread >= 180) ||
        (!ortho && Dimension() == SceneDimension::TwoD)) return Result::InvalidView;
    for (double value : frame.position)
        if (!std::isfinite(value)) return Result::InvalidView;
    double norm = 0;
    for (double value : frame.rotation) norm += value * value;
    if (!std::isfinite(norm) || std::abs(norm - 1.0) > 1e-4) return Result::InvalidView;

    const char* projection = ortho ? "Orthographic" : "Perspective";
    const char* field = ortho ? "orthographicSize" : "verticalFovDegrees";
    if (id.empty())
    {
        if (!std::isfinite(frame.nearClip) || !std::isfinite(frame.farClip) ||
            frame.nearClip <= 0 || frame.farClip <= frame.nearClip) return Result::InvalidView;
        const Json pose = {{"type", "Transform"}, {"position", frame.position},
                           {"rotation", frame.rotation}, {"scale", {1, 1, 1}}};
        const Json lens = {{"type", "Camera"}, {"primary", true}, {"projection", projection},
                           {field, spread}, {"nearClip", frame.nearClip}, {"farClip", frame.farClip}};
        return CreateEntity("Game Camera", std::nullopt, Json::array({pose, lens}).dump(),
                            "Camera", "World") ? Result::Created : Result::Rejected;
    }

    auto next = impl_->root;
    auto* entity = FindEntityJson(next, id);
    if (!entity) return Result::Rejected;
    Json* pose = nullptr;
    Json* lens = nullptr;
    for (auto& component : entity->at("components"))
    {
        if (component.at("type") == "Transform") pose = &component;
        if (component.at("type") == "Camera") lens = &component;
    }
    if (!pose || !lens) return Result::Rejected;
    (*pose)["position"] = frame.position;
    (*pose)["rotation"] = frame.rotation;
    (*lens)["projection"] = projection;
    lens->erase(ortho ? "verticalFovDegrees" : "orthographicSize");
    (*lens)[field] = spread;
    if (next == impl_->root) return Result::Unchanged;
    // Replace the two components together so observers never see a half-framed shot.
    if (!impl_->text.ReplaceText(next.dump(2) + "\n") || !RefreshReadModel()) return Result::Rejected;
    return Result::Updated;
}

bool SceneDocument::SetDimension(SceneDimension dimension)
{
    if (!impl_->root.is_object() || dimension == Dimension()) return false;
    auto next = impl_->root;
    const bool twoD = dimension == SceneDimension::TwoD;
    // A 3D scene stays without the field, so files made before 2D existed
    // read the same.
    if (twoD) next["dimension"] = "2D";
    else if (next.value("schemaVersion", 1) >= 3) next["dimension"] = "3D";
    else next.erase("dimension");
    for (auto& entity : next["entities"])
    {
        Json* camera = nullptr;
        Json* transform = nullptr;
        for (auto& component : entity["components"])
        {
            const auto type = component.value("type", std::string{});
            if (type == "Camera") camera = &component;
            else if (type == "Transform") transform = &component;
            // Polygons, edges and one-way platforms are 2D only; in 3D the
            // collider keeps its size as a box.
            else if (type == "Collider" && !twoD)
            {
                const auto shape = component.value("shape", std::string{});
                if (shape == "Polygon" || shape == "Edge") component["shape"] = "Box";
                component.erase("points");
                component.erase("oneWay");
            }
        }
        if (!camera) continue;
        if (twoD && camera->value("projection", std::string{}) != "Orthographic")
        {
            camera->erase("verticalFovDegrees");
            (*camera)["projection"] = "Orthographic";
            (*camera)["orthographicSize"] = 5.0;
            // Looking down -Z at the X/Y plane, from in front of it.
            if (transform)
            {
                (*transform)["rotation"] = Json::array({0.0, 0.0, 0.0, 1.0});
                auto& position = (*transform)["position"];
                if (position.is_array() && position.size() == 3 && position[2].is_number() &&
                    position[2].get<double>() < 1.0)
                    position[2] = 10.0;
            }
        }
        else if (!twoD && camera->value("projection", std::string{}) != "Perspective")
        {
            camera->erase("orthographicSize");
            (*camera)["projection"] = "Perspective";
            (*camera)["verticalFovDegrees"] = 60.0;
        }
    }
    if (!impl_->text.ReplaceText(next.dump(2) + "\n")) return false;
    return RefreshReadModel();
}
bool SceneDocument::HasPlaces() const noexcept
{
    return impl_->root.is_object() && impl_->root.value("schemaVersion", 1) >= 3;
}

const std::vector<SceneEntityReadModel>& SceneDocument::Entities() const noexcept { return impl_->entities; }

const SceneEntityReadModel* SceneDocument::FindEntity(std::string_view entityId) const noexcept
{
    const auto it = impl_->byId.find(entityId);
    return it == impl_->byId.end() ? nullptr : &impl_->entities[it->second];
}

bool SceneDocument::RefreshReadModel()
{
    try { impl_->root = Json::parse(impl_->text.Text()); }
    catch (const Json::exception&) { return false; }
    return PublishReadModel();
}

bool SceneDocument::PublishReadModel(std::size_t unchangedPrefix)
{
    // Growing the vector may relocate short ID strings, even in the unchanged prefix.
    impl_->byId.clear();
    impl_->sceneId = impl_->root["sceneId"].get<std::string>();
    const auto& sources = impl_->root.at("entities");
    impl_->entities.resize(unchangedPrefix);
    impl_->entities.reserve(sources.size());
    for (std::size_t i = unchangedPrefix; i < sources.size(); ++i)
    {
        const auto& source = sources[i];
        SceneEntityReadModel entity;
        entity.entityId = source["entityId"].get<std::string>();
        entity.name = source["name"].get<std::string>();
        if (source.contains("parentEntityId"))
            entity.parentEntityId = source["parentEntityId"].get<std::string>();
        const auto has = [&source](std::string_view type)
        {
            for (const auto& component : source["components"])
                if (component.value("type", std::string{}) == type) return true;
            return false;
        };
        entity.kind = source.contains("kind") ? source["kind"].get<std::string>()
            : std::string(InferSceneObjectKind(has, entity.name));
        entity.place = source.contains("place") ? source["place"].get<std::string>() : "World";
        for (const auto& component : source["components"])
        {
            const auto type = component["type"].get<std::string>();
            entity.components.push_back({type, component.dump()});
            if (type == "Foldlight")
                entity.foldlight = SagaRuntime::Play::ParseFoldlight(
                    entity.components.back().canonicalProperties, Dimension() == SceneDimension::TwoD);
            if (type == "Transform")
            {
                SceneTransformReadModel transform;
                transform.position = ReadArray<3>(component["position"]);
                transform.rotation = ReadArray<4>(component["rotation"]);
                transform.scale = ReadArray<3>(component["scale"]);
                entity.transform = transform;
            }
        }
        impl_->entities.push_back(std::move(entity));
    }
    impl_->byId.reserve(impl_->entities.size());
    for (std::size_t i = 0; i < impl_->entities.size(); ++i)
        impl_->byId.emplace(impl_->entities[i].entityId, i);
    const auto callbacks = impl_->callbacks;
    for (const auto& [subscription, callback] : callbacks)
    {
        (void)subscription;
        if (callback) callback();
    }
    return true;
}

bool SceneDocument::Load() { return impl_->text.Load() && RefreshReadModel(); }

bool SceneDocument::RenameEntity(std::string_view entityId, std::string name)
{
    if (name.empty()) return false;
    auto next = impl_->root;
    auto* entity = FindEntityJson(next, entityId);
    if (!entity) return false;
    (*entity)["name"] = std::move(name);
    if (!impl_->text.ReplaceText(next.dump(2) + "\n")) return false;
    return RefreshReadModel();
}

bool SceneDocument::SetTransform(std::string_view entityId,
                                 const SceneTransformReadModel& transform)
{
    auto finite = [](double value) { return std::isfinite(value); };
    for (double value : transform.position) if (!finite(value)) return false;
    for (double value : transform.rotation) if (!finite(value)) return false;
    for (double value : transform.scale) if (!finite(value)) return false;
    auto next = impl_->root;
    auto* entity = FindEntityJson(next, entityId);
    if (!entity) return false;
    for (auto& component : (*entity)["components"])
    {
        if (component.value("type", std::string{}) != "Transform") continue;
        component["position"] = transform.position;
        component["rotation"] = transform.rotation;
        component["scale"] = transform.scale;
        if (!impl_->text.ReplaceText(next.dump(2) + "\n")) return false;
        return RefreshReadModel();
    }
    return false;
}

namespace
{
/// Tiles, colliders, physics bodies, trigger zones, lamps and event
/// bindings need scene schema 2, which only adds component types to schema
/// 1. A scene made before them moves up when it first gets one, so a scene
/// from any project can take them.
void RaiseSchemaForTiles(Json& next, const Json& components)
{
    if (next.value("schemaVersion", 1) != 1) return;
    static constexpr std::string_view kSchemaTwoTypes[] = {"Tilemap", "Collider", "RigidBody", "TriggerVolume",
        "TriggerParticipant", "PointLight", "SpotLight", "ScriptEventBinding", "Sprite", "SpriteAnimation", "Camera2D", "Parallax", "SceneFade",
        "Gravity2D", "Joint2D"};
    for (const auto& component : components)
    {
        if (!component.is_object()) continue;
        const auto type = component.value("type", std::string{});
        if (std::find(std::begin(kSchemaTwoTypes), std::end(kSchemaTwoTypes), type) != std::end(kSchemaTwoTypes))
        {
            next["schemaVersion"] = 2;
            return;
        }
    }
}

/// Gives a new object of a schema 3 scene its kind and place: the kind
/// asked for, or the one its components make it, and its parent's place, or
/// the one asked for at the top level. Older scenes take neither.
bool GiveKindAndPlace(const Json& scene, Json& entity, std::string_view kind, std::string_view place)
{
    if (scene.value("schemaVersion", 1) < 3) return true;
    const auto has = [&entity](std::string_view type)
    {
        for (const auto& component : entity["components"])
            if (component.is_object() && component.value("type", std::string{}) == type) return true;
        return false;
    };
    if (!kind.empty() && !IsSceneObjectKind(kind)) return false;
    entity["kind"] = kind.empty()
        ? std::string(InferSceneObjectKind(has, entity.value("name", std::string{})))
        : std::string(kind);
    std::string where = place.empty() ? "World" : std::string(place);
    if (entity.contains("parentEntityId"))
        for (const auto& other : scene["entities"])
            if (other.value("entityId", std::string{}) == entity["parentEntityId"].get<std::string>())
                where = other.value("place", std::string{"World"});
    if (!IsScenePlace(where)) return false;
    entity["place"] = where;
    return true;
}

template<class Edit>
bool ApplyTransformBatch(Json& next, std::span<const Edit> edits)
{
    std::unordered_map<std::string_view, const Edit*> pending;
    pending.reserve(edits.size());
    for (const auto& edit : edits)
    {
        if (!pending.emplace(edit.entityId, &edit).second) return false;
    }

    // Resolve the whole batch before publishing any text or notifying observers.
    bool changed = false;
    for (auto& entity : next.at("entities"))
    {
        const auto it = pending.find(entity.at("entityId").get_ref<const std::string&>());
        if (it == pending.end()) continue;
        for (auto& component : entity.at("components"))
        {
            if (component.at("type") != "Transform") continue;
            const auto assign = [&]<std::size_t N>(const char* field, const std::array<double, N>& values)
            {
                for (double v : values) if (!std::isfinite(v)) return false;
                if (!component.contains(field) || ReadArray<N>(component.at(field)) != values)
                {
                    component[field] = values;
                    changed = true;
                }
                return true;
            };
            const auto& edit = *it->second;
            if constexpr (requires { edit.transform; })
            {
                const auto& value = edit.transform;
                double norm = 0;
                for (double v : value.rotation) norm += v * v;
                if (!(norm > 0) || !std::isfinite(norm) ||
                    !assign("position", value.position) || !assign("rotation", value.rotation) ||
                    !assign("scale", value.scale)) return false;
            }
            else if (!assign("position", edit.position)) return false;
            pending.erase(it);
            break;
        }
        if (pending.empty()) break;
    }
    return changed && pending.empty();
}
}

bool SceneDocument::SetPositions(std::span<const ScenePositionEdit> edits)
{
    if (edits.empty() || impl_->root.is_null()) return false;
    auto next = impl_->root;
    if (!ApplyTransformBatch(next, edits)) return false;
    if (!impl_->text.ReplaceText(next.dump(2) + "\n")) return false;
    // ReplaceText validated this exact serialization. Reuse the candidate DOM.
    impl_->root = std::move(next);
    return PublishReadModel();
}

bool SceneDocument::SetTransforms(std::span<const SceneTransformEdit> edits)
{
    if (edits.empty() || impl_->root.is_null()) return false;
    auto next = impl_->root;
    if (!ApplyTransformBatch(next, edits)) return false;
    if (!impl_->text.ReplaceText(next.dump(2) + "\n")) return false;
    impl_->root = std::move(next);
    return PublishReadModel();
}

std::optional<std::string> SceneDocument::CreateEntity(
    std::string name, std::optional<std::string> parentEntityId,
    std::string_view componentsJson, std::string_view kind, std::string_view place)
{
    if (name.empty() || impl_->root.is_null()) return std::nullopt;
    Json components;
    try { components = Json::parse(componentsJson); }
    catch (const Json::exception&) { return std::nullopt; }
    if (!components.is_array()) return std::nullopt;
    auto next = impl_->root;
    const auto id = UniqueValue(SlugFromName(name), EntityIds(next));
    // A ready-made piece names its behavior attachment "attachment://{entity}/coin":
    // the placeholder becomes the new id, kept unique like a duplicate's.
    std::set<std::string> takenAttachments;
    for (const auto& entity : next["entities"])
        for (const auto& component : entity["components"])
            if (component.contains("attachmentId"))
                takenAttachments.insert(component.value("attachmentId", std::string{}));
    for (auto& component : components)
    {
        if (!component.is_object() || !component.contains("attachmentId") ||
            !component["attachmentId"].is_string()) continue;
        auto attachment = component["attachmentId"].get<std::string>();
        constexpr std::string_view placeholder = "{entity}";
        if (const auto at = attachment.find(placeholder); at != std::string::npos)
            attachment.replace(at, placeholder.size(), id);
        attachment = UniqueValue(attachment, takenAttachments);
        takenAttachments.insert(attachment);
        component["attachmentId"] = attachment;
    }
    Json entity = {{"entityId", id}, {"name", std::move(name)},
                   {"components", std::move(components)}};
    if (parentEntityId) entity["parentEntityId"] = *parentEntityId;
    RaiseSchemaForTiles(next, entity["components"]);
    if (!GiveKindAndPlace(next, entity, kind, place)) return std::nullopt;
    next["entities"].push_back(std::move(entity));
    if (!impl_->text.ReplaceText(next.dump(2) + "\n") || !RefreshReadModel())
        return std::nullopt;
    return id;
}

std::optional<std::string> SceneDocument::CreateEntityTree(
    std::optional<std::string> parentEntityId, std::string_view treeJson)
{
    if (impl_->root.is_null()) return std::nullopt;
    if (parentEntityId && !FindEntity(*parentEntityId)) return std::nullopt;
    Json tree;
    try { tree = Json::parse(treeJson); }
    catch (const Json::exception&) { return std::nullopt; }
    if (!tree.is_array() || tree.empty()) return std::nullopt;
    auto takenIds = EntityIds(impl_->root);
    std::set<std::string> takenAttachments;
    for (const auto& entity : impl_->root.at("entities"))
        for (const auto& component : entity["components"])
            if (component.contains("attachmentId"))
                takenAttachments.insert(component.value("attachmentId", std::string{}));
    std::vector<std::string> ids;
    ids.reserve(tree.size());
    for (std::size_t index = 0; index < tree.size(); ++index)
    {
        auto& item = tree[index];
        if (!item.is_object() || !item.contains("name") || !item["name"].is_string() ||
            item["name"].get<std::string>().empty() || !item.contains("components") ||
            !item["components"].is_array()) return std::nullopt;
        // An object lists its parent by its place in the tree, before it.
        std::optional<std::string> parent = parentEntityId;
        if (item.contains("parent") && item["parent"].is_null())
            parent.reset();
        else if (item.contains("parent"))
        {
            if (!item["parent"].is_number_unsigned() || item["parent"].get<std::size_t>() >= index)
                return std::nullopt;
            parent = ids[item["parent"].get<std::size_t>()];
        }
        const auto name = item["name"].get<std::string>();
        const auto kind = item.contains("kind") && item["kind"].is_string()
            ? item["kind"].get<std::string>() : std::string{};
        // A top item may say where it goes, such as the Player Template; a child goes with its parent.
        const auto place = item.contains("place") && item["place"].is_string()
            ? item["place"].get<std::string>() : std::string{};
        const auto id = UniqueValue(SlugFromName(name), takenIds);
        takenIds.insert(id);
        auto components = std::move(item["components"]);
        for (auto& component : components)
        {
            if (!component.is_object() || !component.contains("attachmentId") ||
                !component["attachmentId"].is_string()) continue;
            auto attachment = component["attachmentId"].get<std::string>();
            constexpr std::string_view placeholder = "{entity}";
            if (const auto at = attachment.find(placeholder); at != std::string::npos)
                attachment.replace(at, placeholder.size(), id);
            attachment = UniqueValue(attachment, takenAttachments);
            takenAttachments.insert(attachment);
            component["attachmentId"] = attachment;
        }
        item = Json::object();
        item["entityId"] = id;
        item["name"] = name;
        item["components"] = std::move(components);
        if (parent) item["parentEntityId"] = *parent;
        if (impl_->root.value("schemaVersion", 1) >= 3)
        {
            // The scene with the earlier items of the tree, so a child finds
            // the place of a parent made in the same step.
            Json scene = {{"schemaVersion", 3}, {"entities", impl_->root.at("entities")}};
            for (std::size_t earlier = 0; earlier < index; ++earlier) scene["entities"].push_back(tree[earlier]);
            if (!GiveKindAndPlace(scene, item, kind, place)) return std::nullopt;
        }
        ids.push_back(id);
    }

    if (!CoopLinks::Resolve(tree, &ids)) return std::nullopt;

    // Resolve the entire tree before touching the scene. ReplaceText owns validation,
    // history and recovery. Notify observers only after the new IDs are indexed.
    const auto prefix = impl_->entities.size();
    const auto schema = impl_->root.value("schemaVersion", 1);
    for (const auto& item : tree) RaiseSchemaForTiles(impl_->root, item["components"]);
    if (!impl_->AppendTree(tree))
    {
        impl_->root["schemaVersion"] = schema;
        return std::nullopt;
    }
    if (!PublishReadModel(prefix)) return std::nullopt;
    return ids.front();
}

bool SceneDocument::DeleteEntities(const std::vector<std::string>& entityIds)
{
    if (entityIds.empty() || impl_->root.is_null()) return false;
    for (const auto& id : entityIds)
        if (!FindEntity(id)) return false;
    auto next = impl_->root;
    const auto removed = Subtree(next, {entityIds.begin(), entityIds.end()});
    auto& entities = next["entities"];
    entities.erase(std::remove_if(entities.begin(), entities.end(), [&](const Json& entity)
        { return removed.contains(entity.value("entityId", std::string{})); }),
        entities.end());
    // The scene validator refuses a scene whose remaining entities still
    // name a removed one, so a referenced entity is not deleted.
    if (!impl_->text.ReplaceText(next.dump(2) + "\n")) return false;
    return RefreshReadModel();
}

std::optional<std::string> SceneDocument::DuplicateEntity(std::string_view entityId)
{
    auto copies = DuplicateEntities({std::string(entityId)});
    if (copies.empty()) return std::nullopt;
    return copies.front();
}

std::vector<std::string> SceneDocument::DuplicateEntities(const std::vector<std::string>& entityIds)
{
    if (entityIds.empty() || impl_->root.is_null()) return {};
    const auto* first = FindEntity(entityIds.front());
    if (!first) return {};
    std::set<std::string> roots;
    for (const auto& id : entityIds)
    {
        const auto* entity = FindEntity(id);
        if (!entity || entity->place != first->place || entity->parentEntityId != first->parentEntityId ||
            !roots.insert(id).second) return {};
    }
    auto next = impl_->root;
    const auto copied = Subtree(next, roots);
    auto takenIds = EntityIds(next);
    std::set<std::string> takenNames;
    std::set<std::string> takenAttachments;
    for (const auto& entity : next["entities"])
    {
        takenNames.insert(entity.value("name", std::string{}));
        for (const auto& component : entity["components"])
            if (component.contains("attachmentId"))
                takenAttachments.insert(component.value("attachmentId", std::string{}));
    }
    // New ids for every copied entity and behavior attachment, so references
    // inside the copy point at the copy and never at the original.
    std::map<std::string, std::string> entityMap;
    std::map<std::string, std::string> attachmentMap;
    std::size_t lastIndex = 0;
    for (std::size_t index = 0; index < next["entities"].size(); ++index)
    {
        const auto& entity = next["entities"][index];
        const auto id = entity.value("entityId", std::string{});
        if (!copied.contains(id)) continue;
        lastIndex = index;
        entityMap[id] = UniqueValue(id, takenIds);
        takenIds.insert(entityMap[id]);
        for (const auto& component : entity["components"])
            if (component.contains("attachmentId"))
            {
                const auto attachment = component.value("attachmentId", std::string{});
                attachmentMap[attachment] = UniqueValue(attachment, takenAttachments);
                takenAttachments.insert(attachmentMap[attachment]);
            }
    }
    auto remap = [](Json& object, std::string_view field,
                    const std::map<std::string, std::string>& map)
    {
        const auto found = object.find(std::string(field));
        if (found == object.end() || !found->is_string()) return;
        const auto mapped = map.find(found->get<std::string>());
        if (mapped != map.end()) *found = mapped->second;
    };
    Json copies = Json::array();
    for (const auto& entity : next["entities"])
    {
        if (!copied.contains(entity.value("entityId", std::string{}))) continue;
        auto copy = entity;
        remap(copy, "entityId", entityMap);
        remap(copy, "parentEntityId", entityMap);
        if (roots.contains(entity.at("entityId").get<std::string>()))
        {
            copy["name"] = NextCopyName(copy.value("name", std::string{}), takenNames);
            takenNames.insert(copy["name"].get<std::string>());
        }
        for (auto& component : copy["components"])
        {
            remap(component, "attachmentId", attachmentMap);
            remap(component, "targetAttachmentId", attachmentMap);
            remap(component, "sourceEntityId", entityMap);
            remap(component, "targetEntityId", entityMap);
            if (auto* settings = CoopLinks::DoorSettings(component))
                for (const auto* key : CoopLinks::Fields) remap(*settings, key, entityMap);
        }
        copies.push_back(std::move(copy));
    }
    auto& entities = next["entities"];
    entities.insert(entities.begin() + static_cast<std::ptrdiff_t>(lastIndex) + 1,
                    copies.begin(), copies.end());
    if (!impl_->text.ReplaceText(next.dump(2) + "\n") || !RefreshReadModel())
        return {};
    std::vector<std::string> result;
    for (const auto& id : entityIds) result.push_back(entityMap.at(id));
    return result;
}

bool SceneDocument::SetParent(std::string_view entityId,
                              std::optional<std::string> parentEntityId)
{
    if (parentEntityId && (*parentEntityId == entityId || !FindEntity(*parentEntityId)))
        return false;
    auto next = impl_->root;
    auto* entity = FindEntityJson(next, entityId);
    if (!entity) return false;
    if (parentEntityId) (*entity)["parentEntityId"] = *parentEntityId;
    else entity->erase("parentEntityId");
    // Under a new parent the object and its children live where it lives.
    if (parentEntityId && next.value("schemaVersion", 1) >= 3)
    {
        const auto* parent = FindEntityJson(next, *parentEntityId);
        const auto place = parent ? parent->value("place", std::string{"World"}) : std::string{"World"};
        const auto moved = Subtree(next, {std::string(entityId)});
        for (auto& item : next["entities"])
            if (moved.contains(item.value("entityId", std::string{}))) item["place"] = place;
    }
    // A move under one of its own children is a cycle; the validator refuses it.
    if (!impl_->text.ReplaceText(next.dump(2) + "\n")) return false;
    return RefreshReadModel();
}

namespace
{
/// An older scene moves up to schema 3 the first time an object changes
/// kind or place: every object keeps the kind its components make it and
/// lives in the world, and the scene says what it is (3D unless 2D).
void RaiseToPlaces(Json& next, const std::vector<SceneEntityReadModel>& entities)
{
    if (next.value("schemaVersion", 1) >= 3) return;
    next["schemaVersion"] = 3;
    next["dimension"] = next.value("dimension", std::string{"3D"});
    for (auto& item : next["entities"])
    {
        const auto id = item.value("entityId", std::string{});
        for (const auto& entity : entities)
            if (entity.entityId == id) item["kind"] = entity.kind;
        item["place"] = "World";
    }
}
} // namespace

bool SceneDocument::SetPlace(std::string_view entityId, std::string_view place)
{
    if (!IsScenePlace(place) || impl_->root.is_null()) return false;
    const auto* current = FindEntity(entityId);
    if (!current || current->place == place) return false;
    auto next = impl_->root;
    RaiseToPlaces(next, Entities());
    // It leaves its parent, who lives elsewhere; its children come along.
    if (auto* entity = FindEntityJson(next, entityId)) entity->erase("parentEntityId");
    const auto moved = Subtree(next, {std::string(entityId)});
    for (auto& item : next["entities"])
        if (moved.contains(item.value("entityId", std::string{}))) item["place"] = std::string(place);
    if (!impl_->text.ReplaceText(next.dump(2) + "\n")) return false;
    return RefreshReadModel();
}

bool SceneDocument::SetKind(std::string_view entityId, std::string_view kind)
{
    if (!IsSceneObjectKind(kind) || impl_->root.is_null()) return false;
    const auto* current = FindEntity(entityId);
    if (!current || current->kind == kind) return false;
    auto next = impl_->root;
    RaiseToPlaces(next, Entities());
    auto* entity = FindEntityJson(next, entityId);
    if (!entity) return false;
    (*entity)["kind"] = std::string(kind);
    // The new kind brings what it needs; what the object had stays.
    auto& components = (*entity)["components"];
    const auto has = [&components](std::string_view type)
    {
        for (const auto& component : components)
            if (component.value("type", std::string{}) == type) return true;
        return false;
    };
    for (const auto& type : ComponentsForKind(kind))
        if (!has(type.type))
            components.push_back(Json::parse(type.json));
    if (!impl_->text.ReplaceText(next.dump(2) + "\n")) return false;
    return RefreshReadModel();
}

bool SceneDocument::AddComponent(std::string_view entityId, std::string_view componentJson)
{
    Json component;
    try { component = Json::parse(componentJson); }
    catch (const Json::exception&) { return false; }
    if (!component.is_object() || !component.contains("type")) return false;
    auto next = impl_->root;
    auto* entity = FindEntityJson(next, entityId);
    if (!entity) return false;
    RaiseSchemaForTiles(next, Json::array({component}));
    (*entity)["components"].push_back(std::move(component));
    // A second component of a type is refused by the validator.
    if (!impl_->text.ReplaceText(next.dump(2) + "\n")) return false;
    return RefreshReadModel();
}

bool SceneDocument::RemoveComponent(std::string_view entityId, std::string_view type,
                                    std::string_view attachmentId)
{
    if (type == "Transform") return false;
    auto next = impl_->root;
    auto* entity = FindEntityJson(next, entityId);
    if (!entity) return false;
    auto& components = (*entity)["components"];
    const auto before = components.size();
    components.erase(std::remove_if(components.begin(), components.end(),
        [type, attachmentId](const Json& component)
        {
            return component.value("type", std::string{}) == type &&
                (attachmentId.empty() || component.value("attachmentId", std::string{}) == attachmentId);
        }), components.end());
    if (components.size() == before) return false;
    if (!impl_->text.ReplaceText(next.dump(2) + "\n")) return false;
    return RefreshReadModel();
}

bool SceneDocument::SetTilemapContents(std::string_view entityId, const Tilemap& painted)
{
    auto next = impl_->root;
    auto* entity = FindEntityJson(next, entityId);
    if (!entity) return false;
    for (auto& component : (*entity)["components"])
    {
        if (component.value("type", std::string{}) != "Tilemap") continue;
        // Validate and publish only the complete stroke. Keep the map's
        // original layer, order and cell size, including implicit defaults.
        auto fields = Json::parse(TilemapJson(painted), nullptr, false);
        if (!fields.is_object()) return false;
        if (component.at("tiles") == fields.at("tiles") && component.at("cells") == fields.at("cells"))
            return false;
        component["tiles"] = std::move(fields["tiles"]);
        component["cells"] = std::move(fields["cells"]);
        if (!impl_->text.ReplaceText(next.dump(2) + "\n")) return false;
        return RefreshReadModel();
    }
    return false;
}

bool SceneDocument::SetComponentProperty(std::string_view entityId, std::string_view type,
                                         std::string_view property, std::string_view valueJson,
                                         std::string_view attachmentId)
{
    if (property.empty() || property == "type") return false;
    Json value;
    try { value = Json::parse(valueJson); }
    catch (const Json::exception&) { return false; }
    auto next = impl_->root;
    auto* entity = FindEntityJson(next, entityId);
    if (!entity) return false;
    for (auto& component : (*entity)["components"])
    {
        if (component.value("type", std::string{}) != type) continue;
        if (!attachmentId.empty() && component.value("attachmentId", std::string{}) != attachmentId) continue;
        if (component.contains(property) && component[std::string(property)] == value) return false;
        component[std::string(property)] = std::move(value);
        // A collider that turns into a polygon or an edge starts from its
        // box: the four corners, or the line along its top. Other shapes
        // have no points.
        if (type == "Collider" && property == "shape")
        {
            const auto shape = component.value("shape", std::string{});
            const bool planar = shape == "Polygon" || shape == "Edge";
            if (!planar) component.erase("points");
            else if (!component.contains("points") || !component["points"].is_array() ||
                     component["points"].size() < (shape == "Polygon" ? 3u : 2u) ||
                     component["points"].size() > (shape == "Polygon" ? 8u : 256u))
            {
                const auto size = component.value("size", Json::array({1.0, 1.0, 1.0}));
                const double halfX = size.is_array() && size.size() == 3 && size[0].is_number()
                    ? 0.5 * size[0].get<double>() : 0.5;
                const double halfY = size.is_array() && size.size() == 3 && size[1].is_number()
                    ? 0.5 * size[1].get<double>() : 0.5;
                component["points"] = shape == "Polygon"
                    ? Json::array({Json::array({-halfX, -halfY}), Json::array({halfX, -halfY}),
                                   Json::array({halfX, halfY}), Json::array({-halfX, halfY})})
                    : Json::array({Json::array({-halfX, halfY}), Json::array({halfX, halfY})});
            }
        }
        if (!impl_->text.ReplaceText(next.dump(2) + "\n")) return false;
        return RefreshReadModel();
    }
    return false;
}

bool SceneDocument::SetAppearance(std::string_view entityId, std::string_view meshAssetId,
                                  std::string_view materialAssetId)
{
    if (meshAssetId.empty() || materialAssetId.empty()) return false;
    auto next = impl_->root;
    auto* entity = FindEntityJson(next, entityId);
    if (!entity) return false;
    auto& components = (*entity)["components"];
    Json* renderer = nullptr;
    for (auto& component : components)
        if (component.value("type", std::string{}) == "MeshRenderer") renderer = &component;
    if (!renderer)
    {
        components.push_back({{"type", "MeshRenderer"}});
        renderer = &components.back();
    }
    else if (renderer->value("meshAssetId", std::string{}) == meshAssetId &&
             renderer->value("materialAssetId", std::string{}) == materialAssetId)
        return false;
    (*renderer)["meshAssetId"] = std::string(meshAssetId);
    (*renderer)["materialAssetId"] = std::string(materialAssetId);
    if (!impl_->text.ReplaceText(next.dump(2) + "\n")) return false;
    return RefreshReadModel();
}

DocumentSaveStatus SceneDocument::Save() { return impl_->text.Save(); }
bool SceneDocument::Reload() { return impl_->text.Reload() && RefreshReadModel(); }
DocumentExternalChangeState SceneDocument::CheckExternalChange() { return impl_->text.CheckExternalChange(); }
DocumentCloseStatus SceneDocument::RequestClose() const noexcept { return impl_->text.RequestClose(); }
bool SceneDocument::CanUndo() const noexcept { return impl_->text.CanUndo(); }
bool SceneDocument::CanRedo() const noexcept { return impl_->text.CanRedo(); }
bool SceneDocument::Undo() { return impl_->text.Undo() && RefreshReadModel(); }
bool SceneDocument::Redo() { return impl_->text.Redo() && RefreshReadModel(); }
const DocumentRecoverySnapshot& SceneDocument::Recovery() const noexcept { return impl_->text.Recovery(); }
void SceneDocument::FlushRecovery() { impl_->text.FlushRecovery(); }
void SceneDocument::RestoreDiscardedRecovery() { impl_->text.RestoreDiscardedRecovery(); }
bool SceneDocument::DiscardOfferedRecovery() { return impl_->text.DiscardOfferedRecovery(); }
bool SceneDocument::RecoverAsDirtyBuffer() { return impl_->text.RecoverAsDirtyBuffer() && RefreshReadModel(); }
bool SceneDocument::DiscardRecovery() { return impl_->text.DiscardRecovery(); }

SceneDocument::ChangeSubscription SceneDocument::SubscribeChanges(ChangeCallback callback)
{
    if (!callback) return InvalidChangeSubscription;
    const auto subscription = impl_->nextSubscription++;
    impl_->callbacks.emplace(subscription, std::move(callback));
    return subscription;
}

void SceneDocument::UnsubscribeChanges(ChangeSubscription subscription)
{
    impl_->callbacks.erase(subscription);
}

} // namespace SagaEditor
