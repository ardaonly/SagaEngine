// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEngine/Math/Quat.h"
#include "SagaEngine/Math/MathConstants.h"
#include <algorithm>

namespace SagaEngine::Math
{
/// Exact critically damped step for a target held fixed during dt.
inline void StepSpring(Vec3& position, Vec3& velocity, Vec3 target,
                       float angularFrequency, float dt) noexcept
{
    if (!(dt > 0 && angularFrequency > 0) ||
        !std::isfinite(dt) || !std::isfinite(angularFrequency)) return;
    const double time = dt, omega = angularFrequency;
    const double phase = omega * time;
    const double decay = std::exp(-phase);
    const Vec3 offset = position - target;
    const Vec3 next = target + offset * float((1 + phase) * decay)
                             + velocity * float(time * decay);
    velocity = velocity * float((1 - phase) * decay) - offset * float(omega * phase * decay);
    position = next;
}

struct SwingTwist
{
    Quat swing;
    float twistAngle; // Radians in [-pi, pi].
};

/// Unit quaternion and unit local axis. At an ambiguous 180-degree swing
/// choose zero twist. Recompose with swing * FromAxisAngle(axis, twistAngle).
[[nodiscard]] inline SwingTwist DecomposeSwingTwist(Quat rotation, Vec3 axis) noexcept
{
    float projected = Vec3{rotation.x,rotation.y,rotation.z}.Dot(axis);
    float real = rotation.w;
    if (std::hypot(real, projected) < 1e-7f) return {rotation, 0.f};
    if (real < 0 || (real == 0 && projected < 0)) { real = -real; projected = -projected; }
    const float angle = 2.f * std::atan2(projected, real);
    const auto twist = Quat::FromAxisAngle(axis, angle);
    return {(rotation * twist.Conjugate()).Normalized(), angle};
}
} // namespace SagaEngine::Math
