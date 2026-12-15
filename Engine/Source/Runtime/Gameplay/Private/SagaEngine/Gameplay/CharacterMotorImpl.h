// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEngine/Gameplay/CharacterMotor.h"

#include "SagaEngine/Math/MathConstants.h"

#include <algorithm>
#include <cmath>
#include <optional>
#include <vector>

namespace SagaEngine::Gameplay::Detail
{
using Math::Quat;
using Math::Vec3;

inline constexpr float kTiny = 1.0e-5F;
inline constexpr float kContactTolerance = 1.0e-4F;

template<class World>
struct Motor
{
    const World& world;
    const Physics::CollisionShape& shape;
    const CharacterMoveSettings& settings;
    Physics::QueryFilter filter;
    float minUp = 0.0F;  ///< Smallest normal.y that is still ground.
    float skin = 0.0F;
    CharacterMoveResult result;
    float stepHeight = 0.0F;

    static std::uint32_t Layer(const auto& body)
    {
        if constexpr (requires { body.filter.layer; }) return body.filter.layer;
        else return body.collisionLayer;
    }

    static Physics::ShapeType Shape(const auto& body)
    {
        if constexpr (requires { body.shapeType; }) return body.shapeType;
        else return body.shape.type;
    }

    void Classify(const Vec3& normal)
    {
        if (normal.y >= minUp) return;
        if (normal.y <= -minUp)
            result.hitCeiling = true;
        else
            result.hitWall = true;
    }

    /// A correction must obey the same solid boundaries as an ordinary move.
    /// Ignore only the body we are leaving, in addition to the actor itself.
    void Depenetrate(Vec3& position)
    {
        std::vector<Physics::Penetration> overlaps;
        for (int pass = 0; pass < 4; ++pass)
        {
            overlaps.clear();
            if (world.Penetrations(shape, position, Quat::Identity(), overlaps, filter) == 0) return;
            const auto deepest = std::max_element(overlaps.begin(), overlaps.end(),
                [](const auto& a, const auto& b) { return a.depth < b.depth; });
            const Vec3 normal = deepest->normal;
            Classify(normal);
            float travel = deepest->depth + skin;
            const auto hit = world.CastMotion(shape, position, Quat::Identity(),
                                              normal * travel, filter, deepest->body);
            if (hit.Hit())
            {
                Classify(hit.normal);
                const float available = hit.fraction * travel;
                // Skin is optional. Only a blocked physical overlap is a crush.
                if (available + kContactTolerance < deepest->depth)
                {
                    position += normal * std::max(0.0F, available - skin);
                    result.position = position;
                    result.crushed = true;
                    return;
                }
                travel = std::min(available, deepest->depth);
            }
            position += normal * travel;
        }
    }

    [[nodiscard]] Physics::ShapeCastHit Cast(Vec3 from, Vec3 delta) const
    {
        return world.CastMotion(shape, from, Quat::Identity(), delta, filter);
    }

    /// The support has already moved in the world. Sweep the rider along
    /// the chord between the old and new poses before applying player input.
    void Carry(Vec3& current)
    {
        const auto& previous = settings.support;
        if (previous.body == Physics::BodyId::kInvalid || previous.body == filter.ignoreBody ||
            previous.characterPosition != current) return;
        const auto body = world.GetBody(previous.body);
        if (!body || body->isTrigger || body->type != Physics::BodyType::Kinematic ||
            !(Layer(*body) & filter.mask)) return;
        Vec3 offset = current + previous.blockedTravel - previous.platformPosition;
        if (body->rotation != previous.platformRotation)
            offset = body->rotation.Rotate(previous.platformRotation.Conjugate().Rotate(offset));
        const Vec3 delta = body->position + offset - current;
        const float length = delta.Length();
        if (!std::isfinite(length) || length <= kTiny) return;
        const auto hit = world.CastMotion(shape, current, Quat::Identity(), delta, filter, previous.body);
        if (!hit.Hit())
        {
            result.supportTravel = delta;
            current += delta;
            return;
        }
        Classify(hit.normal);
        const Vec3 contact = current + delta * hit.fraction;
        result.supportTravel = delta * std::max(0.0F, hit.fraction - skin/length);
        current += result.supportTravel;

        // Test the actual contact pose, without the optional skin. Once a
        // lift passes the capsule centre, the minimum translation may flip
        // downwards. Keep the original side until there is room again.
        std::vector<Physics::Penetration> overlaps;
        if (!world.Penetrations(shape, contact, Quat::Identity(), overlaps, filter)) return;
        for (const auto& overlap : overlaps)
        {
            if (overlap.body != previous.body || overlap.depth <= kContactTolerance) continue;
            const Vec3 remaining = delta - result.supportTravel;
            result.support = {previous.body,current,body->position,body->rotation,
                              hit.normal * remaining.Dot(hit.normal)};
            result.position = current;
            result.crushed = true;
            return;
        }
    }

    /// A capsule approaching a box edge touches the corner first. Its radial
    /// contact normal can be much steeper than the tread. Confirm an actual
    /// walkable face immediately inside that edge, never a different body.
    [[nodiscard]] std::optional<Vec3> TreadNormal(const Physics::ShapeCastHit& hit) const
    {
        const auto body = world.GetBody(hit.body);
        if (hit.normal.y <= 0 || !body || Shape(*body) != Physics::ShapeType::Box) return {};
        const Vec3 inset{hit.normal.x,0,hit.normal.z};
        const auto top = world.Raycast(hit.point - inset*0.001F + Vec3{0,0.01F,0},
                                       {0,-1,0},0.02F,filter);
        if (top.body == hit.body && top.normal.y >= minUp &&
            std::abs(top.point.y-hit.point.y) <= 0.002F) return top.normal;
        return {};
    }

    [[nodiscard]] Physics::ShapeCastHit Floor(Vec3 from, float distance) const
    {
        auto hit = Cast(from, {0,-distance,0});
        if (!hit.Hit() || hit.normal.y >= 1.0F) return hit;
        if (stepHeight > 0)
            if (const auto top = TreadNormal(hit)) hit.normal = *top;
        return hit.normal.y >= minUp ? hit : Physics::ShapeCastHit{};
    }

    /// A step must be clear along all three legs and end on a higher tread.
    /// Check the actual witness points, not the height gained by the capsule
    /// centre, which can be much smaller when taking short strides.
    bool TryStep(Vec3& current, Vec3 remaining, Physics::ShapeCastHit& obstacle)
    {
        if (stepHeight <= 0 || obstacle.normal.y < 0 || obstacle.normal.y >= 1.0F-kTiny) return false;
        const Vec3 forward{remaining.x,0,remaining.z};
        if (forward.LengthSq() <= kTiny*kTiny) return false;
        const auto below = Floor(current, std::max(settings.groundProbe,0.0F)+skin+kTiny);
        if (!below.Hit()) return false;
        // During short strides the foot may still be rounding the same
        // tread edge. Only continue over an already confirmed flat top.
        const bool onEdge = below.body == obstacle.body &&
                            below.normal.y >= 1.0F-kTiny && obstacle.normal.y < below.normal.y;
        if (!onEdge && below.body == obstacle.body) return false;
        if (!onEdge && obstacle.normal.y >= minUp)
        {
            // A rounded capsule can otherwise roll onto a low vertical riser
            // via slope projection, bypassing the step budget or headroom test.
            const auto tread = TreadNormal(obstacle);
            if (!tread || tread->y < 1.0F-kTiny || obstacle.point.y <= below.point.y+kTiny)
                return false;
            obstacle.normal = Vec3{obstacle.normal.x,0,obstacle.normal.z}.NormalizedOrZero(kTiny);
        }
        // A low ceiling can leave room for a smaller step than the budget.
        float lift = stepHeight + skin;
        const auto ceiling = Cast(current,{0,lift,0});
        if (ceiling.Hit()) lift = lift*ceiling.fraction-skin;
        if (lift <= kTiny) return false;
        const Vec3 up{0,lift,0};
        if (Cast(current+up,forward).Hit()) return false;
        const Vec3 over = current + up + forward;
        const auto landing = Floor(over,lift+skin);
        if (!landing.Hit() || landing.body != obstacle.body) return false;
        const float rise = landing.point.y - below.point.y;
        if ((!onEdge && rise <= kTiny) || rise > stepHeight+kTiny) return false;
        // A rounded foot may clear the corner before the whole capsule
        // fits on the tread. Require headroom for the final standing pose.
        const float feet = current.y + shape.offset.y - shape.params.x - shape.params.y;
        if (landing.point.y + skin - feet > lift + kTiny) return false;
        current = over;
        current.y -= std::max(0.0F,landing.fraction*(lift+skin)-skin);
        result.steppedUp = rise > kTiny;
        return true;
    }

    void Finish(Vec3& current, float probe)
    {
        // Only the final support counts. A collision earlier in the move
        // cannot keep a rider grounded after walking off the platform.
        result.grounded = false;
        result.groundNormal = {0,1,0};
        if (probe > 0)
        {
            const auto ground = Floor(current,probe);
            if (ground.Hit())
            {
                current.y -= std::max(0.0F,ground.fraction*probe-skin);
                result.grounded = true;
                result.groundNormal = ground.normal;
                result.groundBody = ground.body;
                const auto body = world.GetBody(ground.body);
                if (body && body->type == Physics::BodyType::Kinematic)
                    result.support = {ground.body,current,body->position,body->rotation};
            }
        }
        result.position = current;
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

template<class World>
CharacterMoveResult MoveCharacterImpl(const World& world,
                                      const Physics::CollisionShape& shape,
                                      const Vec3& position,
                                      const Vec3& displacement,
                                      const CharacterMoveSettings& settings)
{
    Motor<World> motor{world, shape, settings, {}, 0.0F, 0.0F, {}};
    motor.result.position = position;
    if (!position.IsFinite() || !displacement.IsFinite() || !(position+displacement).IsFinite() ||
        !std::isfinite(settings.skin) || !std::isfinite(settings.groundProbe) ||
        !std::isfinite(settings.maxStepHeight) || !std::isfinite(settings.maxSlopeDegrees))
        return motor.result;
    motor.filter.mask = settings.mask;
    motor.filter.includeTriggers = false;
    motor.filter.ignoreBody = settings.self;
    motor.minUp = std::cos(Math::DegreesToRadians(std::clamp(settings.maxSlopeDegrees, 0.0F, 89.0F)));
    motor.skin = std::max(settings.skin, 0.0F);

    if (shape.type == Physics::ShapeType::Capsule)
        motor.stepHeight = std::max(settings.maxStepHeight,0.0F);
    Vec3 current = position;
    motor.Carry(current);
    if (motor.result.crushed) return motor.result;
    motor.Depenetrate(current);
    if (motor.result.crushed) return motor.result;
    const float probe = std::max(settings.groundProbe,0.0F) + motor.skin + kTiny;
    const bool walking = displacement.y <= 0 && motor.stepHeight > 0 &&
                         motor.Floor(current,probe).Hit();

    Vec3 remaining = displacement;
    Vec3 previousPlane{};
    bool hasPreviousPlane = false;
    for (int pass = 0; pass < std::max(settings.maxIterations, 1); ++pass)
    {
        const float length = remaining.Length();
        if (!(length > kTiny)) break;
        auto hit = motor.Cast(current,remaining);
        if (!hit.Hit())
        {
            current += remaining;
            remaining = Vec3::Zero();
            break;
        }
        // Stop a skin short of the surface, then slide what is left along it.
        const float travel = std::max(0.0F, hit.fraction * length - motor.skin);
        current += remaining * (travel / length);
        remaining = remaining * (1.0F - travel / length);
        if (walking && motor.TryStep(current,remaining,hit)) break;
        motor.Classify(hit.normal);
        const Vec3 plane = motor.SlidePlane(hit.normal);
        remaining = remaining.Slide(plane);
        // In a crease between two surfaces, move only along the crease.
        if (hasPreviousPlane && remaining.Dot(previousPlane) < 0.0F)
        {
            const auto crease = previousPlane.Cross(plane).TryNormalize(kTiny);
            remaining = crease ? remaining.Project(*crease) : Vec3::Zero();
        }
        previousPlane = plane;
        hasPreviousPlane = true;
    }

    motor.Depenetrate(current);
    if (motor.result.crushed) return motor.result;
    const float reach = walking ? std::max(probe,motor.stepHeight+motor.skin+kTiny) : probe;
    motor.Finish(current, displacement.y > 0 ? 0.0F : reach);
    return motor.result;
}

} // namespace SagaEngine::Gameplay::Detail
