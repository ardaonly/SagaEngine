// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEngine/Math/Vec3.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <type_traits>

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
        if (t == 1.f) return p3;
        const Vec3 a = p0.Lerp(p1,t), b = p1.Lerp(p2,t), c = p2.Lerp(p3,t);
        return a.Lerp(b,t).Lerp(b.Lerp(c,t),t);
    }
    [[nodiscard]] constexpr Vec3 Tangent(float t) const noexcept
    {
        if (t == 1.f) return (p3-p2) * 3.f;
        return (p1-p0).Lerp(p2-p1,t).Lerp((p2-p1).Lerp(p3-p2,t),t) * 3.f;
    }
    /// Second derivative with respect to the curve parameter, not distance.
    [[nodiscard]] constexpr Vec3 SecondDerivative(float t) const noexcept
    {
        const Vec3 a = p1-p0, b = p2-p1, c = p3-p2;
        return (t == 1.f ? c-b : (b-a).Lerp(c-b, t)) * 6.f;
    }

    /// Inverse radius of curvature, or zero for a stationary tangent.
    [[nodiscard]] double Curvature(float t) const noexcept;

    /// Integral of speed over a subinterval of [0,1]. A reversed interval
    /// has the same length. Both limits must be finite.
    [[nodiscard]] double ArcLength(double start = 0, double end = 1) const noexcept;
};

/// Cache length at fixed knots once per edit. Invert within one knot interval
/// using safeguarded Newton steps, including curves with non-uniform speed.
template<std::size_t Steps = 64, class Distance = float>
class CurveDistanceTable
{
    static_assert(Steps > 0 && std::is_floating_point_v<Distance>);
    CubicCurve3 curve_;
    std::array<Distance, Steps + 1> lengths_{};

public:
    explicit CurveDistanceTable(const CubicCurve3& curve) noexcept : curve_(curve)
    {
        double total = 0;
        for (std::size_t i = 1; i <= Steps; ++i)
        {
            total += curve.ArcLength(double(i-1)/Steps, double(i)/Steps);
            lengths_[i] = Distance(total);
        }
    }

    [[nodiscard]] const CubicCurve3& Curve() const noexcept { return curve_; }
    [[nodiscard]] Distance Length() const noexcept { return lengths_.back(); }

    [[nodiscard]] Distance DistanceAtParameter(float t) const noexcept
    {
        if (!(t > 0)) return 0;
        if (t >= 1) return Length();
        const auto i = std::size_t(double(t) * Steps);
        return std::min(lengths_[i+1], Distance(lengths_[i] + curve_.ArcLength(double(i)/Steps, t)));
    }

    [[nodiscard]] float ParameterAtDistance(Distance distance) const noexcept
    {
        if (!(distance > 0) || Length() == 0) return 0;
        if (distance >= Length()) return 1;
        const auto next = std::upper_bound(lengths_.begin(), lengths_.end(), distance);
        const auto i = std::size_t(next - lengths_.begin() - 1);
        const double base = double(i)/Steps;
        double lo = base, hi = double(i+1)/Steps;
        const double target = double(distance) - lengths_[i];
        const double width = double(*next) - lengths_[i];
        if (target == 0) return float(base);
        double t = lo + (hi-lo) * (target/width);
        for (int step = 0; step < 24; ++step)
        {
            const double error = curve_.ArcLength(base, t) - target;
            if (std::abs(error) <= 1.e-8 * std::min(target, width-target)) break;
            if (error > 0) hi = t;
            else lo = t;
            const double speed = curve_.Tangent(float(t)).Length();
            const double candidate = speed > 0 ? t - error/speed : lo;
            t = candidate > lo && candidate < hi ? candidate : (lo+hi)*0.5;
            if (float(lo) == float(hi)) break;
        }
        return float(t);
    }
};
} // namespace SagaEngine::Math
