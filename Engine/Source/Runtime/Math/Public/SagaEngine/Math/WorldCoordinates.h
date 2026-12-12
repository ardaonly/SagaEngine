// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEngine/Math/Geometry3.h"
#include "SagaEngine/Math/Transform.h"
#include "SagaEngine/Math/Vec3d.h"
#include <cstdint>

namespace SagaEngine::Math
{
/// One translation-only reference frame per view or local simulation.
/// Store world positions independently of the current frame.
struct WorldOrigin
{
    Vec3d position{};
    std::uint64_t generation{};

    [[nodiscard]] std::optional<Vec3> ToLocal(Vec3d world) const noexcept
    {
        return (world - position).ToFloat();
    }
    [[nodiscard]] std::optional<Vec3d> ToWorld(Vec3 local) const noexcept
    {
        const auto result = position + Vec3d::From(local);
        if (!result.IsFinite()) return {};
        return result;
    }
};

/// Keep both frames for history. A stationary object moves by previous-current
/// in local space. Re-express cached local data once, never the absolute source.
struct OriginShift
{
    WorldOrigin previous, current;

    [[nodiscard]] std::optional<Vec3> Rebase(Vec3 previousLocal) const noexcept
    {
        return ((previous.position - current.position) + Vec3d::From(previousLocal)).ToFloat();
    }
};

/// Snap to the nearest grid point when any axis is at least one step from
/// the current origin. The half-step margin avoids jitter around a snap plane.
/// No mutation on invalid input, exhausted generation or no shift.
[[nodiscard]] std::optional<OriginShift> RebaseNear(
    WorldOrigin& origin, Vec3d focus, double step) noexcept;

/// Double translation, existing unit quaternion and scale conventions.
struct WorldTransform
{
    Vec3d position{};
    Quat rotation = Quat::Identity();
    Vec3 scale = Vec3::One();

    [[nodiscard]] std::optional<Transform> ToLocal(WorldOrigin origin) const noexcept;
    [[nodiscard]] static std::optional<WorldTransform> FromLocal(
        WorldOrigin origin, const Transform& local) noexcept;
};

/// Object bounds in absolute coordinates. Round minima down and maxima up
/// when converting so a float frustum test cannot shrink the box.
struct WorldAabb
{
    Vec3d min, max;
    [[nodiscard]] std::optional<Aabb3> ToLocal(WorldOrigin origin) const noexcept;
};
} // namespace SagaEngine::Math
