// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEngine/Math/Vec3d.h"

namespace SagaEngine::Math::Detail
{
using WideVector = Vec3d;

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
