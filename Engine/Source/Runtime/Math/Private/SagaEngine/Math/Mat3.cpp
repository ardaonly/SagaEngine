// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/Math/Mat3x4.h"
#include "VectorProducts.h"

#include <cmath>
#include <limits>

namespace SagaEngine::Math
{
namespace
{
using Detail::CrossWide;
using Detail::DotWide;

// Keep the inverse rows wide through translation and normal evaluation.
// Narrowing first can lose a small translation or overflow a valid unit normal.
struct InverseRows
{
    Vec3d x, y, z;

    [[nodiscard]] std::optional<Mat3> NormalMatrix() const noexcept
    {
        const auto a = x.ToFloat(), b = y.ToFloat(), c = z.ToFloat();
        if (!a || !b || !c) return {};
        return Mat3{*a,*b,*c};
    }
};

[[nodiscard]] std::optional<InverseRows> InvertBasis(const Mat3& m) noexcept
{
    if (!m.IsFinite()) return {};
    const auto& [x,y,z] = m;
    const auto yz = CrossWide(y,z);
    const double det = DotWide(x,yz);
    const double volumeSq = DotWide(x,x) * DotWide(y,y) * DotWide(z,z);
    constexpr double tolerance = 8.0 * std::numeric_limits<float>::epsilon();
    if (!(det * det > tolerance * tolerance * volumeSq)) return {};
    const double k = 1.0 / det;
    return InverseRows{yz * k, CrossWide(z,x) * k, CrossWide(x,y) * k};
}
} // namespace

Mat3 Mat3::FromQuat(const Quat& q) noexcept
{
    const float xx = q.x * q.x;
    const float yy = q.y * q.y;
    const float zz = q.z * q.z;
    const float xy = q.x * q.y;
    const float xz = q.x * q.z;
    const float yz = q.y * q.z;
    const float wx = q.w * q.x;
    const float wy = q.w * q.y;
    const float wz = q.w * q.z;

    return {{1.f - 2.f*(yy + zz), 2.f*(xy + wz), 2.f*(xz - wy)},
            {2.f*(xy - wz), 1.f - 2.f*(xx + zz), 2.f*(yz + wx)},
            {2.f*(xz + wy), 2.f*(yz - wx), 1.f - 2.f*(xx + yy)}};
}

double Mat3::Determinant() const noexcept
{
    return DotWide(xAxis, CrossWide(yAxis,zAxis));
}

std::optional<Mat3> Mat3::TryNormalMatrix() const noexcept
{
    const auto rows = InvertBasis(*this);
    return rows ? rows->NormalMatrix() : std::nullopt;
}

std::optional<Mat3> Mat3::TryInverse() const noexcept
{
    const auto normal = TryNormalMatrix();
    if (!normal) return {};
    return normal->Transposed();
}

std::optional<Vec3> Mat3::TryTransformNormal(Vec3 n) const noexcept
{
    if (!n.IsFinite()) return {};
    const auto rows = InvertBasis(*this);
    if (!rows) return {};
    const auto v = rows->x * n.x + rows->y * n.y + rows->z * n.z;
    const double length = v.Length();
    if (!(length > 0)) return {};
    return (v * (1.0 / length)).ToFloat();
}

Mat3x4 Mat3x4::FromTransform(const Transform& local) noexcept
{
    const auto basis = Mat3::FromQuat(local.rotation);
    return {{basis.xAxis * local.scale.x, basis.yAxis * local.scale.y,
             basis.zAxis * local.scale.z}, local.position};
}

std::optional<Mat3x4> Mat3x4::TryFromMat4(const Mat4& m) noexcept
{
    if (m.data[3] != 0 || m.data[7] != 0 || m.data[11] != 0 || m.data[15] != 1) return {};
    const auto column = [&](int i) { return Vec3{m.At(0,i), m.At(1,i), m.At(2,i)}; };
    const Mat3x4 compact{{column(0), column(1), column(2)}, column(3)};
    if (!compact.linear.IsFinite() || !compact.position.IsFinite()) return {};
    return compact;
}

std::optional<Mat3x4> Mat3x4::TryInverse() const noexcept
{
    if (!position.IsFinite()) return {};
    const auto rows = InvertBasis(linear);
    if (!rows) return {};
    const auto normal = rows->NormalMatrix();
    const auto p = Vec3d{-DotWide(rows->x, position), -DotWide(rows->y, position),
                         -DotWide(rows->z, position)}.ToFloat();
    if (!normal || !p) return {};
    return Mat3x4{normal->Transposed(), *p};
}
} // namespace SagaEngine::Math
