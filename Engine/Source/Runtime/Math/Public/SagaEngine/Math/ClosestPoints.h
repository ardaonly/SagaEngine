// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEngine/Math/OrientedBox.h"

namespace SagaEngine::Math
{
/// World-space witnesses in argument order. Distance is computed before
/// rounding the witnesses to Vec3. A zero-length segment represents a point.
struct ClosestPair3
{
    Vec3 pointA, pointB;
    double distanceSquared;
};

/// Closed segments, including parallel and overlapping pairs.
/// Returns no result for non-finite input or unrepresentable witnesses.
[[nodiscard]] std::optional<ClosestPair3> ClosestPoints(Segment3 a, Segment3 b) noexcept;

/// Distance to the solid box. A segment crossing the box has zero distance.
/// On a flat minimum the witness is centred on the minimizing interval.
/// Invalid boxes and non-finite inputs return no result.
[[nodiscard]] std::optional<ClosestPair3> ClosestPoints(Segment3 segment, const Obb3& box) noexcept;
} // namespace SagaEngine::Math
