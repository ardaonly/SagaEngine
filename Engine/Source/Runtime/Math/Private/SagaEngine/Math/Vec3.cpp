// SPDX-License-Identifier: MPL-2.0
/// @file Vec3.cpp
/// @brief Vec3 non-inline method implementations.

#include "SagaEngine/Math/Vec3.h"

#include "VectorProducts.h"

#include <cstdio>

namespace SagaEngine::Math
{

namespace
{
using Detail::DotWide;

Vec3 Scaled(const Vec3& v, double scale) noexcept
{
    return {float(v.x * scale), float(v.y * scale), float(v.z * scale)};
}

// Compute base + weight * projection in one pass. In particular, reflecting
// a large vector must not overflow while doubling its normal component.
Vec3 AddProjection(Vec3 base, const Vec3& v, const Vec3& axis, double weight) noexcept
{
    const double lengthSq = DotWide(axis, axis);
    if (!(lengthSq > 0) || !std::isfinite(lengthSq)) return base;
    const double factor = weight * DotWide(v, axis) / lengthSq;
    return {float(base.x + axis.x * factor), float(base.y + axis.y * factor),
            float(base.z + axis.z * factor)};
}
} // namespace

std::optional<Vec3> Vec3::TryNormalize(float minimumLength) const noexcept
{
    const double length = std::sqrt(DotWide(*this, *this));
    if (!(length > 0 && length >= minimumLength) || !std::isfinite(length)) return {};
    return Scaled(*this, 1.0 / length);
}

Vec3 Vec3::NormalizedOrZero(float minimumLength) const noexcept
{
    return TryNormalize(minimumLength).value_or(Zero());
}

Vec3 Vec3::Project(const Vec3& axis) const noexcept
{
    return AddProjection({}, *this, axis, 1);
}

Vec3 Vec3::ProjectOnPlane(const Vec3& normal) const noexcept
{
    return AddProjection(*this, *this, normal, -1);
}

Vec3 Vec3::Reflect(const Vec3& normal) const noexcept
{
    return AddProjection(*this, *this, normal, -2);
}

float Vec3::SignedAngle(const Vec3& to, const Vec3& axis) const noexcept
{
    if (!IsFinite() || !to.IsFinite() || !axis.IsFinite()) return 0.f;
    // Crossing both directions with the same axis turns their projections
    // by the same quarter turn and removes the axial components exactly.
    const auto a = Detail::CrossWide(axis, *this);
    const auto b = Detail::CrossWide(axis, to);
    const double cosine = DotWide(a, b);
    const double triple = DotWide(axis, Detail::CrossWide(a, b));
    if (triple == 0 && cosine >= 0) return 0.f;
    const double sine = triple == 0 ? 0.0 : triple / std::sqrt(DotWide(axis, axis));
    return float(std::atan2(sine, cosine));
}

Vec3 Vec3::MoveTowards(const Vec3& target, float maxDistance) const noexcept
{
    if (!(maxDistance > 0) || !IsFinite() || !target.IsFinite()) return *this;
    const Detail::WideVector delta{double(target.x) - x, double(target.y) - y, double(target.z) - z};
    const double distance = std::sqrt(DotWide(delta, delta));
    if (distance <= maxDistance) return target;
    const double step = maxDistance / distance;
    return {float(x + delta.x * step), float(y + delta.y * step), float(z + delta.z * step)};
}

Vec3 Vec3::ClampMagnitude(float maxLength) const noexcept
{
    if (!(maxLength > 0) || !IsFinite()) return {};
    const double lengthSq = DotWide(*this, *this);
    if (lengthSq <= double(maxLength) * maxLength) return *this;
    return Scaled(*this, maxLength / std::sqrt(lengthSq));
}

std::optional<Basis3> OrthonormalBasis(const Vec3& normal) noexcept
{
    const auto n = normal.TryNormalize();
    if (!n) return {};
    // Preserve the perpendicular chosen by IK and opposite-vector rotations.
    const Vec3 reference = std::abs(n->x) < 0.8f ? Vec3::Right() : Vec3::Up();
    const Vec3 tangent = n->Cross(reference).Normalized();
    return Basis3{tangent, n->Cross(tangent), *n};
}

// ─── Diagnostics ──────────────────────────────────────────────────────────────

std::string Vec3::ToString() const
{
    char buf[64];
    std::snprintf(buf, sizeof(buf), "(%.4f, %.4f, %.4f)", x, y, z);
    return buf;
}

} // namespace SagaEngine::Math
