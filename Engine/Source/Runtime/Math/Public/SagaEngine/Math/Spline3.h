// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEngine/Math/CubicCurve3.h"
#include "SagaEngine/Math/Geometry3.h"
#include "SagaEngine/Math/Quat.h"

#include <optional>
#include <span>
#include <vector>

namespace SagaEngine::Math
{
struct SplineSample3
{
    Vec3 position, tangent, right, up; ///< Unit frame, with tangent pointing along travel.
    double distance;                 ///< Distance along the path, in world units.
    double curvature;                ///< Inverse world units.
    std::size_t segment;
    float t;                         ///< Local Bezier parameter in [0,1].

    /// Maps engine forward (-Z) to tangent and local +Y to up.
    [[nodiscard]] Quat Rotation() const noexcept;
};

/// Immutable piecewise cubic path. Construction copies all inputs and caches
/// segment lengths and parallel-transport frames. Queries do not allocate.
/// For constant speed, advance distance by speed * seconds, then call
/// SampleAtDistance. Use the returned position and Rotation() together.
class Spline3
{
public:
    /// Consecutive cubic endpoints must coincide, including the seam if closed.
    /// Constant segments are skipped. A wholly stationary path is invalid.
    /// For smooth orientation, match tangent directions at the joins.
    [[nodiscard]] static std::optional<Spline3> FromCurves(
        std::span<const CubicCurve3> curves, bool closed = false, Vec3 up = Vec3::Up());

    /// Centripetal Catmull-Rom interpolates the supplied points. Adjacent duplicates
    /// and an optional repeated closing point are ignored. Two distinct points are
    /// required for an open path and three knots for a loop.
    [[nodiscard]] static std::optional<Spline3> FromCatmullRom(
        std::span<const Vec3> points, bool closed = false, Vec3 up = Vec3::Up());

    [[nodiscard]] double Length() const noexcept { return length_; }
    [[nodiscard]] bool Closed() const noexcept { return closed_; }
    [[nodiscard]] std::size_t SegmentCount() const noexcept { return segments_.size(); }

    /// Open paths clamp. Loops wrap positive and negative travel. At an internal
    /// knot the outgoing segment owns the frame. Non-finite input returns nullopt.
    [[nodiscard]] std::optional<SplineSample3> SampleAtDistance(double distance) const noexcept;

    /// Nearest point on the actual cubics, including endpoints. The distance
    /// in the result is travel along the spline, not the gap to the query.
    [[nodiscard]] std::optional<SplineSample3> ClosestPoint(Vec3 point) const noexcept;

private:
    static constexpr std::size_t steps = 32;
    struct Piece
    {
        CurveDistanceTable<steps, double> table;
        double start;
        Aabb3 bounds;
        std::array<Vec3, steps + 1> up;
    };
    Spline3() = default;
    [[nodiscard]] SplineSample3 Sample(std::size_t index, float t, double distance) const noexcept;
    std::vector<Piece> segments_;
    double length_ = 0;
    float seamRoll_ = 0;
    bool closed_ = false;
};
} // namespace SagaEngine::Math
