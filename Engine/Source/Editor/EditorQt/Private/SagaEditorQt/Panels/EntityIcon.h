// SPDX-License-Identifier: MPL-2.0
/// @file EntityIcon.h
/// @brief The Saga 16 icon that stands for a scene object, shared by the
///        object cards and the Inspector's header.

#pragma once

#include "SagaEditor/SceneEditing/SceneDocument.h"
#include "SagaEditorQt/EditorIcons.h"

#include <algorithm>
#include <cctype>
#include <string>
#include <string_view>

namespace SagaEditor
{

/// The icon of what the object is: its kind (SceneObjectKinds.h). A
/// behavior does not change it, so a moving platform still reads as a
/// part and a camera as a camera.
[[nodiscard]] inline EditorIcon IconForEntity(const SceneEntityReadModel& entity)
{
    const auto has = [&entity](std::string_view type)
    {
        return std::any_of(entity.components.begin(), entity.components.end(),
            [type](const SceneComponentReadModel& component) { return component.type == type; });
    };
    const std::string_view kind = entity.kind;
    if (kind == "Camera") return EditorIcon::Camera;
    if (kind == "Light") return has("SpotLight") ? EditorIcon::SpotLight : EditorIcon::Light;
    if (kind == "TriggerZone") return EditorIcon::TriggerArea;
    if (kind == "Tilemap") return EditorIcon::Tilemap;
    if (kind == "PhysicsBody") return EditorIcon::PhysicsBody;
    if (kind == "Character") return EditorIcon::Character;
    if (kind == "PlayerStart") return EditorIcon::SpawnPoint;
    if (kind == "Part") return EditorIcon::Part;
    if (kind == "Sprite") return EditorIcon::Material;
    return EditorIcon::Folder;
}

/// The icon of a place objects live in.
[[nodiscard]] inline EditorIcon IconForPlace(std::string_view place)
{
    if (place == "ServerStorage") return EditorIcon::ServerStorage;
    if (place == "PlayerTemplate") return EditorIcon::PlayerTemplate;
    return EditorIcon::World;
}

} // namespace SagaEditor
