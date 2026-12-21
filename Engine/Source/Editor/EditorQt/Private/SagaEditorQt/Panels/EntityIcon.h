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

/// An object's most telling component, so a creator sees a camera, a light
/// or a script at a glance.
[[nodiscard]] inline EditorIcon IconForEntity(const SceneEntityReadModel& entity)
{
    const auto has = [&entity](std::string_view type)
    {
        return std::any_of(entity.components.begin(), entity.components.end(),
            [type](const SceneComponentReadModel& component) { return component.type == type; });
    };
    if (has("Camera")) return EditorIcon::Camera;
    if (has("SpotLight")) return EditorIcon::SpotLight;
    if (has("DirectionalLight") || has("PointLight")) return EditorIcon::Light;
    if (has("TriggerVolume")) return EditorIcon::TriggerArea;
    if (has("BehaviorAttachment") || has("BehaviorReference")) return EditorIcon::ScriptCSharp;
    if (has("ScriptActionBinding") || has("ScriptEventBinding")) return EditorIcon::Event;
    if (has("MeshRenderer")) return EditorIcon::Part;
    // Scenes mark the player's start with a named empty entity.
    std::string name = entity.name;
    std::transform(name.begin(), name.end(), name.begin(),
        [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (name.find("spawn") != std::string::npos || name.find("playerstart") != std::string::npos)
        return EditorIcon::SpawnPoint;
    return EditorIcon::Model;
}

} // namespace SagaEditor
