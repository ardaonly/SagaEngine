// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEngine/Math/Vec3.h"
#include <cmath>
#include <limits>
#include <optional>

namespace SagaEngine::Math
{
/// Absolute position or displacement in metres. Keep precision until after
/// subtracting the local origin. Never widen an already rounded absolute float.
struct Vec3d
{
    double x{}, y{}, z{};

    [[nodiscard]] static constexpr Vec3d From(Vec3 v) noexcept { return {v.x, v.y, v.z}; }
    [[nodiscard]] bool IsFinite() const noexcept
    {
        return std::isfinite(x) && std::isfinite(y) && std::isfinite(z);
    }
    [[nodiscard]] constexpr bool operator==(const Vec3d&) const noexcept = default;
    [[nodiscard]] constexpr Vec3d operator+(Vec3d b) const noexcept { return {x+b.x, y+b.y, z+b.z}; }
    [[nodiscard]] constexpr Vec3d operator-(Vec3d b) const noexcept { return {x-b.x, y-b.y, z-b.z}; }
    [[nodiscard]] constexpr Vec3d operator*(double s) const noexcept { return {x*s, y*s, z*s}; }

    [[nodiscard]] double Length() const noexcept { return std::hypot(x, y, z); }
    [[nodiscard]] double DistanceTo(Vec3d b) const noexcept { return (*this-b).Length(); }

    /// Checked range conversion. Finite values are rounded to float precision.
    [[nodiscard]] std::optional<Vec3> ToFloat() const noexcept
    {
        constexpr double limit = std::numeric_limits<float>::max();
        if (!IsFinite() || std::abs(x) > limit || std::abs(y) > limit || std::abs(z) > limit)
            return {};
        return Vec3{float(x), float(y), float(z)};
    }
};
} // namespace SagaEngine::Math
