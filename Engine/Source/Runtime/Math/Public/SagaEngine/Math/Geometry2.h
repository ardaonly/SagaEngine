// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEngine/Math/Segment.h"
#include <algorithm>

namespace SagaEngine::Math
{
struct Vec2
{
    float x{}, y{};
    [[nodiscard]] constexpr Vec2 operator+(Vec2 b) const noexcept { return {x + b.x, y + b.y}; }
    [[nodiscard]] constexpr Vec2 operator-(Vec2 b) const noexcept { return {x - b.x, y - b.y}; }
    [[nodiscard]] constexpr Vec2 operator*(float t) const noexcept { return {x * t, y * t}; }
    [[nodiscard]] constexpr float Dot(Vec2 b) const noexcept { return x * b.x + y * b.y; }
};
using Segment2 = Segment<Vec2>;

struct Rect2
{
    Vec2 min, max;
    /// Accept either drag direction.
    [[nodiscard]] static constexpr Rect2 FromCorners(Vec2 a, Vec2 b) noexcept
    {
        return {{std::min(a.x,b.x), std::min(a.y,b.y)}, {std::max(a.x,b.x), std::max(a.y,b.y)}};
    }
    [[nodiscard]] constexpr bool Contains(Vec2 p) const noexcept
    {
        return p.x >= min.x && p.x <= max.x && p.y >= min.y && p.y <= max.y;
    }
    [[nodiscard]] constexpr bool Intersects(Rect2 b) const noexcept
    {
        return min.x <= b.max.x && b.min.x <= max.x && min.y <= b.max.y && b.min.y <= max.y;
    }
};
} // namespace SagaEngine::Math
