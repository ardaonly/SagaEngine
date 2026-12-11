// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEngine/Math/Vec3.h"
#include <algorithm>
#include <array>

namespace SagaEngine::Math
{
struct CubicCurve3
{
    Vec3 p0, p1, p2, p3; // Bezier controls, parameter in [0, 1].

    [[nodiscard]] static constexpr CubicCurve3 FromHermite(Vec3 start, Vec3 startTangent,
                                                           Vec3 end, Vec3 endTangent) noexcept
    {
        return {start, start + startTangent / 3.f, end - endTangent / 3.f, end};
    }
    [[nodiscard]] constexpr Vec3 Position(float t) const noexcept
    {
        const Vec3 a = p0.Lerp(p1,t), b = p1.Lerp(p2,t), c = p2.Lerp(p3,t);
        return a.Lerp(b,t).Lerp(b.Lerp(c,t),t);
    }
    [[nodiscard]] constexpr Vec3 Tangent(float t) const noexcept
    {
        return (p1-p0).Lerp(p2-p1,t).Lerp((p2-p1).Lerp(p3-p2,t),t) * 3.f;
    }
};

/// Sample once per curve edit. Chord lengths approximate distance along the curve.
template<std::size_t Steps = 64>
class CurveDistanceTable
{
    static_assert(Steps > 0);
    std::array<float, Steps + 1> lengths_{};
public:
    explicit CurveDistanceTable(const CubicCurve3& curve) noexcept
    {
        Vec3 previous = curve.p0;
        for (std::size_t i = 1; i <= Steps; ++i)
        {
            const auto point = curve.Position(float(i) / float(Steps));
            lengths_[i] = lengths_[i-1] + point.DistanceTo(previous);
            previous = point;
        }
    }
    [[nodiscard]] float Length() const noexcept { return lengths_.back(); }
    [[nodiscard]] float ParameterAtDistance(float distance) const noexcept
    {
        if (!(distance > 0) || Length() == 0) return 0;
        if (distance >= Length()) return 1;
        const auto next = std::upper_bound(lengths_.begin(), lengths_.end(), distance);
        const float fraction = (distance - next[-1]) / (*next - next[-1]);
        return (float(next - lengths_.begin() - 1) + fraction) / float(Steps);
    }
};
} // namespace SagaEngine::Math
