// SPDX-License-Identifier: MPL-2.0
/// @file SceneObjectPresets.cpp
/// @brief The built-in ready-made scene objects.

#include "SagaEditor/SceneEditing/SceneObjectPresets.h"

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

const SceneObjectPreset* FindSceneObjectPreset(const std::string& id)
{
    for (const auto& preset : BuiltinSceneObjectPresets())
        if (preset.id == id) return &preset;
    return nullptr;
}

} // namespace SagaEditor
