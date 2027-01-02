// SPDX-License-Identifier: MPL-2.0
/// @file SceneDocumentValidation.cpp
/// @brief Checking a scene file when it is read, in the words the Inspector
///        uses.

#include "SagaEditor/SceneEditing/SceneDocument.h"
#include "SagaEditor/SceneEditing/SceneDocumentDetail.h"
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
using namespace SceneDocumentDetail;

namespace
{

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

} // namespace

} // namespace SagaEditor

namespace SagaEditor::SceneDocumentDetail
{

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
            // The animations of a character's joints, which bend the models under it.
            else if (type == "CharacterAnimation" && schemaVersion >= 2)
            {
                const auto invalid = [&]
                {
                    return std::vector<DocumentDiagnostic>{{"Scene.CharacterAnimationInvalid", ObjectLabel(entity) +
                        "A character's animation works in a 3D scene. It needs its character, 1 to 256 animations "
                        "with names of their own, plays one of them at a speed above 0 and up to 10, and changes "
                        "between them in 0 to 5 seconds."}};
                };
                const auto speed = NumberAt(component, "speed"), transition = NumberAt(component, "transition");
                if (twoD || !ContainsOnly(component, {"type", "rigAssetId", "clips", "playing", "speed", "transition"}) ||
                    !NonEmptyString(component, "rigAssetId") || !NonEmptyString(component, "playing") ||
                    !component.contains("clips") || !component["clips"].is_array() ||
                    component["clips"].empty() || component["clips"].size() > 256 ||
                    !(speed > 0 && speed <= 10) || !(transition >= 0 && transition <= 5))
                    return invalid();
                std::set<std::string> names;
                for (const auto& clip : component["clips"])
                    if (!clip.is_object() || !ContainsOnly(clip, {"name", "loop"}) || !NonEmptyString(clip, "name") ||
                        !names.insert(clip["name"].get<std::string>()).second || !BooleanAt(clip, "loop"))
                        return invalid();
                if (!names.contains(component["playing"].get<std::string>())) return invalid();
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

} // namespace SagaEditor::SceneDocumentDetail
