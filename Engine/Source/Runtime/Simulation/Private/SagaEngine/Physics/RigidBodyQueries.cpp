// SPDX-License-Identifier: MPL-2.0
#include "RigidBodyQueries.h"
#include "RigidBodyContacts.h"

#include <Jolt/Physics/Body/Body.h>
#include <Jolt/Geometry/RayAABox.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Collision/RayCast.h>
#include <Jolt/Physics/Collision/ShapeCast.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/Physics/Collision/Shape/RotatedTranslatedShape.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace SagaEngine::Physics::Detail
{
namespace
{
using Math::Vec3;
using Math::Quat;
constexpr float TouchTolerance = 1.e-6f;

JPH::Vec3 Native(Vec3 v) { return {v.x, v.y, v.z}; }
Vec3 Saga(const auto& v) { return {float(v.GetX()), float(v.GetY()), float(v.GetZ())}; }
BodyId Id(const JPH::Body& b) { return BodyId(std::uint32_t(b.GetUserData())); }

JPH::RMat44 Pose(Vec3 position, Quat rotation)
{
    const auto q = rotation.Normalized();
    return JPH::RMat44::sRotationTranslation({q.x, q.y, q.z, q.w}, JPH::RVec3(Native(position)));
}

Vec3 Normal(const JPH::CollideShapeResult& hit)
{
    return Saga(-hit.mPenetrationAxis.NormalizedOr(JPH::Vec3::sAxisY()));
}

// Queries select layers, independently of the pairwise simulation mask.
class Bodies final : public JPH::BodyFilter
{
public:
    explicit Bodies(const QueryFilter& filter, BodyId support = BodyId::kInvalid)
        : m_filter(filter), m_support(support) {}

    bool ShouldCollideLocked(const JPH::Body& b) const override
    {
        const auto id = Id(b);
        return id != m_filter.ignoreBody && id != m_support &&
            (m_filter.includeTriggers || !b.IsSensor()) &&
            (m_filter.mask & LayerFilter::Read(b.GetCollisionGroup()).layer) != 0;
    }
private:
    QueryFilter m_filter;
    BodyId m_support;
};

// Match PhysicsWorld's exit-surface convention for round shapes. The current
// offset wrapper translates the centre of mass without rotating the primitive.
bool InsideRoundShape(const JPH::Shape* shape, JPH::RVec3Arg center, JPH::QuatArg rotation,
                      JPH::RVec3Arg origin)
{
    if (shape->GetSubType() == JPH::EShapeSubType::RotatedTranslated)
        shape = static_cast<const JPH::RotatedTranslatedShape*>(shape)->GetInnerShape();
    auto p = JPH::Vec3(origin - center);
    if (shape->GetSubType() == JPH::EShapeSubType::Sphere)
    {
        const float radius = static_cast<const JPH::SphereShape*>(shape)->GetRadius();
        return p.LengthSq() < radius * radius;
    }
    if (shape->GetSubType() != JPH::EShapeSubType::Capsule) return false;
    const auto* capsule = static_cast<const JPH::CapsuleShape*>(shape);
    const float h = capsule->GetHalfHeightOfCylinder();
    p = rotation.Conjugated() * p;
    p.SetY(p.GetY() - std::clamp(p.GetY(), -h, h));
    return p.LengthSq() < capsule->GetRadius() * capsule->GetRadius();
}

class NearestRay final : public JPH::CastRayCollector
{
public:
    NearestRay(const JPH::RRayCast& ray, float distance) : m_ray(ray), m_distance(distance)
    {
        result.distance = distance;
    }

    void OnBody(const JPH::Body& b) override
    {
        m_id = Id(b);
        m_insideRound = InsideRoundShape(b.GetShape(), b.GetCenterOfMassPosition(),
                                         b.GetRotation(), m_ray.mOrigin);
    }

    void Select(const RayBody& body)
    {
        m_id = body.id;
        SetContext(&body.shape);
        m_insideRound = InsideRoundShape(body.shape.mShape, body.shape.mShapePositionCOM,
                                         body.shape.mShapeRotation, m_ray.mOrigin);
    }

    void AddHit(const JPH::RayCastResult& hit) override
    {
        const float t = hit.mFraction;
        if (t < 0 || t >= 1 || (t == 0 && m_insideRound)) return;
        if (t > m_best || (t == m_best && m_id >= result.body)) return;
        const auto point = m_ray.GetPointOnRay(t);
        result = {m_id, Saga(point), Saga(GetContext()->GetWorldSpaceSurfaceNormal(hit.mSubShapeID2, point)),
                  t * m_distance};
        m_best = t;
        // Leave equal fractions visible for the stable Saga ID tie break.
        UpdateEarlyOutFraction(std::nextafter(t, 1.f));
    }
    RaycastHit result;
private:
    const JPH::RRayCast& m_ray;
    const float m_distance;
    float m_best = 1;
    bool m_insideRound{};
    BodyId m_id{};
};

struct NearestProbe
{
    Vec3 displacement;
    bool motion;
    ShapeCastHit result{};

    bool Consider(BodyId id, const JPH::CollideShapeResult& hit, float t)
    {
        if (t < 0 || t > 1 || t > result.fraction) return false;
        if (t == result.fraction && result.Hit() && id >= result.body) return false;
        const auto normal = Normal(hit);
        if (motion && t == 0 && displacement.Dot(normal) >= 0) return false;
        result = {id, t, normal, Saga(hit.mContactPointOn2), t == 0};
        return true;
    }
};

struct AllProbes
{
    std::vector<ShapeCastHit>& out;

    bool Consider(BodyId id, const JPH::CollideShapeResult& hit, float t)
    {
        if (t >= 0 && t <= 1)
            out.push_back({id, t, Normal(hit), Saga(hit.mContactPointOn2), t == 0});
        return false; // Do not shorten the broadphase search.
    }
};

template<class Results>
class Sweep final : public JPH::CastShapeCollector
{
public:
    explicit Sweep(Results& results) : m_results(results) {}
    void OnBody(const JPH::Body& b) override { m_id = Id(b); }
    void AddHit(const JPH::ShapeCastResult& hit) override
    {
        if (m_results.Consider(m_id, hit, hit.mFraction))
            UpdateEarlyOutFraction(std::nextafter(hit.mFraction, 2.f));
    }
private:
    Results& m_results;
    BodyId m_id{};
};

template<class Callback>
class Contacts final : public JPH::CollideShapeCollector
{
public:
    explicit Contacts(Callback& callback) : m_callback(callback) {}
    void OnBody(const JPH::Body& b) override { m_id = Id(b); }
    void AddHit(const JPH::CollideShapeResult& hit) override
    {
        if (hit.mPenetrationDepth >= -TouchTolerance) m_callback(m_id, hit);
    }
private:
    Callback& m_callback;
    BodyId m_id{};
};

void AtPose(const JPH::NarrowPhaseQuery& query, const JPH::Shape& probe,
            JPH::RMat44Arg pose, const Bodies& bodies, auto callback)
{
    // A zero-radius box can give GJK a degenerate simplex at exact face contact.
    // Request a small separation band, then discard separated pairs in Contacts.
    JPH::CollideShapeSettings settings;
    settings.mMaxSeparationDistance = 1.e-4f;
    Contacts collector(callback);
    query.CollideShape(&probe, JPH::Vec3::sReplicate(1), pose.PreTranslated(probe.GetCenterOfMass()),
                       settings, JPH::RVec3::sZero(), collector, {}, {}, bodies);
}
} // namespace

static RaycastHit Trace(Vec3 origin, Vec3 direction, float distance, auto&& cast)
{
    const auto unit = direction.TryNormalize(1.e-8f);
    if (!unit || !origin.IsFinite() || !(distance > 0) || !std::isfinite(distance) ||
        !(origin + *unit * distance).IsFinite())
        throw std::invalid_argument("Invalid ray origin, direction or range");
    const JPH::RRayCast ray(JPH::RVec3(Native(origin)), Native(*unit * distance));
    NearestRay nearest(ray, distance);
    JPH::RayCastSettings settings;
    settings.mBackFaceModeConvex = JPH::EBackFaceMode::CollideWithBackFaces;
    cast(ray, settings, nearest);
    return nearest.result;
}

RaycastHit CastRay(const JPH::NarrowPhaseQuery& query, Vec3 origin, Vec3 direction,
                   float distance, const QueryFilter& filter)
{
    return Trace(origin, direction, distance, [&](const auto& ray, const auto& settings, auto& nearest) {
        query.CastRay(ray, settings, nearest, {}, {}, Bodies(filter));
    });
}

RaycastHit CastRay(std::span<const RayBody> bodies, Vec3 origin, Vec3 direction,
                   float distance, const QueryFilter& filter)
{
    return Trace(origin, direction, distance, [&](const auto& ray, const auto& settings, auto& nearest) {
        const JPH::RayInvDirection inverse(ray.mDirection);
        for (const auto& body : bodies)
        {
            if (body.id == filter.ignoreBody || !(body.layer & filter.mask) ||
                (body.trigger && !filter.includeTriggers)) continue;
            const auto bounds = body.shape.GetWorldSpaceBounds();
            if (JPH::RayAABox(JPH::Vec3(ray.mOrigin), inverse, bounds.mMin, bounds.mMax) > 1.f)
                continue;
            nearest.Select(body);
            body.shape.CastRay(ray, settings, nearest);
        }
    });
}

static void RunSweep(const JPH::NarrowPhaseQuery& query, const JPH::Shape& probe,
                     Vec3 position, Quat rotation, Vec3 displacement, const Bodies& bodies,
                     auto& results)
{
    if (!displacement.IsFinite() || !(position + displacement).IsFinite())
        throw std::invalid_argument("Invalid shape displacement");
    const auto pose = Pose(position, rotation);
    if (displacement.LengthSq() == 0)
    {
        AtPose(query, probe, pose, bodies, [&](BodyId id, const auto& hit) {
            results.Consider(id, hit, 0);
        });
    }
    else
    {
        const auto cast = JPH::RShapeCast::sFromWorldTransform(
            &probe, JPH::Vec3::sReplicate(1), pose, Native(displacement));
        JPH::ShapeCastSettings settings;
        settings.mReturnDeepestPoint = true;
        settings.mBackFaceModeConvex = JPH::EBackFaceMode::CollideWithBackFaces;
        Sweep collector(results);
        query.CastShape(cast, settings, JPH::RVec3::sZero(), collector, {}, {}, bodies);
    }
}

ShapeCastHit SweepProbe(const JPH::NarrowPhaseQuery& query, const JPH::Shape& probe,
                        Vec3 position, Quat rotation, Vec3 displacement,
                        const QueryFilter& filter, bool motion, BodyId support)
{
    NearestProbe nearest{displacement, motion};
    RunSweep(query, probe, position, rotation, displacement, Bodies(filter, support), nearest);
    return nearest.result;
}

std::uint32_t SweepAll(const JPH::NarrowPhaseQuery& query, const JPH::Shape& probe,
                       Vec3 position, Quat rotation, Vec3 displacement, const QueryFilter& filter,
                       std::vector<ShapeCastHit>& out)
{
    const auto start = out.size();
    AllProbes results{out};
    RunSweep(query, probe, position, rotation, displacement, Bodies(filter), results);
    // A mesh may report many triangles. Keep the closest hit on each
    // body without touching any hits the caller had already appended.
    const auto first = out.begin() + start;
    std::sort(first, out.end(), [](const auto& a, const auto& b) {
        return a.body == b.body ? a.fraction < b.fraction : a.body < b.body;
    });
    out.erase(std::unique(first, out.end(), [](const auto& a, const auto& b) {
        return a.body == b.body;
    }), out.end());
    std::sort(out.begin() + start, out.end(), [](const auto& a, const auto& b) {
        return a.fraction == b.fraction ? a.body < b.body : a.fraction < b.fraction;
    });
    return static_cast<std::uint32_t>(out.size() - start);
}

std::uint32_t CollectOverlaps(const JPH::NarrowPhaseQuery& query, const JPH::Shape& probe,
                              Vec3 position, Quat rotation, const QueryFilter& filter,
                              std::vector<BodyId>& out)
{
    const auto start = out.size();
    AtPose(query, probe, Pose(position, rotation), Bodies(filter),
           [&](BodyId id, const auto&) { out.push_back(id); });
    auto first = out.begin() + start;
    std::sort(first, out.end());
    out.erase(std::unique(first, out.end()), out.end());
    return static_cast<std::uint32_t>(out.size() - start);
}

std::uint32_t CollectOverlaps(const JPH::NarrowPhaseQuery& query, const JPH::Shape& probe,
                              Vec3 position, Quat rotation, const QueryFilter& filter,
                              std::vector<Penetration>& out)
{
    const auto start = out.size();
    AtPose(query, probe, Pose(position, rotation), Bodies(filter),
           [&](BodyId id, const auto& hit) {
               if (hit.mPenetrationDepth > TouchTolerance)
                   out.push_back({id, Normal(hit), hit.mPenetrationDepth});
           });
    auto first = out.begin() + start;
    std::sort(first, out.end(), [](const auto& a, const auto& b) {
        return a.body == b.body ? a.depth > b.depth : a.body < b.body;
    });
    out.erase(std::unique(first, out.end(), [](const auto& a, const auto& b) {
        return a.body == b.body;
    }), out.end());
    return static_cast<std::uint32_t>(out.size() - start);
}
} // namespace SagaEngine::Physics::Detail
