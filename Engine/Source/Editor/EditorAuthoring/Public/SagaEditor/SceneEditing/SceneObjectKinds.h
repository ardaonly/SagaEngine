// SPDX-License-Identifier: MPL-2.0
/// @file SceneObjectKinds.h
/// @brief What a scene object is and where it lives (scene schema 3).
///
/// Every object of a schema 3 scene has a kind and a place. The kind says
/// what the object is: it brings the components that make it that thing,
/// and the object may hold more. The place says where it lives: World
/// objects are in play for everyone, ServerStorage objects wait on the
/// server until a script copies them into the world, and the PlayerTemplate
/// is copied for every player who joins. A child lives where its parent
/// lives. Older scenes have neither; the editor reads their kind from their
/// components and keeps them all in World.

#pragma once

#include <algorithm>
#include <array>
#include <optional>
#include <string>
#include <string_view>

namespace SagaEditor
{

inline constexpr std::array<std::string_view, 10> kSceneObjectKinds{
    "Group", "Part", "Sprite", "PhysicsBody", "Character", "PlayerStart",
    "TriggerZone", "Camera", "Light", "Tilemap"};

inline constexpr std::array<std::string_view, 3> kScenePlaces{
    "World", "ServerStorage", "PlayerTemplate"};

[[nodiscard]] inline bool IsSceneObjectKind(std::string_view kind) noexcept
{
    return std::find(kSceneObjectKinds.begin(), kSceneObjectKinds.end(), kind) != kSceneObjectKinds.end();
}

[[nodiscard]] inline bool IsScenePlace(std::string_view place) noexcept
{
    return std::find(kScenePlaces.begin(), kScenePlaces.end(), place) != kScenePlaces.end();
}

/// The words the editor shows for a kind: "PhysicsBody" reads "Physics body".
[[nodiscard]] inline std::string_view SceneObjectKindLabel(std::string_view kind) noexcept
{
    if (kind == "PhysicsBody") return "Physics body";
    if (kind == "PlayerStart") return "Player start";
    if (kind == "TriggerZone") return "Trigger zone";
    return kind;
}

/// The words the editor shows for a place.
[[nodiscard]] inline std::string_view ScenePlaceLabel(std::string_view place) noexcept
{
    if (place == "ServerStorage") return "Server storage";
    if (place == "PlayerTemplate") return "Player template";
    return "World";
}

/// The kind an object's components make it, for objects that do not say:
/// scenes made before kinds, and objects added without one. `has` answers
/// whether the object holds a component of a type; `name` is its name,
/// for the player start older scenes mark with an empty named object.
template<class Has>
[[nodiscard]] std::string_view InferSceneObjectKind(Has&& has, std::string_view name = {})
{
    if (has("Camera")) return "Camera";
    if (has("DirectionalLight") || has("PointLight") || has("SpotLight")) return "Light";
    if (has("TriggerVolume")) return "TriggerZone";
    if (has("Tilemap")) return "Tilemap";
    if (has("RigidBody") && has("Collider")) return "PhysicsBody";
    if (has("Sprite")) return "Sprite";
    if (has("MeshRenderer")) return "Part";
    std::string lower(name);
    std::transform(lower.begin(), lower.end(), lower.begin(),
        [](unsigned char c) { return static_cast<char>(c >= 'A' && c <= 'Z' ? c + 32 : c); });
    if (lower.find("spawn") != std::string::npos || lower.find("playerstart") != std::string::npos ||
        lower.find("player start") != std::string::npos)
        return "PlayerStart";
    return "Group";
}

/// What a kind still needs among the object's components, in the words the
/// Inspector uses, or nothing when it has all of it.
template<class Has>
[[nodiscard]] std::optional<std::string> MissingForKind(std::string_view kind, Has&& has)
{
    if (kind == "Part" && !has("MeshRenderer")) return "a Shape";
    if (kind == "Sprite" && !has("Sprite")) return "a Sprite";
    if (kind == "PhysicsBody" && (!has("RigidBody") || !has("Collider"))) return "a Physics body and a Collider";
    if (kind == "Character" && !has("Collider")) return "a Collider";
    if (kind == "TriggerZone" && !has("TriggerVolume")) return "a Trigger zone";
    if (kind == "Camera" && !has("Camera")) return "a Camera";
    if (kind == "Light" && !has("DirectionalLight") && !has("PointLight") && !has("SpotLight")) return "a Light";
    if (kind == "Tilemap" && !has("Tilemap")) return "Tiles";
    return std::nullopt;
}

} // namespace SagaEditor
