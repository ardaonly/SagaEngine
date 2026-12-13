// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/Math/ClosestPoints.h"
#include "VectorProducts.h"

#include <algorithm>
#include <array>
#include <numeric>

namespace SagaEngine::Math
{
namespace
{
using Detail::CrossWide;
using Detail::DifferenceWide;
using Detail::DotWide;

std::optional<ClosestPair3> MakePair(Vec3d a, Vec3d b) noexcept
{
    const auto first = a.ToFloat();
    const auto second = b.ToFloat();
    if (!first || !second) return {};
    return ClosestPair3{*first, *second, DotWide(a - b, a - b)};
}
} // namespace

std::optional<ClosestPair3> ClosestPoints(Segment3 a, Segment3 b) noexcept
{
    if (!a.start.IsFinite() || !a.end.IsFinite() || !b.start.IsFinite() || !b.end.IsFinite())
        return {};

    const auto p = Vec3d::From(a.start), q = Vec3d::From(b.start);
    const auto u = DifferenceWide(a.end, a.start), v = DifferenceWide(b.end, b.start);
    // A cross product avoids subtracting two nearly equal squared dot products.
    const auto n = CrossWide(u, v);
    const double denom = DotWide(n, n);
    if (denom > 0)
    {
        const double s = DotWide(CrossWide(q - p, v), n) / denom;
        const double t = DotWide(CrossWide(q - p, u), n) / denom;
        // At an endpoint use the original coordinates in the boundary
        // projection below. Reconstructing p + u can lose a small endpoint.
        if (s > 0 && s < 1 && t > 0 && t < 1)
            return MakePair(p + u * s, q + v * t);
    }

    // Otherwise a minimum lies on the boundary of the parameter square.
    // This also covers collinear segments and one or two point inputs.
    const Segment<Vec3d> wideA{p, Vec3d::From(a.end)}, wideB{q, Vec3d::From(b.end)};
    Vec3d first = p, second = wideB.ClosestPoint(p);
    double best = DotWide(first - second, first - second);
    const auto consider = [&](Vec3d x, Vec3d y) {
        const double d2 = DotWide(x - y, x - y);
        if (d2 < best)
        {
            first = x;
            second = y;
            best = d2;
        }
    };
    consider(wideA.end, wideB.ClosestPoint(wideA.end));
    consider(wideA.ClosestPoint(q), q);
    consider(wideA.ClosestPoint(wideB.end), wideB.end);
    return MakePair(first, second);
}

std::optional<ClosestPair3> ClosestPoints(Segment3 segment, const Obb3& box) noexcept
{
    if (!segment.start.IsFinite() || !segment.end.IsFinite() || !box.IsValid()) return {};

    const auto offset = DifferenceWide(segment.start, box.centre);
    const auto edge = DifferenceWide(segment.end, segment.start);
    std::array<double, 3> origin{}, direction{};
    std::array<double, 8> cuts{0., 1.};
    int count = 2;
    double enter = 0, exit = 1;
    for (int i = 0; i < 3; ++i)
    {
        origin[i] = DotWide(offset, box.axes[i]);
        direction[i] = DotWide(edge, box.axes[i]);
        if (direction[i] == 0) continue;
        const double extent = box.halfExtents[i];
        const double a = (-extent - origin[i]) / direction[i];
        const double b = (extent - origin[i]) / direction[i];
        enter = std::max(enter, std::min(a, b));
        exit = std::min(exit, std::max(a, b));
        if (a > 0 && a < 1) cuts[count++] = a;
        if (b > 0 && b < 1) cuts[count++] = b;
    }
    // Parallel axes contribute a constant distance. When the other slabs
    // overlap, their common interval minimizes the distance, including for
    // segments piercing the solid. Choose its midpoint in either direction.
    double t = 1;
    if (enter <= exit)
        t = std::midpoint(enter, exit);
    else
    {
        std::sort(cuts.begin(), cuts.begin() + count);

        // Between face crossings the outside axes are fixed. Squared distance
        // is convex and piecewise quadratic. Stop at the first stationary point.
        for (int k = 1; k < count; ++k)
        {
            const double lo = cuts[k - 1], hi = cuts[k];
            if (lo == hi) continue;
            const double mid = std::midpoint(lo, hi);
            double linear = 0, quadratic = 0;
            for (int i = 0; i < 3; ++i)
            {
                const double x = origin[i] + direction[i] * mid;
                const double h = box.halfExtents[i];
                if (x >= -h && x <= h) continue;
                linear += direction[i] * (origin[i] - std::clamp(x, -h, h));
                quadratic += direction[i] * direction[i];
            }
            if (quadratic == 0) continue;
            const double root = -linear / quadratic;
            if (root < hi)
            {
                t = std::max(lo, root);
                break;
            }
        }
    }

    const auto point = Vec3d::From(segment.start) + edge * t;
    auto closest = point;
    for (int i = 0; i < 3; ++i)
    {
        const double x = origin[i] + direction[i] * t;
        const double h = box.halfExtents[i];
        closest = closest + Vec3d::From(box.axes[i]) * (std::clamp(x, -h, h) - x);
    }
    return MakePair(point, closest);
}
} // namespace SagaEngine::Math
