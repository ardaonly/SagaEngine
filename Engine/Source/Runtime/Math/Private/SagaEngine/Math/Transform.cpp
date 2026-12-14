// SPDX-License-Identifier: MPL-2.0
/// @file Transform.cpp
/// @brief Transform non-inline method implementations.

#include "SagaEngine/Math/Transform.h"

#include "SagaEngine/Math/Mat4.h"
#include "VectorProducts.h"

#include <cmath>
#include <cstdio>
#include <limits>

namespace SagaEngine::Math
{

// ─── Diagnostics ──────────────────────────────────────────────────────────────

std::string Transform::ToString() const
{
    char buf[192];
    std::snprintf(buf, sizeof(buf),
                  "Transform{ pos=%s rot=%s scale=%s }",
                  position.ToString().c_str(),
                  rotation.ToString().c_str(),
                  scale.ToString().c_str());
    return buf;
}

AffineTransform::AffineTransform(const Transform& local) noexcept
    : position(local.position), rotation(local.rotation)
{
    const auto matrix = Mat4::FromTransform(local);
    xAxis = {matrix.data[0], matrix.data[1], matrix.data[2]};
    yAxis = {matrix.data[4], matrix.data[5], matrix.data[6]};
    zAxis = {matrix.data[8], matrix.data[9], matrix.data[10]};
}

AffineTransform Transform::CombineWith(const AffineTransform& child) const noexcept
{
    return AffineTransform(*this).CombineWith(child);
}

AffineTransform Transform::Inverse() const noexcept
{
    return AffineTransform(*this).TryInverse().value_or(AffineTransform{});
}

AffineTransform AffineTransform::CombineWith(const AffineTransform& child) const noexcept
{
    AffineTransform result;
    result.position = TransformPoint(child.position);
    result.rotation = rotation * child.rotation;
    // Limit accumulated drift on long chains without normalizing invalid input.
    const auto drift = std::abs(result.rotation.NormSq() - 1.f);
    if (drift > 1.e-6f && drift <= 1.e-4f) result.rotation = result.rotation.Normalized();
    result.xAxis = TransformVector(child.xAxis);
    result.yAxis = TransformVector(child.yAxis);
    result.zAxis = TransformVector(child.zAxis);
    return result;
}

std::optional<AffineTransform> AffineTransform::TryInverse() const noexcept
{
    using namespace Detail;
    // Compare volume to axis lengths, not to an absolute world-unit threshold.
    // Double intermediates cover products of even the smallest float scales.
    const auto yz = CrossWide(yAxis, zAxis);
    const double det = DotWide(xAxis, yz);
    const double volumeSq = DotWide(xAxis,xAxis) * DotWide(yAxis,yAxis) * DotWide(zAxis,zAxis);
    constexpr double tolerance = 8.0 * std::numeric_limits<float>::epsilon();
    if (!(det * det > tolerance * tolerance * volumeSq) ||
        !(std::abs(rotation.NormSq() - 1.f) <= 1.e-4f)) return {};

    const auto r0 = yz * (1.0 / det);
    const auto r1 = CrossWide(zAxis, xAxis) * (1.0 / det);
    const auto r2 = CrossWide(xAxis, yAxis) * (1.0 / det);
    const auto x = Vec3d{r0.x, r1.x, r2.x}.ToFloat();
    const auto y = Vec3d{r0.y, r1.y, r2.y}.ToFloat();
    const auto z = Vec3d{r0.z, r1.z, r2.z}.ToFloat();
    const auto p = Vec3d{-DotWide(r0, position), -DotWide(r1, position),
                         -DotWide(r2, position)}.ToFloat();
    if (!x || !y || !z || !p) return {};
    AffineTransform result;
    result.position = *p;
    result.rotation = rotation.Conjugate();
    result.xAxis = *x;
    result.yAxis = *y;
    result.zAxis = *z;
    return result;
}

std::optional<Transform> AffineTransform::TryToTransform() const noexcept
{
    if (!position.IsFinite() || !(std::abs(rotation.NormSq() - 1.f) <= 1.e-4f)) return {};
    Transform local = Transform::FromPositionRotation(position, rotation.Normalized());
    const auto basis = Mat4::FromQuat(local.rotation);
    const Vec3 columns[]{xAxis, yAxis, zAxis};
    for (int i = 0; i < 3; ++i)
    {
        const Vec3 axis{basis.At(0,i), basis.At(1,i), basis.At(2,i)};
        const auto column = columns[i];
        if (!column.IsFinite()) return {};
        const double scale = Detail::DotWide(axis,column) / Detail::DotWide(axis,axis);
        if (std::abs(scale) > std::numeric_limits<float>::max()) return {};
        local.scale[i] = static_cast<float>(scale);
        const auto error = Detail::DifferenceWide(column, axis * local.scale[i]);
        if (Detail::DotWide(error,error) > 1.e-10 * Detail::DotWide(column,column)) return {};
    }
    return local;
}

} // namespace SagaEngine::Math
