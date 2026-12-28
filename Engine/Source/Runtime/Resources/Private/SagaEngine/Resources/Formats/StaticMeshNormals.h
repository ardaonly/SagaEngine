// SPDX-License-Identifier: MPL-2.0
#pragma once

#include <array>
#include <cmath>

namespace SagaEngine::Resources::StaticMeshNormals
{
using Vec3 = std::array<float, 3>;

inline bool Normalize(Vec3& result, double x, double y, double z)
{
    const double length = std::sqrt(x*x + y*y + z*z);
    if (!std::isfinite(length) || length == 0) return false;
    result = {static_cast<float>(x / length), static_cast<float>(y / length), static_cast<float>(z / length)};
    return true;
}

inline bool FaceNormal(const Vec3& a, const Vec3& b, const Vec3& c, Vec3& normal)
{
    const double x = double(b[0]) - a[0], y = double(b[1]) - a[1], z = double(b[2]) - a[2];
    const double u = double(c[0]) - a[0], v = double(c[1]) - a[1], w = double(c[2]) - a[2];
    return Normalize(normal, y*w - z*v, z*u - x*w, x*v - y*u);
}
}
