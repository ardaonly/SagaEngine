// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/Gameplay/CharacterMotor.h"

#include "SagaEngine/Physics/PhysicsWorld.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace SagaEngine::Gameplay
{
using Math::Quat;
using Math::Vec3;

namespace
{
constexpr float kDegreesToRadians = 3.14159265358979F / 180.0F;
constexpr float kTiny = 1.0e-5F;

struct Motor
{
    const Physics::PhysicsWorld& world;
    const Physics::CollisionShape& shape;
    const CharacterMoveSettings& settings;
    Physics::QueryFilter filter;
    float minUp = 0.0F;  ///< Smallest normal.y that is still ground.
    float skin = 0.0F;
    CharacterMoveResult result;

    void Classify(const Vec3& normal)
    {
        if (normal.y >= minUp)
        {
            // The flattest ground wins when several surfaces hold the character.
            if (!result.grounded || normal.y > result.groundNormal.y) result.groundNormal = normal;
            result.grounded = true;
        }
        else if (normal.y <= -minUp)
            result.hitCeiling = true;
        else
            result.hitWall = true;
    }

    /// Pushes the shape out of whatever it overlaps, deepest first.
    void Depenetrate(Vec3& position)
    {
        std::vector<Physics::Penetration> overlaps;
        for (int pass = 0; pass < 4; ++pass)
        {
            overlaps.clear();
            if (world.Penetrations(shape, position, Quat::Identity(), overlaps, filter) == 0) return;
            const auto deepest = std::max_element(overlaps.begin(), overlaps.end(),
                [](const auto& a, const auto& b) { return a.depth < b.depth; });
            position += deepest->normal * (deepest->depth + skin);
            Classify(deepest->normal);
        }
    }

    /// The plane the character slides along: a wall counts as upright, so
    /// sliding along it never lifts the character.
    [[nodiscard]] Vec3 SlidePlane(const Vec3& normal) const
    {
        if (normal.y >= minUp || normal.y <= -minUp) return normal;
        const auto flat = Vec3{normal.x, 0.0F, normal.z}.TryNormalize(kTiny);
        return flat ? *flat : normal;
    }
};
} // namespace

CharacterMoveResult MoveCharacter(const Physics::PhysicsWorld& world,
                                  const Physics::CollisionShape& shape,
                                  const Vec3& position,
                                  const Vec3& displacement,
                                  const CharacterMoveSettings& settings)
{
    Motor motor{world, shape, settings, {}, 0.0F, 0.0F, {}};
    motor.result.position = position;
    if (!position.IsFinite() || !displacement.IsFinite()) return motor.result;
    motor.filter.mask = settings.mask;
    motor.filter.includeTriggers = false;
    motor.filter.ignoreBody = settings.self;
    motor.minUp = std::cos(std::clamp(settings.maxSlopeDegrees, 0.0F, 89.0F) * kDegreesToRadians);
    motor.skin = std::max(settings.skin, 0.0F);

    Vec3 current = position;
    motor.Depenetrate(current);

    Vec3 remaining = displacement;
    Vec3 previousPlane{};
    bool hasPreviousPlane = false;
    for (int pass = 0; pass < std::max(settings.maxIterations, 1); ++pass)
    {
        const float length = remaining.Length();
        if (!(length > kTiny)) break;
        const auto hit = world.ShapeCast(shape, current, Quat::Identity(), remaining, motor.filter);
        if (!hit.Hit())
        {
            current += remaining;
            remaining = Vec3::Zero();
            break;
        }
        if (hit.startsInside)
        {
            motor.Depenetrate(current);
            continue;
        }
        // Stop a skin short of the surface, then slide what is left along it.
        const float travel = std::max(0.0F, hit.fraction * length - motor.skin);
        current += remaining * (travel / length);
        remaining = remaining * (1.0F - travel / length);
        motor.Classify(hit.normal);
        const Vec3 plane = motor.SlidePlane(hit.normal);
        remaining -= plane * remaining.Dot(plane);
        // In a crease between two surfaces, move only along the crease.
        if (hasPreviousPlane && remaining.Dot(previousPlane) < 0.0F)
        {
            const auto crease = previousPlane.Cross(plane).TryNormalize(kTiny);
            remaining = crease ? *crease * remaining.Dot(*crease) : Vec3::Zero();
        }
        previousPlane = plane;
        hasPreviousPlane = true;
    }

    // Standing still or walking keeps the feet on the ground below, down
    // slopes and small steps too; a jump leaves it.
    if (!(displacement.y > 0.0F))
    {
        const float probe = std::max(settings.groundProbe, 0.0F) + motor.skin;
        const auto ground =
            world.ShapeCast(shape, current, Quat::Identity(), Vec3{0.0F, -probe, 0.0F}, motor.filter);
        if (ground.Hit() && !ground.startsInside && ground.normal.y >= motor.minUp)
        {
            current.y -= std::max(0.0F, ground.fraction * probe - motor.skin);
            motor.Classify(ground.normal);
        }
    }
    motor.Depenetrate(current);
    motor.result.position = current;
    return motor.result;
}

} // namespace SagaEngine::Gameplay
