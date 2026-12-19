// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/Physics/RigidBodyWorld.h"
#include "SagaEngine/Math/HeightField.h"
#include "ColliderAssetInternal.h"
#include "RigidBodyContacts.h"
#include "RigidBodyQueries.h"
#include "RigidBodyJoints.h"
#include "RigidBodyVehicle.h"

#include <Jolt/Jolt.h>
#include <Jolt/RegisterTypes.h>
#include <Jolt/Core/Factory.h>
#include <Jolt/Core/JobSystemThreadPool.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Collision/BroadPhase/BroadPhaseLayerInterfaceTable.h>
#include <Jolt/Physics/Collision/BroadPhase/ObjectVsBroadPhaseLayerFilterTable.h>
#include <Jolt/Physics/Collision/ObjectLayerPairFilterTable.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>

#include <Jolt/Physics/Collision/Shape/RotatedTranslatedShape.h>
#include <Jolt/Physics/Body/BodyLock.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <limits>
#include <unordered_map>
#include <cstdarg>
#include <cstdio>
#include <stdexcept>
#include <utility>
#include <type_traits>
#include <vector>

namespace SagaEngine::Physics
{
namespace
{
using Math::Vec3;
using Math::Quat;
constexpr JPH::ObjectLayer StaticLayer = 0, MovingLayer = 1;

void Trace(const char* format, ...)
{
    va_list args;
    va_start(args, format);
    std::vfprintf(stderr, format, args);
    va_end(args);
    std::fputc('\n', stderr);
}

// Jolt's allocator, factory and type registry are shared across scene reloads.
// Initialise before constructing even the first Jolt container.
struct Runtime
{
    JPH::TraceFunction previous = JPH::Trace;

    Runtime()
    {
        if (!JPH::VerifyJoltVersionID())
            throw std::runtime_error("Jolt library and header settings differ");
        if (JPH::Factory::sInstance)
            throw std::runtime_error("Jolt already has a factory owner");
        JPH::RegisterDefaultAllocator();
        JPH::Factory::sInstance = new JPH::Factory();
        JPH::Trace = Trace;
        JPH::RegisterTypes();
    }

    ~Runtime()
    {
        JPH::UnregisterTypes();
        delete JPH::Factory::sInstance;
        JPH::Factory::sInstance = nullptr;
        JPH::Trace = previous;
    }
};

JPH::Vec3 ToJolt(Math::Vec3 v) { return {v.x, v.y, v.z}; }
JPH::Quat ToJolt(Math::Quat q) { return {q.x, q.y, q.z, q.w}; }

Vec3 FromJolt(const auto& v) { return {float(v.GetX()), float(v.GetY()), float(v.GetZ())}; }

bool ValidRotation(Quat q)
{
    const float n = q.Dot(q);
    return std::isfinite(n) && n > 1.e-10f;
}

bool Valid(const RigidBodyDesc& d)
{
    if (d.type != BodyType::Static && d.type != BodyType::Dynamic && d.type != BodyType::Kinematic)
        return false;
    if (d.type == BodyType::Dynamic && (!std::isfinite(d.mass) || d.mass <= 0)) return false;
    return d.position.IsFinite() && ValidRotation(d.rotation) && d.velocity.IsFinite() &&
           d.angularVelocity.IsFinite() && std::isfinite(d.gravityScale) &&
           std::isfinite(d.friction) && d.friction >= 0 &&
           d.restitution >= 0 && d.restitution <= 1 &&
           std::isfinite(d.linearDamping) && d.linearDamping >= 0 &&
           std::isfinite(d.angularDamping) && d.angularDamping >= 0;
}

JPH::RefConst<JPH::Shape> MakeShape(const CollisionShape& shape)
{
    const Vec3 p = shape.params;
    if (!p.IsFinite() || !shape.offset.IsFinite() || p.x <= 0) return nullptr;
    JPH::RefConst<JPH::Shape> result;
    switch (shape.type)
    {
        case ShapeType::Box:
            if (p.y <= 0 || p.z <= 0) return nullptr;
            result = new JPH::BoxShape(ToJolt(p), 0.f);
            break;
        case ShapeType::Sphere:
            result = new JPH::SphereShape(p.x);
            break;
        case ShapeType::Capsule:
            if (p.y < 0) return nullptr;
            if (p.y == 0) result = new JPH::SphereShape(p.x);
            else result = new JPH::CapsuleShape(p.y, p.x);
            break;
        default: return nullptr;
    }
    if (shape.offset != Vec3{})
        result = new JPH::RotatedTranslatedShape(ToJolt(shape.offset), JPH::Quat::sIdentity(), result.GetPtr());
    return result;
}

// Jolt may reuse body slots and wrap its sequence number. Keep Saga handles
// independent of that storage and reserve zero permanently, including on wrap.
BodyId NextHandle()
{
    static std::atomic<std::uint64_t> next{1};
    const auto value = next.fetch_add(1, std::memory_order_relaxed);
    return value <= std::numeric_limits<std::uint32_t>::max()
        ? static_cast<BodyId>(value) : BodyId::kInvalid;
}

struct StepGuard
{
    bool& running;
    explicit StepGuard(bool& flag) : running(flag)
    {
        if (running) throw std::logic_error("Recursive physics step");
        running = true;
    }
    ~StepGuard() { running = false; }
};

struct Entry
{
    JPH::BodyID native;
    BodyType type;
    float mass;
    bool fixedRotation;
    bool allowSleep;
    ShapeType shapeType;
    bool targeted = false;
    std::uint64_t changedAt = 0;
    std::unique_ptr<Detail::RigidBodyVehicle> vehicle{};
};
} // namespace

void Detail::EnsureJolt()
{
    static Runtime runtime;
}

JPH::RefConst<JPH::Shape> Detail::MakePrimitive(const CollisionShape& shape)
{
    return MakeShape(shape);
}

struct RigidBodyWorld::Impl
{
    JPH::BroadPhaseLayerInterfaceTable layers{2, 2};
    JPH::ObjectLayerPairFilterTable pairs{2};
    std::unique_ptr<JPH::ObjectVsBroadPhaseLayerFilterTable> filter;
    JPH::TempAllocatorImplWithMallocFallback scratch{16 * 1024 * 1024};
    JPH::JobSystemThreadPool jobs;
    JPH::RefConst<Detail::LayerFilter> masks = new Detail::LayerFilter();
    std::unique_ptr<Detail::RigidBodyContacts> contacts;
    std::vector<CollisionEvent> events;
    std::shared_ptr<ContactListener> listener;
    bool running = false;
    std::uint64_t tick = 0;
    JPH::PhysicsSystem world;
    Detail::RigidBodyJoints joints{world};
    JPH::BodyInterface& bodies = world.GetBodyInterface();
    std::unordered_map<BodyId, Entry> entries;
    std::vector<BodyId> targets;
    std::uint32_t capacity;
    const double seconds;
    const int collisionSteps;
    double accumulator = 0;

    explicit Impl(RigidBodyWorldConfig config)
        : jobs(JPH::cMaxPhysicsJobs, JPH::cMaxPhysicsBarriers, config.workers), capacity(config.capacity),
          seconds(1.0 / config.tickRateHz), collisionSteps(config.collisionSteps)
    {
        layers.MapObjectToBroadPhaseLayer(StaticLayer, JPH::BroadPhaseLayer(0));
        layers.MapObjectToBroadPhaseLayer(MovingLayer, JPH::BroadPhaseLayer(1));
        pairs.EnableCollision(StaticLayer, MovingLayer);
        pairs.EnableCollision(MovingLayer, MovingLayer);
        filter = std::make_unique<JPH::ObjectVsBroadPhaseLayerFilterTable>(layers, 2, pairs, 2);
        world.Init(capacity, 0, std::max(1024u, capacity * 8), std::max(1024u, capacity * 4),
                   layers, *filter, pairs);
        world.SetGravity({0, config.gravity, 0});
        if (config.collectContactEvents)
        {
            contacts = std::make_unique<Detail::RigidBodyContacts>(float(seconds) / float(collisionSteps));
            world.SetContactListener(contacts.get());
        }
        entries.reserve(capacity);
    }

    Entry* Find(BodyId id)
    {
        const auto it = entries.find(id);
        return it == entries.end() ? nullptr : &it->second;
    }

    template<class Desc>
    JointId Connect(BodyId a, BodyId b, const Desc& desc)
    {
        const auto* first = Find(a);
        const auto* second = Find(b);
        if (a == b || !first || !second ||
            (first->type != BodyType::Dynamic && second->type != BodyType::Dynamic))
            return JointId::Invalid;
        if constexpr (!std::is_same_v<Desc, DistanceJoint>)
            if ((first->type == BodyType::Dynamic && first->fixedRotation) ||
                (second->type == BodyType::Dynamic && second->fixedRotation)) return JointId::Invalid;
        return joints.Add({a, b}, first->native, second->native, desc);
    }

    Entry* Dynamic(BodyId id)
    {
        auto* entry = Find(id);
        return entry && entry->type == BodyType::Dynamic ? entry : nullptr;
    }

    void WakeNeighbours(const Entry& entry)
    {
        auto bounds = bodies.GetTransformedShape(entry.native).GetWorldSpaceBounds();
        bounds.ExpandBy(JPH::Vec3::sReplicate(0.02f));
        bodies.ActivateBodiesInAABox(bounds, {}, JPH::SpecifiedObjectLayerFilter(MovingLayer));
    }

    void StopTarget(Entry& entry)
    {
        if (!entry.targeted) return;
        bodies.SetLinearAndAngularVelocity(entry.native, JPH::Vec3::sZero(), JPH::Vec3::sZero());
        entry.targeted = false;
    }
};

RigidBodyWorld::RigidBodyWorld(RigidBodyWorldConfig config)
{
    if (!config.tickRateHz || !config.capacity || config.capacity > 65536 || config.workers < 0 ||
        config.workers > 32 || config.collisionSteps < 1 || config.collisionSteps > 16 || !std::isfinite(config.gravity))
        throw std::invalid_argument("Invalid rigid body tick rate, collision steps, capacity, worker count or gravity");
    Detail::EnsureJolt();
    m_impl = std::make_unique<Impl>(config);
}

RigidBodyWorld::~RigidBodyWorld() = default;

BodyId RigidBodyWorld::AddBody(const RigidBodyDesc& desc)
{
    return AddCollider(desc, nullptr);
}

BodyId RigidBodyWorld::AddTerrain(const Math::HeightField& field,
    const Math::WorldOrigin& origin, CollisionFilter filter, std::uint32_t userData)
{
    const auto anchor = origin.ToLocal(field.Anchor());
    if (!anchor) return BodyId::kInvalid;
    RigidBodyDesc desc;
    desc.type = BodyType::Static;
    desc.position = *anchor;
    desc.collisionLayer = filter.layer;
    desc.collisionMask = filter.mask;
    desc.userData = userData;
    desc.restitution = 0;
    if (m_impl->entries.size() >= m_impl->capacity) return BodyId::kInvalid;
    const auto asset = ColliderAsset::HeightField(field);
    return AddAsset(desc, asset, asset.Version());
}

BodyId RigidBodyWorld::AddAsset(RigidBodyDesc desc, const ColliderAsset& asset,
                               ColliderVersion expected)
{
    if (!asset || asset.Version() != expected || !asset.Supports(desc.type) ||
        !asset.m_data->Fits(desc.position)) return BodyId::kInvalid;
    desc.shape.type = expected.type;
    return AddCollider(desc, &asset);
}

BodyId RigidBodyWorld::AddCollider(const RigidBodyDesc& desc, const ColliderAsset* asset)
{
    if (!Valid(desc) || m_impl->entries.size() >= m_impl->capacity) return BodyId::kInvalid;
    const auto shape = asset ? asset->m_data->shape : MakeShape(desc.shape);
    if (!shape) return BodyId::kInvalid;
    const BodyId id = NextHandle();
    if (id == BodyId::kInvalid) return id;

    const bool moving = desc.type != BodyType::Static;
    const bool dynamic = desc.type == BodyType::Dynamic;
    const auto motion = dynamic ? JPH::EMotionType::Dynamic :
                        moving ? JPH::EMotionType::Kinematic : JPH::EMotionType::Static;
    JPH::BodyCreationSettings body(shape.GetPtr(), JPH::RVec3(ToJolt(desc.position)),
        ToJolt(desc.rotation.Normalized()), motion, moving ? MovingLayer : StaticLayer);
    body.mUserData = (std::uint64_t(desc.userData) << 32) | std::uint32_t(id);
    body.mRestitution = desc.restitution;
    body.mFriction = desc.friction;
    body.mIsSensor = desc.isTrigger;
    body.mCollisionGroup = JPH::CollisionGroup(m_impl->masks.GetPtr(), desc.collisionLayer, desc.collisionMask);
    body.mCollideKinematicVsNonDynamic = desc.type == BodyType::Kinematic && desc.isTrigger;
    body.mGravityFactor = desc.gravityScale;
    if (moving)
    {
        body.mLinearDamping = desc.linearDamping;
        body.mAngularDamping = desc.angularDamping;
        body.mLinearVelocity = ToJolt(desc.velocity);
        body.mAngularVelocity = desc.fixedRotation ? JPH::Vec3::sZero() : ToJolt(desc.angularVelocity);
        body.mAllowSleeping = desc.allowSleep;
        if (desc.fixedRotation)
            body.mAllowedDOFs = JPH::EAllowedDOFs::TranslationX | JPH::EAllowedDOFs::TranslationY |
                                JPH::EAllowedDOFs::TranslationZ;
    }
    if (dynamic)
    {
        body.mOverrideMassProperties = JPH::EOverrideMassProperties::CalculateInertia;
        body.mMassPropertiesOverride.mMass = desc.mass;
        if (desc.continuous) body.mMotionQuality = JPH::EMotionQuality::LinearCast;
    }

    auto& entry = m_impl->entries.emplace(id, Entry{JPH::BodyID{}, desc.type, desc.mass,
                                                    desc.fixedRotation, desc.allowSleep, desc.shape.type}).first->second;
    entry.native = m_impl->bodies.CreateAndAddBody(body,
        moving ? JPH::EActivation::Activate : JPH::EActivation::DontActivate);
    if (entry.native.IsInvalid())
    {
        m_impl->entries.erase(id);
        return BodyId::kInvalid;
    }
    return id;
}

JointId RigidBodyWorld::AddDistanceJoint(BodyId a, BodyId b, const DistanceJoint& desc)
{
    return m_impl->Connect(a, b, desc);
}

JointId RigidBodyWorld::AddHingeJoint(BodyId a, BodyId b, const HingeJoint& desc)
{
    return m_impl->Connect(a, b, desc);
}

JointId RigidBodyWorld::AddSwingTwistJoint(BodyId a, BodyId b, const SwingTwistJoint& desc)
{
    return m_impl->Connect(a, b, desc);
}

JointId RigidBodyWorld::AddFixedJoint(BodyId a, BodyId b, const FixedJoint& desc)
{
    return m_impl->Connect(a, b, desc);
}

bool RigidBodyWorld::SetHingeMotor(JointId id, HingeMotor motor)
{
    return m_impl->joints.Motor(id, motor);
}

std::optional<JointState> RigidBodyWorld::GetJoint(JointId id) const
{
    return m_impl->joints.Read(id);
}

bool RigidBodyWorld::RemoveJoint(JointId id)
{
    return m_impl->joints.Remove(id);
}

std::span<const JointBreak> RigidBodyWorld::JointBreaks() const noexcept
{
    return m_impl->joints.breaks;
}

bool RigidBodyWorld::InstallVehicle(BodyId chassis, const VehicleConfig& config)
{
    auto* entry = m_impl->Dynamic(chassis);
    if (!entry || entry->vehicle || entry->fixedRotation || entry->shapeType != ShapeType::Box ||
        m_impl->bodies.IsSensor(entry->native) || !config.Valid()) return false;
    entry->vehicle = std::make_unique<Detail::RigidBodyVehicle>(
        m_impl->world, entry->native, MovingLayer, config);
    m_impl->bodies.ActivateBody(entry->native);
    return true;
}

bool RigidBodyWorld::Drive(BodyId chassis, VehicleInput input)
{
    auto* e = m_impl->Find(chassis);
    if (!e || !e->vehicle || !input.Valid()) return false;
    if (e->vehicle->Drive(input)) m_impl->bodies.ActivateBody(e->native);
    return true;
}

std::optional<VehicleState> RigidBodyWorld::Vehicle(BodyId chassis) const
{
    const auto* e = m_impl->Find(chassis);
    if (!e || !e->vehicle) return {};
    return e->vehicle->Read();
}

bool RigidBodyWorld::RemoveBody(BodyId id)
{
    auto* e = m_impl->Find(id);
    if (!e) return false;
    e->vehicle.reset();
    m_impl->WakeNeighbours(*e);
    m_impl->joints.Detach(id);
    m_impl->bodies.RemoveBody(e->native);
    m_impl->bodies.DestroyBody(e->native);
    m_impl->entries.erase(id);
    return true;
}

std::optional<BodyState> RigidBodyWorld::GetBody(BodyId id) const
{
    const auto* e = m_impl->Find(id);
    if (!e) return {};
    JPH::BodyLockRead lock(m_impl->world.GetBodyLockInterface(), e->native);
    if (!lock.Succeeded()) return {};
    const auto& b = lock.GetBody();
    const auto q = b.GetRotation();
    return BodyState{e->type, FromJolt(b.GetPosition()), {q.GetX(), q.GetY(), q.GetZ(), q.GetW()},
                     FromJolt(b.GetLinearVelocity()), FromJolt(b.GetAngularVelocity()),
                     b.IsDynamic() && !b.IsActive(), std::uint32_t(b.GetUserData() >> 32),
                     Detail::LayerFilter::Read(b.GetCollisionGroup()), b.IsSensor(), e->shapeType};
}

std::uint32_t RigidBodyWorld::BodyCount() const { return std::uint32_t(m_impl->entries.size()); }
std::uint32_t RigidBodyWorld::ActiveBodyCount() const
{
    return m_impl->world.GetNumActiveBodies(JPH::EBodyType::RigidBody);
}

void RigidBodyWorld::OptimizeBroadPhase() { m_impl->world.OptimizeBroadPhase(); }

bool RigidBodyWorld::SetCollisionFilter(BodyId id, CollisionFilter filter)
{
    auto* entry = m_impl->Find(id);
    if (!entry) return false;
    const JPH::CollisionGroup group(m_impl->masks.GetPtr(), filter.layer, filter.mask);
    if (m_impl->bodies.GetCollisionGroup(entry->native) == group) return true;
    m_impl->bodies.SetCollisionGroup(entry->native, group);
    m_impl->bodies.InvalidateContactCache(entry->native);
    entry->changedAt = m_impl->tick + 1;
    m_impl->WakeNeighbours(*entry);
    return true;
}

bool RigidBodyWorld::SetTrigger(BodyId id, bool enabled)
{
    auto* entry = m_impl->Find(id);
    if (!entry) return false;
    if (enabled && entry->vehicle) return false;
    if (m_impl->bodies.IsSensor(entry->native) == enabled) return true;
    {
        JPH::BodyLockWrite lock(m_impl->world.GetBodyLockInterface(), entry->native);
        lock.GetBody().SetIsSensor(enabled);
        if (entry->type == BodyType::Kinematic)
            lock.GetBody().SetCollideKinematicVsNonDynamic(enabled);
    }
    m_impl->bodies.InvalidateContactCache(entry->native);
    entry->changedAt = m_impl->tick + 1;
    m_impl->WakeNeighbours(*entry);
    return true;
}

namespace
{
JPH::RefConst<JPH::Shape> QueryProbe(const CollisionShape& shape, Vec3 position, Quat rotation)
{
    const auto probe = MakeShape(shape);
    if (!probe || !position.IsFinite() || !ValidRotation(rotation))
        throw std::invalid_argument("Invalid query shape or pose");
    return probe;
}
} // namespace

struct RaycastFrame::Impl
{
    std::vector<Detail::RayBody> bodies;
};

std::optional<RaycastFrame> RigidBodyWorld::CaptureRayFrame(std::uint32_t maxBodies) const
{
    if (m_impl->entries.size() > maxBodies) return {};
    auto frame = std::make_shared<RaycastFrame::Impl>();
    frame->bodies.reserve(m_impl->entries.size());
    for (const auto& [id, entry] : m_impl->entries)
    {
        JPH::BodyLockRead lock(m_impl->world.GetBodyLockInterface(), entry.native);
        if (!lock.Succeeded()) return {};
        const auto& body = lock.GetBody();
        frame->bodies.push_back({body.GetTransformedShape(), id,
            Detail::LayerFilter::Read(body.GetCollisionGroup()).layer, body.IsSensor()});
    }
    return RaycastFrame(frame);
}

std::optional<Vec3> RaycastFrame::Origin(BodyId id) const
{
    for (const auto& body : m_data->bodies)
        if (body.id == id) return FromJolt(body.shape.GetWorldTransform().GetTranslation());
    return {};
}

std::optional<Vec3> RigidBodyWorld::ReprojectPoint(const RaycastFrame& frame, BodyId id,
                                                    Vec3 point) const
{
    const auto* entry = m_impl->Find(id);
    if (!entry || !frame.m_data || !point.IsFinite()) return {};
    for (const auto& body : frame.m_data->bodies)
    {
        if (body.id != id) continue;
        const auto& past = body.shape;
        const auto now = m_impl->bodies.GetTransformedShape(entry->native);
        if (past.mShape.GetPtr() != now.mShape.GetPtr()) return {};

        // Use the same centre-of-mass space on both sides, including offset shapes.
        const JPH::Vec3 delta(JPH::RVec3(ToJolt(point)) - past.mShapePositionCOM);
        const auto local = past.mShapeRotation.Conjugated() * delta;
        const auto mapped = FromJolt(now.mShapePositionCOM + now.mShapeRotation * local);
        if (mapped.IsFinite()) return mapped;
        return {};
    }
    return {};
}

RaycastHit RaycastFrame::Raycast(Vec3 origin, Vec3 direction, float distance,
                                 const QueryFilter& filter) const
{
    return Detail::CastRay(m_data->bodies, origin, direction, distance, filter);
}

RaycastHit RigidBodyWorld::Raycast(const Vec3& origin, const Vec3& direction, float maxDistance,
                                   const QueryFilter& filter) const
{
    return Detail::CastRay(m_impl->world.GetNarrowPhaseQuery(), origin, direction, maxDistance, filter);
}

ShapeCastHit RigidBodyWorld::ShapeCast(const CollisionShape& shape, const Vec3& position,
                                       const Quat& rotation, const Vec3& displacement,
                                       const QueryFilter& filter) const
{
    const auto probe = QueryProbe(shape, position, rotation);
    return Detail::SweepProbe(m_impl->world.GetNarrowPhaseQuery(), *probe, position, rotation,
                              displacement, filter, false, BodyId::kInvalid);
}

std::uint32_t RigidBodyWorld::ShapeCastAll(const CollisionShape& shape, const Vec3& position,
                                             const Quat& rotation, const Vec3& displacement,
                                             std::vector<ShapeCastHit>& out, const QueryFilter& filter) const
{
    const auto probe = QueryProbe(shape, position, rotation);
    return Detail::SweepAll(m_impl->world.GetNarrowPhaseQuery(), *probe, position, rotation,
                            displacement, filter, out);
}

ShapeCastHit RigidBodyWorld::CastMotion(const CollisionShape& shape, const Vec3& position,
                                        const Quat& rotation, const Vec3& displacement,
                                        const QueryFilter& filter, BodyId support) const
{
    const auto probe = QueryProbe(shape, position, rotation);
    return Detail::SweepProbe(m_impl->world.GetNarrowPhaseQuery(), *probe, position, rotation,
                              displacement, filter, true, support);
}

std::uint32_t RigidBodyWorld::Overlap(const CollisionShape& shape, const Vec3& position,
                                      const Quat& rotation, std::vector<BodyId>& out,
                                      const QueryFilter& filter) const
{
    const auto probe = QueryProbe(shape, position, rotation);
    return Detail::CollectOverlaps(m_impl->world.GetNarrowPhaseQuery(), *probe, position, rotation, filter, out);
}

std::uint32_t RigidBodyWorld::OverlapSphere(const Vec3& centre, float radius, std::vector<BodyId>& out,
                                            const QueryFilter& filter) const
{
    return Overlap(CollisionShape::Sphere(radius), centre, Quat::Identity(), out, filter);
}

std::uint32_t RigidBodyWorld::Penetrations(const CollisionShape& shape, const Vec3& position,
                                           const Quat& rotation, std::vector<Penetration>& out,
                                           const QueryFilter& filter) const
{
    const auto probe = QueryProbe(shape, position, rotation);
    return Detail::CollectOverlaps(m_impl->world.GetNarrowPhaseQuery(), *probe, position, rotation, filter, out);
}

std::span<const CollisionEvent> RigidBodyWorld::GetContactEvents() const noexcept
{
    return m_impl->events;
}

bool RigidBodyWorld::SetContactListener(ContactListener listener)
{
    if (!m_impl->contacts) return false;
    m_impl->listener = listener ? std::make_shared<ContactListener>(std::move(listener)) : nullptr;
    return true;
}

bool RigidBodyWorld::SetTransform(BodyId id, Vec3 position, Quat rotation)
{
    auto* e = m_impl->Find(id);
    if (!e || !position.IsFinite() || !ValidRotation(rotation)) return false;
    e->changedAt = m_impl->tick + 1;
    m_impl->StopTarget(*e);
    m_impl->WakeNeighbours(*e);
    m_impl->bodies.SetPositionAndRotation(e->native, JPH::RVec3(ToJolt(position)),
        ToJolt(rotation.Normalized()), e->type == BodyType::Static
            ? JPH::EActivation::DontActivate : JPH::EActivation::Activate);
    m_impl->joints.Moved(id);
    m_impl->WakeNeighbours(*e);
    return true;
}

bool RigidBodyWorld::SetShape(BodyId id, const CollisionShape& shape)
{
    auto* e = m_impl->Find(id);
    if (!e || e->vehicle || m_impl->joints.Connected(id)) return false;
    const auto native = MakeShape(shape);
    if (!native) return false;
    e->changedAt = m_impl->tick + 1;
    m_impl->StopTarget(*e);
    m_impl->WakeNeighbours(*e);
    m_impl->bodies.SetShape(e->native, native.GetPtr(), false, JPH::EActivation::DontActivate);
    e->shapeType = shape.type;
    if (e->type == BodyType::Dynamic)
    {
        // Recompute inertia without replacing the requested mass with shape density.
        auto mass = native->GetMassProperties();
        mass.ScaleToMass(e->mass);
        JPH::BodyLockWrite lock(m_impl->world.GetBodyLockInterface(), e->native);
        auto* motion = lock.GetBody().GetMotionProperties();
        motion->SetMassProperties(motion->GetAllowedDOFs(), mass);
    }
    m_impl->WakeNeighbours(*e);
    return true;
}

bool RigidBodyWorld::SetKinematicTarget(BodyId id, Vec3 position, Quat rotation)
{
    auto* e = m_impl->Find(id);
    if (!e || e->type != BodyType::Kinematic || !position.IsFinite() || !ValidRotation(rotation))
        return false;
    if (!e->targeted) m_impl->targets.push_back(id);
    e->targeted = true;
    const auto q = e->fixedRotation ? m_impl->bodies.GetRotation(e->native) : ToJolt(rotation.Normalized());
    m_impl->bodies.MoveKinematic(e->native, JPH::RVec3(ToJolt(position)), q, float(m_impl->seconds));
    return true;
}

bool RigidBodyWorld::SetLinearVelocity(BodyId id, Vec3 velocity)
{
    auto* e = m_impl->Find(id);
    if (!e || e->type == BodyType::Static || !velocity.IsFinite()) return false;
    m_impl->StopTarget(*e);
    m_impl->bodies.SetLinearVelocity(e->native, ToJolt(velocity));
    return true;
}

bool RigidBodyWorld::SetAngularVelocity(BodyId id, Vec3 velocity)
{
    auto* e = m_impl->Find(id);
    if (!e || e->type == BodyType::Static || e->fixedRotation || !velocity.IsFinite()) return false;
    m_impl->StopTarget(*e);
    m_impl->bodies.SetAngularVelocity(e->native, ToJolt(velocity));
    return true;
}

bool RigidBodyWorld::ApplyForce(BodyId id, Vec3 force)
{
    auto* e = m_impl->Dynamic(id);
    if (!e || !force.IsFinite()) return false;
    m_impl->bodies.AddForce(e->native, ToJolt(force));
    return true;
}

bool RigidBodyWorld::ApplyForceAtPoint(BodyId id, Vec3 force, Vec3 point)
{
    auto* e = m_impl->Dynamic(id);
    if (!e || !force.IsFinite() || !point.IsFinite()) return false;
    m_impl->bodies.AddForce(e->native, ToJolt(force), JPH::RVec3(ToJolt(point)));
    return true;
}

bool RigidBodyWorld::ApplyTorque(BodyId id, Vec3 torque)
{
    auto* e = m_impl->Dynamic(id);
    if (!e || e->fixedRotation || !torque.IsFinite()) return false;
    m_impl->bodies.AddTorque(e->native, ToJolt(torque));
    return true;
}

bool RigidBodyWorld::ApplyImpulse(BodyId id, Vec3 impulse)
{
    auto* e = m_impl->Dynamic(id);
    if (!e || !impulse.IsFinite()) return false;
    m_impl->bodies.AddImpulse(e->native, ToJolt(impulse));
    return true;
}

bool RigidBodyWorld::ApplyImpulseAtPoint(BodyId id, Vec3 impulse, Vec3 point)
{
    auto* e = m_impl->Dynamic(id);
    if (!e || !impulse.IsFinite() || !point.IsFinite()) return false;
    m_impl->bodies.AddImpulse(e->native, ToJolt(impulse), JPH::RVec3(ToJolt(point)));
    return true;
}

bool RigidBodyWorld::ApplyAngularImpulse(BodyId id, Vec3 impulse)
{
    auto* e = m_impl->Dynamic(id);
    if (!e || e->fixedRotation || !impulse.IsFinite()) return false;
    m_impl->bodies.AddAngularImpulse(e->native, ToJolt(impulse));
    return true;
}

bool RigidBodyWorld::WakeBody(BodyId id)
{
    const auto* e = m_impl->Dynamic(id);
    return e && m_impl->joints.SetAwake(id, e->native, true);
}

bool RigidBodyWorld::SleepBody(BodyId id)
{
    const auto* e = m_impl->Dynamic(id);
    return e && e->allowSleep && m_impl->joints.SetAwake(id, e->native, false);
}

double RigidBodyWorld::StepSeconds() const noexcept { return m_impl->seconds; }

void RigidBodyWorld::Step()
{
    StepGuard guard(m_impl->running);
    m_impl->events.clear();
    m_impl->joints.breaks.clear();
    Simulate();
}

void RigidBodyWorld::Simulate()
{
    ++m_impl->tick;
    const auto error = m_impl->world.Update(float(m_impl->seconds), m_impl->collisionSteps,
                                            &m_impl->scratch, &m_impl->jobs);
    for (BodyId id : m_impl->targets)
        if (auto* e = m_impl->Find(id)) m_impl->StopTarget(*e);
    m_impl->targets.clear();
    if (error != JPH::EPhysicsUpdateError::None)
    {
        if (m_impl->contacts) m_impl->contacts->Discard();
        throw std::runtime_error("Rigid body update exceeded pair or contact capacity");
    }
    // Jolt exposes the accumulated impulse for the final solver interval.
    m_impl->joints.Finish(m_impl->tick, float(m_impl->seconds) / float(m_impl->collisionSteps));
    if (!m_impl->contacts) return;
    const auto begin = m_impl->events.size();
    m_impl->contacts->Finish(m_impl->tick, [this](BodyId id) {
        const auto* entry = m_impl->Find(id);
        return entry && entry->changedAt < m_impl->tick && !m_impl->bodies.IsActive(entry->native);
    }, m_impl->events);

    // Keep this listener alive even if it detaches itself or removes bodies.
    if (auto listener = m_impl->listener)
        for (auto i = begin; i < m_impl->events.size(); ++i)
            (*listener)(m_impl->events[i]);
}

int RigidBodyWorld::Advance(double seconds, const std::function<void(float)>& beforeStep)
{
    StepGuard guard(m_impl->running);
    m_impl->events.clear();
    m_impl->joints.breaks.clear();
    if (!std::isfinite(seconds) || seconds <= 0) return 0;
    m_impl->accumulator += std::min(seconds, 15 * m_impl->seconds);
    int count = 0;
    while (m_impl->accumulator >= m_impl->seconds && count < 15)
    {
        if (beforeStep) beforeStep(float(m_impl->seconds));
        m_impl->accumulator -= m_impl->seconds;
        Simulate();
        ++count;
    }
    return count;
}
} // namespace SagaEngine::Physics
