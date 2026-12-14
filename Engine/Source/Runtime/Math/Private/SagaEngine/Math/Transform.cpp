// SPDX-License-Identifier: MPL-2.0
/// @file Transform.cpp
/// @brief Transform non-inline method implementations.

#include "SagaEngine/Math/Transform.h"

#include "SagaEngine/Math/Mat3x4.h"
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
    const auto basis = Mat3x4::FromTransform(local).linear;
    xAxis = basis.xAxis;
    yAxis = basis.yAxis;
    zAxis = basis.zAxis;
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
    if (!(std::abs(rotation.NormSq() - 1.f) <= 1.e-4f)) return {};
    const auto inverse = Mat3x4::FromAffine(*this).TryInverse();
    if (!inverse) return {};
    AffineTransform result;
    result.position = inverse->position;
    result.rotation = rotation.Conjugate();
    result.xAxis = inverse->linear.xAxis;
    result.yAxis = inverse->linear.yAxis;
    result.zAxis = inverse->linear.zAxis;
    return result;
}

std::optional<Transform> AffineTransform::TryToTransform() const noexcept
{
    if (!position.IsFinite() || !(std::abs(rotation.NormSq() - 1.f) <= 1.e-4f)) return {};
    Transform local = Transform::FromPositionRotation(position, rotation.Normalized());
    const auto basis = Mat3::FromQuat(local.rotation);
    const Vec3 axes[]{basis.xAxis, basis.yAxis, basis.zAxis};
    const Vec3 columns[]{xAxis, yAxis, zAxis};
    for (int i = 0; i < 3; ++i)
    {
        const auto axis = axes[i];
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
