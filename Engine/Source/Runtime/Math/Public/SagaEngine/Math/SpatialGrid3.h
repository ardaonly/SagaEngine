// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEngine/Math/Vec3.h"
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

// Half-open cells anchored at the origin. Reject out-of-range conversions.
[[nodiscard]] inline std::optional<GridCell3> CellAt(Vec3 point, float width) noexcept
{
    if (!point.IsFinite() || !std::isfinite(width) || width <= 0) return {};
    GridCell3 cell;
    const auto axis = [width](float value, std::int64_t& result) {
        const double scaled = std::floor(double(value) / width);
        if (scaled < -0x1p63 || scaled >= 0x1p63) return false;
        result = static_cast<std::int64_t>(scaled);
        return true;
    };
    if (!axis(point.x, cell.x) || !axis(point.y, cell.y) || !axis(point.z, cell.z)) return {};
    return cell;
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
