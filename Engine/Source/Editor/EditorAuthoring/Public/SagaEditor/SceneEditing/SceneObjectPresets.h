// SPDX-License-Identifier: MPL-2.0
/// @file SceneObjectPresets.h
/// @brief Ready-made objects a creator can add to a scene.

#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace SagaEditor
{

/// One ready-made object: a name and the engine components it starts with.
struct SceneObjectPreset
{
    std::string id;             ///< Stable id, such as "camera".
    std::string displayName;    ///< Menu text and the new object's name.
    std::string componentsJson; ///< JSON array of components, Transform first.
};

/// The objects offered by the Add menu, in menu order.
[[nodiscard]] const std::vector<SceneObjectPreset>& BuiltinSceneObjectPresets();

/// The preset with `id`, or nullptr.
[[nodiscard]] const SceneObjectPreset* FindSceneObjectPreset(const std::string& id);

/// A component the Inspector's Add Component menu offers, with its defaults.
struct SceneComponentPreset
{
    std::string type;          ///< Component type, such as "Camera".
    std::string displayName;   ///< Menu text.
    std::string componentJson; ///< The component with default values.
};

/// Engine components a creator can add, in menu order.
[[nodiscard]] const std::vector<SceneComponentPreset>& BuiltinComponentPresets();

/// The name a creator sees for a component type, such as "Light" for
/// "DirectionalLight" or "Behavior" for "BehaviorAttachment". Types the
/// editor does not know get their words split: "SwingDoor" reads "Swing door".
[[nodiscard]] std::string ComponentDisplayName(std::string_view type);

/// The label a creator sees for one value of a component, such as
/// "Brightness" for a light's "intensity". Unknown keys get their words
/// split and a trailing "Id" dropped: "spawnPointId" reads "Spawn point".
[[nodiscard]] std::string ComponentFieldDisplayName(std::string_view type, std::string_view key);

} // namespace SagaEditor
