// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/Math/PolarDecomposition.h"
#include "VectorProducts.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

namespace SagaEngine::Math
{
namespace
{
using Detail::DotWide;
using Columns = std::array<Vec3d,3>;

// One-sided Jacobi SVD. Each right rotation makes two columns perpendicular
// while preserving B = A * V. Avoid forming A^T A and squaring its condition.
bool OrthogonalizePair(Columns& b, Columns& v, int i, int j) noexcept
{
    const double aa = DotWide(b[i],b[i]), bb = DotWide(b[j],b[j]);
    const double ab = DotWide(b[i],b[j]);
    constexpr double tolerance = 16 * std::numeric_limits<double>::epsilon();
    if (std::abs(ab) <= tolerance * std::sqrt(aa) * std::sqrt(bb)) return false;

    const double delta = bb - aa;
    const double t = (2 * ab) / (delta + std::copysign(std::hypot(delta, 2 * ab), delta));
    const double c = 1.0 / std::sqrt(1 + t*t), s = t*c;
    const auto rotate = [&](Columns& m) {
        const auto a = m[i], d = m[j];
        m[i] = a*c - d*s;
        m[j] = a*s + d*c;
    };
    rotate(b);
    rotate(v);
    return true;
}

std::optional<Mat3> ProductWithTranspose(const Columns& a, const Columns& b) noexcept
{
    const auto column = [&](double Vec3d::* component) {
        return (a[0]*(b[0].*component) + a[1]*(b[1].*component) + a[2]*(b[2].*component)).ToFloat();
    };
    const auto x = column(&Vec3d::x), y = column(&Vec3d::y), z = column(&Vec3d::z);
    if (!x || !y || !z) return {};
    return Mat3{*x,*y,*z};
}

// Select a large quaternion component before normalization, including at 180 degrees.
Quat RotationOf(const Mat3& m) noexcept
{
    const auto& [x,y,z] = m;
    const float trace = x.x + y.y + z.z;
    if (trace > 0)
        return Quat{y.z-z.y, z.x-x.z, x.y-y.x, 1+trace}.Normalized();
    if (x.x >= y.y && x.x >= z.z)
        return Quat{1+x.x-y.y-z.z, x.y+y.x, x.z+z.x, y.z-z.y}.Normalized();
    if (y.y >= z.z)
        return Quat{x.y+y.x, 1+y.y-x.x-z.z, y.z+z.y, z.x-x.z}.Normalized();
    return Quat{x.z+z.x, y.z+z.y, 1+z.z-x.x-y.y, x.y-y.x}.Normalized();
}
} // namespace

Quat PolarDecomposition::ClosestRotation() const noexcept
{
    if (!IsMirrored()) return RotationOf(orthogonal);
    // Q * (I - 2 v v^T) changes only the least-stretched singular direction.
    const auto twice = orthogonal.TransformVector(reflectionAxis) * 2.f;
    return RotationOf({orthogonal.xAxis - twice*reflectionAxis.x,
                       orthogonal.yAxis - twice*reflectionAxis.y,
                       orthogonal.zAxis - twice*reflectionAxis.z});
}

std::optional<PolarDecomposition> TryPolarDecompose(const Mat3& matrix) noexcept
{
    if (!matrix.IsFinite()) return {};
    // The full range of products of float inputs fits in double.
    Columns b{Vec3d::From(matrix.xAxis), Vec3d::From(matrix.yAxis), Vec3d::From(matrix.zAxis)};
    Columns v{{{1,0,0},{0,1,0},{0,0,1}}};
    constexpr int maxSweeps = 16;
    for (int sweep = 0; ; ++sweep)
    {
        if (sweep == maxSweeps) return {};
        bool changed = OrthogonalizePair(b,v,0,1);
        changed |= OrthogonalizePair(b,v,0,2);
        changed |= OrthogonalizePair(b,v,1,2);
        if (!changed) break;
    }

    double sigma[]{b[0].Length(), b[1].Length(), b[2].Length()};
    const auto order = [&](int i, int j) {
        if (sigma[i] < sigma[j])
        {
            std::swap(sigma[i],sigma[j]);
            std::swap(b[i],b[j]);
            std::swap(v[i],v[j]);
        }
    };
    order(0,1);
    order(1,2);
    order(0,1);
    constexpr double tolerance = 8 * std::numeric_limits<float>::epsilon();
    if (!(sigma[2] > tolerance * sigma[0])) return {};
    const auto principal = Vec3d{sigma[0],sigma[1],sigma[2]}.ToFloat();
    if (!principal || principal->z <= 0) return {};

    // B = U * Sigma. Recover Q = U * V^T and S = V * Sigma * V^T.
    Columns scaled;
    for (int i = 0; i < 3; ++i)
    {
        b[i] = b[i] * (1.0 / sigma[i]);
        scaled[i] = v[i] * sigma[i];
    }
    const auto q = ProductWithTranspose(b,v);
    auto stretch = ProductWithTranspose(scaled,v);
    if (!q || !stretch) return {};
    // Enforce exact storage symmetry after rounding.
    stretch->yAxis.x = stretch->xAxis.y;
    stretch->zAxis.x = stretch->xAxis.z;
    stretch->zAxis.y = stretch->yAxis.z;
    PolarDecomposition result{*q, *stretch, *principal, {}};
    if (sigma[2] < std::numeric_limits<float>::min())
    {
        // A nonzero subnormal can still lose most of its significant bits.
        const double rounded[]{principal->x,principal->y,principal->z};
        for (int i = 0; i < 3; ++i)
            if (std::abs(rounded[i] - sigma[i]) > tolerance*sigma[i]) return {};
        const auto restored = result.Recompose();
        const auto agrees = [&](Vec3 actual, Vec3 expected) {
            return Detail::DifferenceWide(actual,expected).Length() <= tolerance * Vec3d::From(expected).Length();
        };
        if (!agrees(restored.xAxis, matrix.xAxis) || !agrees(restored.yAxis, matrix.yAxis) ||
            !agrees(restored.zAxis, matrix.zAxis)) return {};
    }
    if (q->Determinant() < 0)
    {
        const auto axis = v[2].ToFloat();
        if (!axis) return {};
        result.reflectionAxis = *axis;
    }
    return result;
}

std::optional<AffinePolarDecomposition> TryPolarDecompose(const Mat3x4& matrix) noexcept
{
    if (!matrix.position.IsFinite()) return {};
    const auto linear = TryPolarDecompose(matrix.linear);
    if (!linear) return {};
    return AffinePolarDecomposition{*linear, matrix.position};
}

std::optional<AffinePolarDecomposition> TryPolarDecompose(const AffineTransform& world) noexcept
{
    return TryPolarDecompose(Mat3x4::FromAffine(world));
}

std::optional<AffinePolarDecomposition> TryPolarDecompose(const Mat4& matrix) noexcept
{
    const auto compact = Mat3x4::TryFromMat4(matrix);
    if (!compact) return {};
    return TryPolarDecompose(*compact);
}
} // namespace SagaEngine::Math
