// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEngine/Math/Geometry3.h"

namespace SagaEngine::Math
{
struct Plane3
{
    Vec3 normal{};
    float d{};
    [[nodiscard]] constexpr float SignedDistance(Vec3 point) const noexcept
    {
        return normal.Dot(point) + d;
    }
};

/// Signed parameter; the line may meet the plane behind its origin.
/// Invalid inputs, parallel lines and unrepresentable results return no value.
[[nodiscard]] std::optional<float> LinePlaneParameter(Ray3 line, Vec3 point,
    Vec3 normal, float epsilon = 1e-6f) noexcept;

struct LineSegmentHit
{
    float t, s, distSq;
};

/// t is signed, s is clamped to [0,1]. Invalid or parallel inputs return no value.
[[nodiscard]] std::optional<LineSegmentHit> ClosestLineSegment(
    Ray3 line, Segment3 segment, float epsilon = 1e-6f) noexcept;

struct Triangle3 { Vec3 a, b, c; };
struct TriangleHit
{
    float t;
    Vec3 weights; // In vertex order (a, b, c); sum to one.
};

/// Two-sided forward ray. Uses a dominant-axis shear so adjacent triangles
/// evaluate a shared edge from the same projected endpoint coordinates.
[[nodiscard]] inline std::optional<TriangleHit> IntersectTriangle(Ray3 ray, Triangle3 tri) noexcept
{
    const double dir[]{ray.direction.x, ray.direction.y, ray.direction.z};
    int z = std::abs(dir[1]) > std::abs(dir[0]) ? 1 : 0;
    if (std::abs(dir[2]) > std::abs(dir[z])) z = 2;
    if (dir[z] == 0) return {};
    const int x = (z + 1) % 3, y = (z + 2) % 3;
    const double origin[]{ray.origin.x, ray.origin.y, ray.origin.z};
    struct Projected { double x, y, depth; };
    const auto project = [&](Vec3 point) {
        const double p[]{point.x, point.y, point.z};
        const double depth = (p[z] - origin[z]) / dir[z];
        return Projected{p[x] - origin[x] - dir[x] * depth,
                         p[y] - origin[y] - dir[y] * depth, depth};
    };
    const auto a = project(tri.a), b = project(tri.b), c = project(tri.c);
    const double u = b.x*c.y - b.y*c.x, v = c.x*a.y - c.y*a.x, w = a.x*b.y - a.y*b.x;
    if ((u < 0 || v < 0 || w < 0) && (u > 0 || v > 0 || w > 0)) return {};
    const double sum = u + v + w;
    if (sum == 0) return {};
    const double t = (u*a.depth + v*b.depth + w*c.depth) / sum;
    if (!(t >= 0 && t <= std::numeric_limits<float>::max())) return {};
    return TriangleHit{float(t), {float(u/sum), float(v/sum), float(w/sum)}};
}
} // namespace SagaEngine::Math
