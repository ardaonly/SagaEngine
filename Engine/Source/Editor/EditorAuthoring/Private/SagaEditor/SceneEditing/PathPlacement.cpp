// SPDX-License-Identifier: MPL-2.0
#include "SagaEditor/SceneEditing/PathPlacement.h"
#include "SagaEngine/Math/Spline3.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace SagaEditor
{
namespace
{
using SagaEngine::Math::Spline3;
using SagaEngine::Math::Vec3;

PathSettings::Point Coordinates(Vec3 v) { return {v.x, v.y, v.z}; }

PathLayout Refuse(std::string message)
{
    PathLayout result;
    result.error = std::move(message);
    return result;
}
}

PathLayout PathPlacement::Preview(const PathSettings& settings) const
{
    if (!Error().empty()) return Refuse(Error());
    if (!std::isfinite(settings.spacing) || settings.spacing <= 0)
        return Refuse("Spacing must be positive.");
    if (settings.offsets.size() > MaxOffsets) return Refuse("Too many path points.");

    std::vector<Vec3> knots(1);
    for (const auto& offset : settings.offsets)
    {
        for (double value : offset)
            if (!std::isfinite(value) || std::abs(value) > 1000000)
                return Refuse("Each offset must be within one million units of the start.");
        knots.emplace_back(static_cast<float>(offset[0]), static_cast<float>(offset[1]),
                           Is2D() ? 0.f : static_cast<float>(offset[2]));
    }
    const auto spline = Spline3::FromCatmullRom(knots, settings.closed);
    if (!spline) return Refuse(settings.closed ? "A loop needs three distinct points."
                                               : "Move a point away from the start.");
    PathLayout result;
    result.length = spline->Length();
    const double ratio = result.length / settings.spacing;
    const auto limit = MaxEntities / ObjectsPerCopy();
    if (!std::isfinite(ratio) || ratio > static_cast<double>(limit) + 2)
        return Refuse("Too many objects. Increase spacing.");

    // Fit uses the nearest number of equal intervals. An open end is included;
    // a loop always omits the source at the seam.
    const double intervals = settings.fit
        ? std::max(settings.closed ? 2.0 : 1.0, std::round(ratio))
        : std::floor(ratio + 1e-7 * std::max(1.0, ratio));
    result.step = settings.fit ? result.length / intervals : settings.spacing;
    const auto& base = *Source().transform;
    for (std::size_t i = 1; i <= static_cast<std::size_t>(intervals); ++i)
    {
        const auto distance = static_cast<double>(i) * result.step;
        if (settings.closed && distance >= result.length * (1.0 - 1e-7)) break;
        if (result.copies.size() >= limit) return Refuse("Too many objects. Increase spacing.");
        const auto sample = spline->SampleAtDistance(std::min(distance, result.length));
        if (!sample || !sample->position.IsFinite()) return Refuse("Invalid placement on this path.");
        auto copy = base;
        copy.position = Coordinates(sample->position);
        if (settings.follow)
        {
            // The planar heading is local +X. A 3D look rotation would tilt a sprite.
            const auto q = Is2D()
                ? SagaEngine::Math::Quat::FromAxisAngle(Vec3::Back(),
                    std::atan2(sample->tangent.y, sample->tangent.x))
                : sample->Rotation();
            copy.rotation = {q.x, q.y, q.z, q.w};
            for (auto v : copy.rotation)
                if (!std::isfinite(v)) return Refuse("Cannot orient a copy on this path.");
        }
        result.copies.push_back(copy);
    }
    const auto steps = std::clamp<std::size_t>(spline->SegmentCount() * 12, 24, 512);
    for (std::size_t i = 0; i <= steps; ++i)
    {
        const auto point = spline->SampleAtDistance(result.length * static_cast<double>(i) / steps);
        if (!point || !point->position.IsFinite()) return Refuse("Invalid path.");
        result.guide.push_back(Coordinates(point->position));
    }
    if (result.copies.empty()) result.error = "Reduce spacing or turn on Fit.";
    return result;
}

std::optional<std::string> PathPlacement::Commit(SceneDocument& scene, UndoRedoStack& journal,
    const PathSettings& settings, std::string& error) const
{
    const auto layout = Preview(settings);
    error = layout.error;
    if (!error.empty()) return {};
    return CommitCopies(scene, journal, layout.copies, " Path", error);
}
}
