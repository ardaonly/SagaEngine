// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEditor/SceneEditing/ScatterPlacement.h"
#include "SagaEngine/Math/SpatialGrid3.h"

#include <cmath>
#include <map>
#include <random>

namespace SagaEditor::PlacementDetail
{
using SagaEngine::Math::GridAxisAt;
using SagaEngine::Math::GridCell3;

inline double Unit(std::mt19937& engine)
{
    // Consume exactly one 32-bit value, independent of the STL's distribution implementation.
    return static_cast<double>(engine()) * (1.0 / 4294967296.0);
}

inline bool Within(double x, double low, double high)
{
    return std::isfinite(x) && x >= low && x <= high;
}

class PivotGrid
{
public:
    explicit PivotGrid(double gap) : gap_(gap) {}

    void Add(ScatterPoint point) { cells_[Cell(point)].push_back(point); }

    bool Near(ScatterPoint point) const
    {
        const auto cell = Cell(point);
        for (int z = -1; z <= 1; ++z)
            for (int x = -1; x <= 1; ++x)
            {
                const auto it = cells_.find({cell.x + x, 0, cell.z + z});
                if (it == cells_.end()) continue;
                for (const auto other : it->second)
                {
                    const auto dx = other.x - point.x, dz = other.z - point.z;
                    if (dx * dx + dz * dz < gap_ * gap_) return true;
                }
            }
        return false;
    }

private:
    GridCell3 Cell(ScatterPoint point) const
    {
        // Callers bound coordinates to 1e9 and spacing to at least 0.01.
        return {*GridAxisAt(point.x, gap_), 0, *GridAxisAt(point.z, gap_)};
    }
    double gap_;
    std::map<GridCell3, std::vector<ScatterPoint>> cells_;
};
}
