// SPDX-License-Identifier: MPL-2.0
#pragma once

#include <algorithm>

namespace SagaEngine::Math
{
template<class Vector>
struct Segment
{
    Vector start, end;
    [[nodiscard]] constexpr Vector ClosestPoint(Vector point) const noexcept
    {
        const auto edge = end - start;
        const float squared = edge.Dot(edge);
        if (squared == 0) return start;
        return start + edge * std::clamp((point - start).Dot(edge) / squared, 0.f, 1.f);
    }
};
} // namespace SagaEngine::Math
