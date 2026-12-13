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
        // Project from the nearer endpoint. In particular, avoid forming
        // start + (end - start) when the two endpoints differ greatly in scale.
        double fromStart = 0, fromEnd = 0;
        const auto project = [&](double a, double b, double p) {
            fromStart += (p - a) * (b - a);
            fromEnd   += (p - b) * (a - b);
        };
        project(start.x, end.x, point.x);
        project(start.y, end.y, point.y);
        if constexpr (requires { point.z; }) project(start.z, end.z, point.z);
        if (fromStart <= 0) return start;
        if (fromEnd <= 0) return end;
        const double t = std::min(fromStart, fromEnd) / (fromStart + fromEnd);
        const auto mix = [&](double a, double b) {
            using Scalar = decltype(point.x);
            return static_cast<Scalar>(fromStart <= fromEnd ? a + (b-a)*t : b + (a-b)*t);
        };
        Vector result = start;
        result.x = mix(start.x,end.x);
        result.y = mix(start.y,end.y);
        if constexpr (requires { point.z; }) result.z = mix(start.z,end.z);
        return result;
    }
};
} // namespace SagaEngine::Math
