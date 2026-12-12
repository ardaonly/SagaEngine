// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/Math/WorldCoordinates.h"
#include <algorithm>

namespace SagaEngine::Math
{
namespace
{
bool ValidBasis(Quat rotation, Vec3 scale) noexcept
{
    return scale.IsFinite() && std::abs(rotation.NormSq() - 1.f) <= 1e-4f;
}
} // namespace

std::optional<OriginShift> RebaseNear(WorldOrigin& origin, Vec3d focus, double step) noexcept
{
    if (!origin.position.IsFinite() || !focus.IsFinite() || !std::isfinite(step) ||
        step <= 0 || origin.generation == std::numeric_limits<std::uint64_t>::max()) return {};
    const Vec3d delta = focus - origin.position;
    if (!delta.IsFinite() || std::max({std::abs(delta.x), std::abs(delta.y), std::abs(delta.z)}) < step)
        return {};

    const auto snap = [step](double x) { return std::round(x / step) * step; };
    const Vec3d target{snap(focus.x), snap(focus.y), snap(focus.z)};
    const Vec3d residual = focus - target;
    if (!target.IsFinite() || target == origin.position ||
        std::max({std::abs(residual.x), std::abs(residual.y), std::abs(residual.z)}) >= step) return {};

    const OriginShift shift{origin, {target, origin.generation + 1}};
    origin = shift.current;
    return shift;
}

std::optional<Transform> WorldTransform::ToLocal(WorldOrigin origin) const noexcept
{
    const auto local = origin.ToLocal(position);
    if (!local || !ValidBasis(rotation, scale)) return {};
    return Transform{*local, rotation, scale};
}

std::optional<WorldTransform> WorldTransform::FromLocal(
    WorldOrigin origin, const Transform& local) noexcept
{
    const auto world = origin.ToWorld(local.position);
    if (!world || !ValidBasis(local.rotation, local.scale)) return {};
    return WorldTransform{*world, local.rotation, local.scale};
}

std::optional<Aabb3> WorldAabb::ToLocal(WorldOrigin origin) const noexcept
{
    if (min.x > max.x || min.y > max.y || min.z > max.z) return {};
    const Vec3d lo = min - origin.position, hi = max - origin.position;
    const auto a = lo.ToFloat(), b = hi.ToFloat();
    if (!a || !b) return {};
    constexpr float infinity = std::numeric_limits<float>::infinity();
    const auto down = [](double d, float f) { return f > d ? std::nextafter(f, -infinity) : f; };
    const auto up = [](double d, float f) { return f < d ? std::nextafter(f, infinity) : f; };
    return Aabb3{{down(lo.x, a->x), down(lo.y, a->y), down(lo.z, a->z)},
                 {up(hi.x, b->x), up(hi.y, b->y), up(hi.z, b->z)}};
}
} // namespace SagaEngine::Math
