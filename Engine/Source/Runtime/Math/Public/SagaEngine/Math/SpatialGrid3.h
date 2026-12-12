// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEngine/Math/Vec3d.h"
#include <cmath>
#include <compare>
#include <cstdint>
#include <optional>

namespace SagaEngine::Math
{
struct GridCell3
{
    std::int64_t x{}, y{}, z{};
    auto operator<=>(const GridCell3&) const = default;
};

/// Half-open cells anchored at zero. The quotient can round up to an
/// integer just before a boundary. Recover the remainder before narrowing.
[[nodiscard]] inline std::optional<std::int64_t> GridAxisAt(double value, double width) noexcept
{
    if (!std::isfinite(value) || !std::isfinite(width) || width <= 0) return {};
    const double q = std::trunc(value / width);
    if (q < -0x1p63 || q > 0x1p63) return {};
    const double remainder = std::fma(-q, width, value);
    if (!std::isfinite(remainder)) return {};
    // Above 2^53 the rounded quotient can skip several integers.
    if (std::abs(q) < 0x1p52)
        return static_cast<std::int64_t>(q) - (remainder < 0 ? 1 : 0);
    const double adjustment = std::floor(remainder / width);
    if (q == 0x1p63)
    {
        if (adjustment >= 0) return {};
        return std::numeric_limits<std::int64_t>::max() + (static_cast<std::int64_t>(adjustment) + 1);
    }
    if (q == -0x1p63 && adjustment < 0) return {};
    return static_cast<std::int64_t>(q) + static_cast<std::int64_t>(adjustment);
}

/// Global index in a subdivided grid. Avoid rounding width/count before
/// scaling distant coordinates. Restrict the index to consecutive doubles.
[[nodiscard]] inline std::optional<std::int64_t> SubcellAt(
    double value, double width, std::uint32_t count) noexcept
{
    if (count == 0) return {};
    const double scaled = value * count;
    const auto estimate = GridAxisAt(scaled, width);
    if (!estimate || *estimate <= -(std::int64_t{1} << 52) ||
        *estimate >= (std::int64_t{1} << 52)) return {};
    // The rounded numerator can land exactly on the adjacent boundary.
    const double error = std::fma(value, double(count), -scaled);
    const auto offset = [&](std::int64_t index) {
        return std::fma(-double(index), width, scaled) + error;
    };
    if (offset(*estimate) < 0) return *estimate - 1;
    if (offset(*estimate + 1) >= 0) return *estimate + 1;
    return estimate;
}

[[nodiscard]] inline std::optional<GridCell3> WorldCellAt(Vec3d point, double width) noexcept
{
    const auto x = GridAxisAt(point.x, width);
    const auto y = GridAxisAt(point.y, width);
    const auto z = GridAxisAt(point.z, width);
    if (!x || !y || !z) return {};
    return GridCell3{*x, *y, *z};
}

[[nodiscard]] inline std::optional<GridCell3> CellAt(Vec3 point, float width) noexcept
{
    return WorldCellAt(Vec3d::From(point), width);
}

class WeightedCentroid3
{
public:
    // Invalid samples leave the accumulator unchanged.
    bool Add(Vec3 point, float weight = 1) noexcept
    {
        if (!point.IsFinite() || !(weight > 0) || !std::isfinite(weight)) return false;
        m_x += double(point.x) * weight;
        m_y += double(point.y) * weight;
        m_z += double(point.z) * weight;
        m_weight += weight;
        return true;
    }

    [[nodiscard]] double Weight() const noexcept { return m_weight; }
    [[nodiscard]] std::optional<Vec3> Centre() const noexcept
    {
        if (!m_weight) return {};
        return Vec3{float(m_x / m_weight), float(m_y / m_weight), float(m_z / m_weight)};
    }

private:
    double m_x{}, m_y{}, m_z{}, m_weight{};
};
} // namespace SagaEngine::Math
