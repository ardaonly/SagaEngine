// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEngine/Math/Mat3.h"
#include "SagaEngine/Math/Mat4.h"

namespace SagaEngine::Math
{
/// Three rows, four columns. The omitted bottom row is always [0,0,0,1].
/// Preserves shear and reflections. Authored orientation stays in AffineTransform.
struct Mat3x4
{
    Mat3 linear{};
    Vec3 position{};

    [[nodiscard]] static constexpr Mat3x4 Identity() noexcept { return {}; }
    [[nodiscard]] static Mat3x4 FromTransform(const Transform& local) noexcept;
    [[nodiscard]] static constexpr Mat3x4 FromAffine(const AffineTransform& world) noexcept
    {
        return {world.Linear(), world.position};
    }
    /// Reject perspective and non-finite values instead of discarding a row.
    [[nodiscard]] static std::optional<Mat3x4> TryFromMat4(const Mat4& m) noexcept;
    [[nodiscard]] constexpr Mat4 ToMat4() const noexcept
    {
        return {linear.xAxis.x, linear.xAxis.y, linear.xAxis.z, 0,
                linear.yAxis.x, linear.yAxis.y, linear.yAxis.z, 0,
                linear.zAxis.x, linear.zAxis.y, linear.zAxis.z, 0,
                position.x, position.y, position.z, 1};
    }
    [[nodiscard]] constexpr bool operator==(const Mat3x4&) const noexcept = default;
    [[nodiscard]] constexpr Vec3 TransformVector(Vec3 v) const noexcept
    {
        return linear.TransformVector(v);
    }
    [[nodiscard]] constexpr Vec3 TransformPoint(Vec3 p) const noexcept
    {
        return TransformVector(p) + position;
    }
    [[nodiscard]] std::optional<Vec3> TryTransformNormal(Vec3 n) const noexcept
    {
        return linear.TryTransformNormal(n);
    }
    [[nodiscard]] constexpr Mat3x4 operator*(const Mat3x4& child) const noexcept
    {
        return {linear * child.linear, TransformPoint(child.position)};
    }
    [[nodiscard]] std::optional<Mat3x4> TryInverse() const noexcept;
};

static_assert(sizeof(Mat3x4) == 12 * sizeof(float));
} // namespace SagaEngine::Math
