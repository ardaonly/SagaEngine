// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEditor/SceneEditing/PropPlacement.h"

#include <array>
#include <cstddef>
#include <string>
#include <vector>

namespace SagaEditor
{
struct PathSettings
{
    // The source is knot zero. Every further knot is an offset in its parent's axes.
    using Point = std::array<double, 3>;
    std::vector<Point> offsets{{20, 0, 0}};
    double spacing = 5.0;
    bool closed = false;
    bool fit = false;
    bool follow = false;
};

struct PathLayout
{
    double length = 0;
    double step = 0;
    std::vector<PathSettings::Point> guide;
    std::vector<SceneTransformReadModel> copies;
    std::string error;
};

class PathPlacement final : public PropPlacement
{
public:
    static constexpr std::size_t MaxOffsets = 128;
    PathPlacement(const SceneDocument& scene, std::string_view sourceId)
        : PropPlacement(scene, sourceId) {}
    [[nodiscard]] PathLayout Preview(const PathSettings& settings) const;
    [[nodiscard]] std::optional<std::string> Commit(SceneDocument& scene, UndoRedoStack& journal,
        const PathSettings& settings, std::string& error) const;
};
}
