// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEditor/Gizmos/GizmoSnapping.h"

#include <cmath>
#include <cstddef>

namespace SagaEditor::GizmoDetail
{
using SagaEngine::Math::Vec3;

inline bool ValidStep(double step) noexcept
{
    return step > 0.0 && std::isfinite(step);
}

inline double Snap(double value, double step) noexcept
{
    return std::round(value / step) * step;
}

inline Vec3 ConstrainDelta(Vec3 delta, const std::array<bool, 3>& movable) noexcept
{
    for (int i = 0; i < 3; ++i)
        if (!movable[i]) delta[i] = 0.0f;
    return delta;
}

struct PickedCorner
{
    std::uint32_t index;
    Vec3 position;
};

inline std::optional<std::array<PickedCorner, 3>> WorldCorners(
    const GizmoVertexSource& source, std::size_t triangleIndex) noexcept
{
    const auto indices = source.indices;
    if (indices.size() % 3 != 0 || triangleIndex >= indices.size() / 3)
        return std::nullopt;
    const auto face = indices.subspan(triangleIndex * 3, 3);
    if (face[0] == face[1] || face[0] == face[2] || face[1] == face[2])
        return std::nullopt;
    std::array<PickedCorner, 3> result{};
    for (std::size_t i = 0; i < result.size(); ++i)
    {
        const auto index = face[i];
        if (index >= source.positions.size()) return std::nullopt;
        const auto point = source.world.TransformPoint(source.positions[index]);
        if (!point.IsFinite()) return std::nullopt;
        result[i] = {index, point};
    }
    return result;
}

inline std::optional<Vec3> UnitDirection(double x, double y, double z) noexcept
{
    const double length = std::hypot(x, y, z);
    if (!std::isfinite(length) || length == 0.0) return std::nullopt;
    return Vec3{static_cast<float>(x / length), static_cast<float>(y / length),
                static_cast<float>(z / length)};
}
} // namespace SagaEditor::GizmoDetail
