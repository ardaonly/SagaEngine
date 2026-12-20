// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEditor/SceneEditing/PropPlacement.h"

#include <cstdint>

namespace SagaEditor
{
struct ScatterSettings
{
    // Relative to the source pivot. The second coordinate (depth, offsetZ)
    // measures parent-local Y in a 2D scene, Z in a 3D scene.
    double width = 30, depth = 30;
    double offsetX = 0, offsetZ = 0;
    double minDistance = 2;
    double minScale = 0.8, maxScale = 1.2;
    double yawDegrees = 180;
    std::size_t count = 40;
    std::uint32_t seed = 42;
    bool ellipse = true;
    bool groves = false;
    bool avoidMeshes = true;
    bool allowFewer = false;
};

struct ScatterPoint { double x, z; };

struct ScatterLayout
{
    std::vector<SceneTransformReadModel> copies;
    std::vector<ScatterPoint> nearby;
    std::size_t attempts = 0;
    std::string error;
};

class ScatterPlacement final : public PropPlacement
{
public:
    ScatterPlacement(const SceneDocument& scene, std::string_view sourceId);
    [[nodiscard]] ScatterLayout Preview(const ScatterSettings& settings) const;
    [[nodiscard]] std::optional<std::string> Commit(SceneDocument& scene, UndoRedoStack& journal,
        const ScatterSettings& settings, std::string& error) const;

private:
    std::vector<ScatterPoint> meshes_;
    std::string obstacleError_;
};
}
