// SPDX-License-Identifier: MPL-2.0
#pragma once

namespace SagaEngine::Math::Detail
{
// Widen before multiplication so tiny or large finite float directions retain
// their orientation. Keep double intermediates private to the math module.
struct WideVector
{
    double x, y, z;
};

[[nodiscard]] constexpr WideVector DifferenceWide(const auto& a, const auto& b) noexcept
{
    return {double(a.x) - b.x, double(a.y) - b.y, double(a.z) - b.z};
}

[[nodiscard]] constexpr double DotWide(const auto& a, const auto& b) noexcept
{
    return double(a.x) * b.x + double(a.y) * b.y + double(a.z) * b.z;
}

[[nodiscard]] constexpr WideVector CrossWide(const auto& a, const auto& b) noexcept
{
    return {double(a.y) * b.z - double(a.z) * b.y,
            double(a.z) * b.x - double(a.x) * b.z,
            double(a.x) * b.y - double(a.y) * b.x};
}
} // namespace SagaEngine::Math::Detail
