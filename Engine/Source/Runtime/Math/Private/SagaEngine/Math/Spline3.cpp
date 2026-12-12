// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/Math/Spline3.h"
#include "VectorProducts.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace SagaEngine::Math
{
namespace
{
using Detail::DotWide;
using Detail::WideVector;

WideVector AddScaled(WideVector a, WideVector b, double scale) noexcept
{
    return {a.x + scale*b.x, a.y + scale*b.y, a.z + scale*b.z};
}

/// B(t) = p0 + a*t + b*t^2 + c*t^3. Widen before subtracting coordinates.
struct Polynomial
{
    WideVector a, b, c;

    explicit Polynomial(const CubicCurve3& curve) noexcept
    {
        const auto u = Detail::DifferenceWide(curve.p1, curve.p0);
        const auto v = Detail::DifferenceWide(curve.p2, curve.p1);
        const auto w = Detail::DifferenceWide(curve.p3, curve.p2);
        a = AddScaled({}, u, 3);
        b = AddScaled({}, Detail::DifferenceWide(v, u), 3);
        c = AddScaled(AddScaled(u, v, -2), w, 1);
    }

    WideVector Velocity(double t) const noexcept
    {
        return AddScaled(AddScaled(a, b, 2*t), c, 3*t*t);
    }

    double Speed(double t) const noexcept
    {
        const auto v = Velocity(t);
        return std::sqrt(DotWide(v, v));
    }

    // Compare three- and five-point Gauss-Legendre rules. Split locally at
    // tight bends or reversals, where endpoint chords underestimate travel.
    double Integrate(double lo, double hi, int depth = 0) const noexcept
    {
        const double mid = (lo+hi)*0.5, half = (hi-lo)*0.5;
        const auto pair = [&](double x) { return Speed(mid-half*x) + Speed(mid+half*x); };
        const double centre = Speed(mid);
        const double coarse = (8*centre + 5*pair(0.7745966692414834))/9;
        const double fine = 0.5688888888888889*centre +
                            0.4786286704993665*pair(0.5384693101056831) +
                            0.2369268850561891*pair(0.9061798459386640);
        if (depth >= 16 || !std::isfinite(fine)) return half*fine;
        if (std::abs(fine-coarse) <= 1.e-7*fine)
        {
            // Both rules can miss the same reversal near an endpoint.
            // Subdivide if the quadratic velocity control vectors oppose
            // one another, even when both estimates agree.
            const auto first = Velocity(lo), last = Velocity(hi);
            const auto centreControl = AddScaled(AddScaled({}, Velocity(mid), 2),
                                                 AddScaled(first, last, 1), -0.5);
            if (DotWide(first, last) >= 0 && DotWide(first, centreControl) >= 0 &&
                DotWide(last, centreControl) >= 0) return half*fine;
        }
        return Integrate(lo, mid, depth+1) + Integrate(mid, hi, depth+1);
    }
};

using Coefficients = std::array<double, 6>;
using Roots = std::array<double, 5>;

// Recursively partition [0,1] at roots of the derivative. Each remaining
// interval is monotone, so sign changes isolate all its interior crossings.
int UnitRoots(const Coefficients& p, int degree, Roots& roots) noexcept
{
    while (degree && p[degree] == 0) --degree;
    if (!degree) return 0;
    if (degree == 1)
    {
        const double t = -p[0]/p[1];
        if (!(t > 0 && t < 1)) return 0;
        roots[0] = t;
        return 1;
    }
    Coefficients derivative{};
    for (int i = 1; i <= degree; ++i) derivative[i-1] = i*p[i];
    Roots cuts{};
    const int count = UnitRoots(derivative, degree-1, cuts);
    const auto eval = [&](double t) {
        double y = p[degree];
        for (int i = degree-1; i >= 0; --i) y = y*t + p[i];
        return y;
    };
    int found = 0;
    double left = 0, fl = p[0];
    for (int i = 0; i <= count; ++i)
    {
        const double right = i == count ? 1 : cuts[i];
        const double fr = eval(right);
        if (fl != 0 && fr != 0 && (fl < 0) != (fr < 0))
        {
            double lo = left, hi = right;
            for (int j = 0; j < 48; ++j)
            {
                const double mid = (lo+hi)*0.5, fm = eval(mid);
                if (fm == 0) { lo = hi = mid; break; }
                if ((fm < 0) == (fl < 0)) lo = mid;
                else hi = mid;
            }
            roots[found++] = (lo+hi)*0.5;
        }
        else if (fr == 0 && right < 1) roots[found++] = right;
        left = right;
        fl = fr;
    }
    return found;
}

int StationaryPoints(const CubicCurve3& curve, Vec3 point, Roots& roots) noexcept
{
    // The derivative of squared distance is 2 * (B(t) - point) dot B'(t).
    const Polynomial poly(curve);
    const WideVector v[]{Detail::DifferenceWide(curve.p0, point), poly.a, poly.b, poly.c};
    Coefficients p{};
    for (int i = 0; i <= 3; ++i)
        for (int j = 1; j <= 3; ++j)
            p[i+j-1] += j * DotWide(v[i], v[j]);
    return UnitRoots(p, 5, roots);
}

Vec3 Direction(const CubicCurve3& curve, float t) noexcept
{
    if (auto v = curve.Tangent(t).TryNormalize()) return *v;
    // At a stationary point take the outgoing limit, except at the end.
    if (auto v = curve.SecondDerivative(t).TryNormalize()) return t == 1 ? -*v : *v;
    return (curve.p3 - curve.p0).NormalizedOrZero(0);
}

Vec3 FrameUp(Vec3 tangent, Vec3 hint) noexcept
{
    auto right = tangent.Cross(hint).TryNormalize(1.e-6f);
    if (!right)
    {
        const auto axis = std::abs(tangent.y) < 0.9f ? Vec3::Up() : Vec3::Right();
        right = tangent.Cross(axis).TryNormalize();
    }
    return right ? right->Cross(tangent).NormalizedOrZero(0) : Vec3{};
}

Vec3 Transport(Vec3 from, Vec3 to, Vec3 up) noexcept
{
    return FrameUp(to, Quat::FromToRotation(from, to).Rotate(up));
}

double GapSquared(Vec3 a, Vec3 b) noexcept
{
    const auto d = Detail::DifferenceWide(a, b);
    return DotWide(d, d);
}
} // namespace

double CubicCurve3::Curvature(float t) const noexcept
{
    const Polynomial poly(*this);
    const auto v = poly.Velocity(t);
    const double speedSq = DotWide(v, v);
    if (!(speedSq > 0)) return 0;
    const auto acceleration = AddScaled(AddScaled({}, poly.b, 2), poly.c, 6*t);
    const auto cross = Detail::CrossWide(v, acceleration);
    return std::sqrt(DotWide(cross, cross)/speedSq)/speedSq;
}

double CubicCurve3::ArcLength(double start, double end) const noexcept
{
    if (start > end) std::swap(start, end);
    const double lo = std::clamp(start, 0., 1.), hi = std::clamp(end, 0., 1.);
    return lo < hi ? Polynomial(*this).Integrate(lo, hi) : 0;
}

Quat SplineSample3::Rotation() const noexcept
{
    const auto align = Quat::FromToRotation(Vec3::Forward(), tangent);
    const float roll = align.Rotate(Vec3::Up()).SignedAngle(up, tangent);
    return (Quat::FromAxisAngle(tangent, roll) * align).Normalized();
}

std::optional<Spline3> Spline3::FromCurves(std::span<const CubicCurve3> curves, bool closed, Vec3 up)
{
    if (curves.empty() || !up.IsFinite()) return {};
    if (closed && curves.front().p0 != curves.back().p3) return {};

    Spline3 path;
    path.closed_ = closed;
    path.segments_.reserve(curves.size());
    Vec3 previous = curves.front().p0, lastDirection{};
    up = up.NormalizedOrZero(0);
    for (const auto& c : curves)
    {
        if (c.p0 != previous || !c.p0.IsFinite() || !c.p1.IsFinite() ||
            !c.p2.IsFinite() || !c.p3.IsFinite()) return {};
        previous = c.p3;
        if (c.p0 == c.p1 && c.p1 == c.p2 && c.p2 == c.p3) continue;

        const Aabb3 bounds{Min(Min(c.p0, c.p1), Min(c.p2, c.p3)),
                           Max(Max(c.p0, c.p1), Max(c.p2, c.p3))};
        Piece piece{CurveDistanceTable<steps, double>(c), path.length_, bounds, {}};
        const double end = path.length_ + piece.table.Length();
        if (!std::isfinite(end) || end <= path.length_) return {};
        for (std::size_t i = 0; i <= steps; ++i)
        {
            const auto tangent = Direction(c, float(i)/steps);
            if (tangent == Vec3{}) return {};
            up = lastDirection == Vec3{} ? FrameUp(tangent, up) : Transport(lastDirection, tangent, up);
            piece.up[i] = up;
            lastDirection = tangent;
        }
        path.length_ = end;
        path.segments_.push_back(piece);
    }
    if (path.segments_.empty()) return {};
    if (closed)
    {
        // Transport around a 3D loop can accumulate roll. Spread the residual
        // twist uniformly by distance rather than snapping at the seam.
        const auto& first = path.segments_.front();
        const auto axis = Direction(first.table.Curve(), 0);
        const auto finalUp = Transport(lastDirection, axis, up);
        path.seamRoll_ = finalUp.SignedAngle(first.up.front(), axis);
    }
    return path;
}

std::optional<Spline3> Spline3::FromCatmullRom(std::span<const Vec3> points, bool closed, Vec3 up)
{
    std::vector<Vec3> knots;
    knots.reserve(points.size());
    for (const Vec3 p : points)
    {
        if (!p.IsFinite()) return {};
        if (knots.empty() || p != knots.back()) knots.push_back(p);
    }
    if (closed && knots.size() > 1 && knots.front() == knots.back()) knots.pop_back();
    const auto n = knots.size();
    if (n < (closed ? 3u : 2u)) return {};

    // Centripetal knot intervals are the square root of chord length.
    const std::size_t count = closed ? n : n-1;
    std::vector<float> dt(count);
    for (std::size_t i = 0; i < count; ++i)
        dt[i] = float(std::sqrt(std::sqrt(GapSquared(knots[i], knots[(i+1)%n]))));
    const auto velocity = [&](std::size_t i) {
        const auto prev = (i+n-1)%n, next = (i+1)%n;
        if (!closed && i == 0) return (knots[1]-knots[0])/dt.front();
        if (!closed && i == n-1) return (knots[i]-knots[prev])/dt.back();
        const auto incoming = (knots[i]-knots[prev])/dt[prev];
        const auto outgoing = (knots[next]-knots[i])/dt[i];
        return (incoming*dt[i] + outgoing*dt[prev]) / (dt[prev]+dt[i]);
    };

    std::vector<CubicCurve3> curves;
    curves.reserve(count);
    for (std::size_t i = 0; i < count; ++i)
    {
        const auto j = (i+1)%n;
        curves.push_back(CubicCurve3::FromHermite(knots[i], velocity(i)*dt[i], knots[j], velocity(j)*dt[i]));
    }
    return FromCurves(curves, closed, up);
}

SplineSample3 Spline3::Sample(std::size_t index, float t, double distance) const noexcept
{
    const auto& piece = segments_[index];
    const auto& curve = piece.table.Curve();
    const Vec3 tangent = Direction(curve, t);
    const auto i = std::size_t(t*steps);
    const auto anchor = Direction(curve, float(i)/steps);
    Vec3 up = Transport(anchor, tangent, piece.up[i]);
    if (seamRoll_ != 0)
        up = Quat::FromAxisAngle(tangent, float(seamRoll_ * distance/length_)).Rotate(up);
    const Vec3 right = tangent.Cross(up).NormalizedOrZero(0);
    return {curve.Position(t), tangent, right, right.Cross(tangent), distance, curve.Curvature(t), index, t};
}

std::optional<SplineSample3> Spline3::SampleAtDistance(double distance) const noexcept
{
    if (segments_.empty() || !std::isfinite(distance)) return {};
    if (closed_)
    {
        distance = std::fmod(distance, length_);
        if (distance < 0) distance += length_;
        if (distance >= length_) distance = 0;
    }
    else
    {
        if (distance <= 0) return Sample(0, 0, 0);
        if (distance >= length_) return Sample(segments_.size()-1, 1, length_);
    }
    const auto next = std::upper_bound(segments_.begin(), segments_.end(), distance,
        [](double d, const Piece& p) { return d < p.start; });
    const auto index = std::size_t(next - segments_.begin() - 1);
    const auto& piece = segments_[index];
    return Sample(index, piece.table.ParameterAtDistance(distance-piece.start), distance);
}

std::optional<SplineSample3> Spline3::ClosestPoint(Vec3 point) const noexcept
{
    if (segments_.empty() || !point.IsFinite()) return {};
    double best = std::numeric_limits<double>::infinity();
    std::size_t index = 0;
    float t = 0;
    for (std::size_t i = 0; i < segments_.size(); ++i)
    {
        const auto& piece = segments_[i];
        // The Bezier convex hull lies inside its control-point bounds.
        if (GapSquared(piece.bounds.ClosestPoint(point), point) >= best) continue;
        const auto& curve = piece.table.Curve();
        const auto consider = [&](float u) {
            const double gap = GapSquared(curve.Position(u), point);
            if (gap < best) { best = gap; index = i; t = u; }
        };
        consider(0);
        Roots roots{};
        const int count = StationaryPoints(curve, point, roots);
        for (int j = 0; j < count; ++j) consider(float(roots[j]));
        consider(1);
    }
    const auto& piece = segments_[index];
    const double travel = piece.start + piece.table.DistanceAtParameter(t);
    if (t == 1) return SampleAtDistance(travel);
    return Sample(index, t, travel);
}
} // namespace SagaEngine::Math
