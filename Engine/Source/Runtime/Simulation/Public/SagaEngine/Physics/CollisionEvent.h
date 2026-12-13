// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEngine/Physics/PhysicsTypes.h"

#include <array>

namespace SagaEngine::Physics
{
/// A pair interacts only when each side accepts at least one layer of the other.
/// A zero mask disables both physical response and sensor events.
struct CollisionFilter
{
    std::uint32_t layer = 1;
    std::uint32_t mask = ~0u;

    [[nodiscard]] constexpr bool Allows(CollisionFilter other) const noexcept
    {
        return (layer & other.mask) != 0 && (other.layer & mask) != 0;
    }
};

enum class ContactPhase { Enter, Stay, Exit };

struct ContactBody
{
    BodyId id{};
    std::uint32_t userData{};
    CollisionFilter filter{};
    bool isTrigger{};
};

/// One record per pair per fixed step, ordered by Saga ID. Switching between
/// solid and sensor contact produces Exit then Enter. Exit preserves the last
/// geometry and tags even when either handle has already been destroyed.
struct CollisionEvent
{
    std::uint64_t step{};
    ContactPhase phase{};
    ContactBody a{}, b{};
    Math::Vec3 normal{}; // World-space direction from A towards B.
    float depth{};
    /// True for a predicted solid impact within this tick. Other constraints
    /// may still prevent the impact. Depth is zero for these contacts.
    bool speculative{};
    std::array<Math::Vec3, 4> points{}; // Midpoints of the two contact surfaces.
    std::uint32_t pointCount{};
    /// Pre-solve estimate in N s for the reported manifold, not a solver readback.
    /// Zero for sensors, exits and dormant pairs.
    float estimatedNormalImpulse{};

    [[nodiscard]] bool IsTrigger() const noexcept { return a.isTrigger || b.isTrigger; }
};
} // namespace SagaEngine::Physics
