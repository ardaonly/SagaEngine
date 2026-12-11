// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEngine/Math/Geometry3.h"
#include "SagaEngine/Math/MathSimd.h"
#include <span>

namespace SagaEngine::Math
{
/// Squared distances of finite points to one ordered box, in input order.
/// Independent x/y/z arrays and a disjoint output span, all of equal size.
[[nodiscard]] inline bool DistanceSquaredBatch(Aabb3 box, std::span<const float> x,
    std::span<const float> y, std::span<const float> z, std::span<float> output) noexcept
{
    if (x.size() != y.size() || x.size() != z.size() || x.size() != output.size()) return false;
    const auto delta = [](Simd::Simd4f p, Simd::Simd4f low, Simd::Simd4f high) {
        return Simd::Sub(p, Simd::Max(low, Simd::Min(high, p)));
    };
    const auto lx = Simd::Splat(box.min.x), hx = Simd::Splat(box.max.x);
    const auto ly = Simd::Splat(box.min.y), hy = Simd::Splat(box.max.y);
    const auto lz = Simd::Splat(box.min.z), hz = Simd::Splat(box.max.z);
    std::size_t i = 0;
    for (; x.size() - i >= 4; i += 4)
    {
        const auto dx = delta(Simd::LoadU(x.data()+i), lx, hx);
        const auto dy = delta(Simd::LoadU(y.data()+i), ly, hy);
        const auto dz = delta(Simd::LoadU(z.data()+i), lz, hz);
        const auto xy = Simd::Add(Simd::Mul(dx,dx), Simd::Mul(dy,dy));
        Simd::StoreU(output.data()+i, Simd::Add(xy, Simd::Mul(dz,dz)));
    }
    for (; i < x.size(); ++i) output[i] = box.DistanceSquared({x[i], y[i], z[i]});
    return true;
}
} // namespace SagaEngine::Math
