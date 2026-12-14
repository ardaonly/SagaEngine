// SPDX-License-Identifier: MPL-2.0
/// @file Transform.h
/// @brief Composite position / rotation / scale value type for scene objects.
///
/// Purpose: Transform is the standard way to represent where an object lives
///          in 3D world space.  It replaces any ad-hoc "pos + rot + scale"
///          struct that might otherwise appear in ECS components or network
///          snapshots.  All engine subsystems (ECS, replication, client
///          interpolation) use this type as the common currency.
///
/// Design:
///   - Plain value type — no virtual, no heap, 40 bytes total.
///   - Combines SagaEngine::Math::Vec3 (position, scale) and Quat (rotation).
///   - Matrix conversion helpers are free functions to keep the type lightweight.
///   - Interpolation helpers are provided for the client prediction pipeline.

#pragma once

#include "SagaEngine/Math/Vec3.h"
#include "SagaEngine/Math/Quat.h"
#include "SagaEngine/Math/Mat3.h"

#include <cmath>
#include <optional>
#include <string>

namespace SagaEngine::Math
{

// ─── Transform ────────────────────────────────────────────────────────────────

struct AffineTransform;

/// Position, orientation, and uniform / non-uniform scale in world or local space.
struct Transform
{
    Vec3 position{Vec3::Zero()};  ///< World position in metres.
    Quat rotation{Quat::Identity()};  ///< Orientation as a unit quaternion.
    Vec3 scale{Vec3::One()};      ///< Per-axis scale factor (1 = no scaling).

    // ── Construction ──────────────────────────────────────────────────────────

    constexpr Transform() noexcept = default;

    constexpr Transform(const Vec3& pos,
                        const Quat& rot,
                        const Vec3& scl) noexcept
        : position(pos), rotation(rot), scale(scl) {}

    /// Construct a translation-only transform (identity rotation, unit scale).
    static constexpr Transform FromPosition(const Vec3& pos) noexcept
    {
        return {pos, Quat::Identity(), Vec3::One()};
    }

    /// Construct from position and rotation (unit scale).
    static constexpr Transform FromPositionRotation(const Vec3& pos,
                                                     const Quat& rot) noexcept
    {
        return {pos, rot, Vec3::One()};
    }

    // ── Identity ──────────────────────────────────────────────────────────────

    /// Return an identity transform: origin, no rotation, unit scale.
    [[nodiscard]] static constexpr Transform Identity() noexcept
    {
        return {};
    }

    // ── Comparison ────────────────────────────────────────────────────────────

    [[nodiscard]] constexpr bool operator==(const Transform& o) const noexcept
    {
        return position == o.position &&
               rotation == o.rotation &&
               scale    == o.scale;
    }

    [[nodiscard]] constexpr bool operator!=(const Transform& o) const noexcept
    {
        return !(*this == o);
    }

    // ── Point transformation ──────────────────────────────────────────────────

    /// Transform a local-space point to world space: scale → rotate → translate.
    [[nodiscard]] Vec3 TransformPoint(const Vec3& localPoint) const noexcept
    {
        const Vec3 scaled   = {localPoint.x * scale.x,
                               localPoint.y * scale.y,
                               localPoint.z * scale.z};
        const Vec3 rotated  = rotation.Rotate(scaled);
        return rotated + position;
    }

    /// Transform a local-space direction (no translation, no scale).
    [[nodiscard]] Vec3 TransformDirection(const Vec3& localDir) const noexcept
    {
        return rotation.Rotate(localDir);
    }

    // ── Combination ───────────────────────────────────────────────────────────

    /// Undo TransformPoint for unit rotation and arbitrary nonzero axis scales.
    [[nodiscard]] std::optional<Vec3> InverseTransformPoint(Vec3 world) const noexcept
    {
        return InverseTransformVector(world - position);
    }

    /// Convert a displacement (including its magnitude) into local coordinates.
    [[nodiscard]] std::optional<Vec3> InverseTransformVector(Vec3 world) const noexcept
    {
        if (!world.IsFinite() || !scale.IsFinite() || scale.x == 0 || scale.y == 0 ||
            scale.z == 0 || !(std::abs(rotation.NormSq() - 1.f) <= 1.e-4f)) return {};
        const auto local = rotation.Conjugate().Rotate(world);
        const Vec3 result{local.x / scale.x, local.y / scale.y, local.z / scale.z};
        if (!result.IsFinite()) return {};
        return result;
    }

    /// Undo TransformDirection (orientation only).
    [[nodiscard]] Vec3 InverseTransformDirection(Vec3 world) const noexcept
    {
        return rotation.Conjugate().Rotate(world);
    }

    /// Nonuniform parent scale followed by child rotation can produce shear.
    [[nodiscard]] AffineTransform CombineWith(const AffineTransform& child) const noexcept;

    /// Exact inverse including shear. Like Mat4::Inverse, returns identity on failure.
    /// Use AffineTransform(*this).TryInverse() when failure must be distinguished.
    [[nodiscard]] AffineTransform Inverse() const noexcept;

    // ── Interpolation ─────────────────────────────────────────────────────────

    /// Lerp position, Nlerp rotation, Lerp scale.
    /// Used by the client interpolation buffer between two received snapshots.
    [[nodiscard]] Transform Lerp(const Transform& target, float t) const noexcept
    {
        return { position.Lerp(target.position, t),
                 rotation.Nlerp(target.rotation, t),
                 scale.Lerp(target.scale, t) };
    }

    /// Slerp rotation, Lerp position and scale — higher quality, more expensive.
    [[nodiscard]] Transform Slerp(const Transform& target, float t) const noexcept
    {
        return { position.Lerp(target.position, t),
                 rotation.Slerp(target.rotation, t),
                 scale.Lerp(target.scale, t) };
    }

    // ── Diagnostics ───────────────────────────────────────────────────────────

    /// Return a human-readable summary for logging.
    [[nodiscard]] std::string ToString() const;
};

/// Evaluated world transform. The columns preserve shear and reflections.
/// rotation tracks the authored orientation for cameras, lights and gizmos only.
/// Store local Transform values in components and on the wire.
struct AffineTransform
{
    Vec3 position{};
    Quat rotation{Quat::Identity()};
    Vec3 xAxis{1, 0, 0}, yAxis{0, 1, 0}, zAxis{0, 0, 1};

    constexpr AffineTransform() noexcept = default;
    AffineTransform(const Transform& local) noexcept; // Lossless promotion only.
    [[nodiscard]] constexpr bool operator==(const AffineTransform&) const noexcept = default;

    [[nodiscard]] constexpr Mat3 Linear() const noexcept { return {xAxis, yAxis, zAxis}; }
    [[nodiscard]] Vec3 TransformVector(Vec3 v) const noexcept { return Linear().TransformVector(v); }
    [[nodiscard]] std::optional<Vec3> TryTransformNormal(Vec3 n) const noexcept
    {
        return Linear().TryTransformNormal(n);
    }
    [[nodiscard]] Vec3 TransformPoint(Vec3 p) const noexcept { return TransformVector(p) + position; }
    [[nodiscard]] AffineTransform CombineWith(const AffineTransform& child) const noexcept;
    [[nodiscard]] std::optional<AffineTransform> TryInverse() const noexcept;
    /// Reject shear or a change of authored orientation when writing local TRS.
    [[nodiscard]] std::optional<Transform> TryToTransform() const noexcept;
};

} // namespace SagaEngine::Math
