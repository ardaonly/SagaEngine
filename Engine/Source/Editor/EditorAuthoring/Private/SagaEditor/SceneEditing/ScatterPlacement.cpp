// SPDX-License-Identifier: MPL-2.0
#include "SagaEditor/SceneEditing/ScatterPlacement.h"
#include "SagaEditor/Viewport/EditorRenderSceneSnapshot.h"
#include "SagaEngine/Math/MathConstants.h"
#include "SagaEngine/Math/Noise.h"
#include "SagaEngine/Math/SpatialGrid3.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <random>
#include <utility>

namespace SagaEditor
{
using SagaEngine::Math::AffineTransform;
using SagaEngine::Math::DegreesToRadians;
using SagaEngine::Math::GridAxisAt;
using SagaEngine::Math::GridCell3;
using SagaEngine::Math::Noise;
using SagaEngine::Math::Quat;
using SagaEngine::Math::Vec3;

namespace
{

double Unit(std::mt19937& engine)
{
    // Consume exactly one 32-bit value, independent of the STL's distribution implementation.
    return static_cast<double>(engine()) * (1.0 / 4294967296.0);
}

bool Within(double x, double low, double high)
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
        // Only validated points inside the expanded region reach the grid.
        return {*GridAxisAt(point.x, gap_), 0, *GridAxisAt(point.z, gap_)};
    }
    double gap_;
    std::map<GridCell3, std::vector<ScatterPoint>> cells_;
};

ScatterLayout Refused(std::string reason)
{
    ScatterLayout result;
    result.error = std::move(reason);
    return result;
}
}

ScatterPlacement::ScatterPlacement(const SceneDocument& scene, std::string_view sourceId)
    : PropPlacement(scene, sourceId)
{
    if (!Error().empty()) return;
    AffineTransform parent{};
    if (Source().parentEntityId)
        parent = SceneEntityWorldTransform(scene, *Source().parentEntityId);
    const auto inverse = parent.TryInverse();
    if (!inverse)
    {
        obstacleError_ = "Cannot check mesh positions under a singular parent transform.";
        return;
    }
    // Resolve nested objects once per dialog, including previous placement groups.
    const auto view = BuildEditorRenderSceneSnapshot(scene);
    if (!view.Succeeded())
    {
        obstacleError_ = "Could not read all scene meshes. Check scene diagnostics.";
        return;
    }
    const auto& anchor = Source().transform->position;
    meshes_.reserve(view.snapshot.entities.size());
    for (const auto& mesh : view.snapshot.entities)
    {
        if (mesh.sceneEntityId == sourceId) continue;
        const auto local = inverse->TransformPoint(mesh.worldTransform.position);
        if (!local.IsFinite())
        {
            obstacleError_ = "A mesh has an invalid position.";
            return;
        }
        meshes_.push_back({local.x - anchor[0], local.z - anchor[2]});
    }
    std::sort(meshes_.begin(), meshes_.end(),
        [](ScatterPoint a, ScatterPoint b) { return a.x < b.x; });
}

ScatterLayout ScatterPlacement::Preview(const ScatterSettings& s) const
{
    if (!Error().empty()) return Refused(Error());
    if (s.avoidMeshes && !obstacleError_.empty()) return Refused(obstacleError_);
    if (!s.count || s.count > MaxEntities / ObjectsPerCopy())
        return Refused("Choose fewer copies. The limit includes children.");
    if (!Within(s.width, 0.01, 100000) || !Within(s.depth, 0.01, 100000) ||
        !Within(s.offsetX, -100000, 100000) || !Within(s.offsetZ, -100000, 100000) ||
        !Within(s.minDistance, 0.01, 100000))
        return Refused("Check area dimensions and minimum spacing.");
    if (!Within(s.minScale, 0.01, 100) || !Within(s.maxScale, s.minScale, 100) ||
        !Within(s.yawDegrees, 0, 180))
        return Refused("Check rotation and scale. Minimum scale must not exceed maximum.");

    ScatterLayout result;
    PivotGrid grid(s.minDistance);
    grid.Add({0, 0});
    if (s.avoidMeshes)
    {
        const double rx = s.width * 0.5 + s.minDistance;
        const double rz = s.depth * 0.5 + s.minDistance;
        auto it = std::lower_bound(meshes_.begin(), meshes_.end(), s.offsetX - rx,
            [](ScatterPoint a, double left) { return a.x < left; });
        for (; it != meshes_.end() && it->x <= s.offsetX + rx; ++it)
        {
            if (std::abs(it->z - s.offsetZ) > rz) continue;
            grid.Add(*it);
            result.nearby.push_back(*it);
        }
    }

    const auto& source = *Source().transform;
    const auto& r = source.rotation;
    const Quat orientation{static_cast<float>(r[0]), static_cast<float>(r[1]),
                           static_cast<float>(r[2]), static_cast<float>(r[3])};
    if (!std::isfinite(orientation.NormSq()) || orientation.NormSq() < 1e-12f)
        return Refused("The source rotation is invalid.");

    // Style changes must not affect positions or the acceptance sequence.
    std::mt19937 points(s.seed);
    std::mt19937 style(s.seed ^ 0x9e3779b9u);
    const Noise density{s.seed};
    const auto budget = std::max<std::size_t>(256, s.count * 32);
    result.copies.reserve(s.count);
    while (result.copies.size() < s.count && result.attempts < budget)
    {
        ++result.attempts;
        const double u = 2 * Unit(points) - 1;
        const double v = 2 * Unit(points) - 1;
        if (s.ellipse && u * u + v * v > 1) continue;
        if (s.groves && density.Simplex(u * 2, v * 2) < -0.05) continue;
        const ScatterPoint p{s.offsetX + u * s.width * 0.5, s.offsetZ + v * s.depth * 0.5};
        if (grid.Near(p)) continue;
        grid.Add(p);

        auto copy = source;
        copy.position = {p.x, 0, p.z};
        const auto factor = s.minScale + Unit(style) * (s.maxScale - s.minScale);
        for (auto& axis : copy.scale)
        {
            axis *= factor;
            if (!std::isfinite(axis)) return Refused("Scale overflow.");
        }
        const auto yaw = static_cast<float>((2 * Unit(style) - 1) * s.yawDegrees);
        if (s.yawDegrees > 0)
        {
            const auto q = (Quat::FromAxisAngle(Vec3::Up(), DegreesToRadians(yaw)) * orientation).Normalized();
            copy.rotation = {q.x, q.y, q.z, q.w};
        }
        result.copies.push_back(copy);
    }
    if (result.copies.empty()) result.error = "No free pivots found. Enlarge the area or reduce spacing.";
    else if (result.copies.size() < s.count && !s.allowFewer)
        result.error = "Target not reached. Change the settings or allow fewer copies.";
    return result;
}

std::optional<std::string> ScatterPlacement::Commit(SceneDocument& scene, UndoRedoStack& journal,
    const ScatterSettings& settings, std::string& error) const
{
    const auto layout = Preview(settings);
    error = layout.error;
    if (!error.empty()) return {};
    return CommitCopies(scene, journal, layout.copies, " Scatter", error);
}
}
