// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEngine/Math/Vec3.h"
#include <optional>

namespace SagaEngine::Math
{
struct Quat;

/// Linear map with three column vectors. A * B applies B first, as in Mat4.
struct Mat3
{
    Vec3 xAxis{1,0,0}, yAxis{0,1,0}, zAxis{0,0,1};

    [[nodiscard]] static constexpr Mat3 Identity() noexcept { return {}; }
    [[nodiscard]] static constexpr Mat3 FromScale(Vec3 s) noexcept
    {
        return {{s.x,0,0}, {0,s.y,0}, {0,0,s.z}};
    }
    /// The quaternion must be unit length.
    [[nodiscard]] static Mat3 FromQuat(const Quat& q) noexcept;
    [[nodiscard]] constexpr bool operator==(const Mat3&) const noexcept = default;
    [[nodiscard]] bool IsFinite() const noexcept
    {
        return xAxis.IsFinite() && yAxis.IsFinite() && zAxis.IsFinite();
    }
    [[nodiscard]] constexpr Vec3 TransformVector(Vec3 v) const noexcept
    {
        return xAxis * v.x + yAxis * v.y + zAxis * v.z;
    }
    [[nodiscard]] constexpr Mat3 operator*(const Mat3& b) const noexcept
    {
        return {TransformVector(b.xAxis), TransformVector(b.yAxis), TransformVector(b.zAxis)};
    }
    [[nodiscard]] constexpr Mat3 Transposed() const noexcept
    {
        return {{xAxis.x,yAxis.x,zAxis.x}, {xAxis.y,yAxis.y,zAxis.y}, {xAxis.z,yAxis.z,zAxis.z}};
    }
    [[nodiscard]] double Determinant() const noexcept;
    /// Reject non-finite, singular, nearly coplanar or unrepresentable inverses.
    [[nodiscard]] std::optional<Mat3> TryInverse() const noexcept;
    /// Inverse transpose for transforming many surface normals.
    [[nodiscard]] std::optional<Mat3> TryNormalMatrix() const noexcept;
    /// Unit inverse-transpose normal. Rejects zero normals and degenerate bases.
    [[nodiscard]] std::optional<Vec3> TryTransformNormal(Vec3 normal) const noexcept;
};

static_assert(sizeof(Mat3) == 9 * sizeof(float));
} // namespace SagaEngine::Math
