// SPDX-License-Identifier: MPL-2.0
#include "JoltBenchmarkWorld.h"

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

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <stdexcept>
#include <vector>

namespace SagaSandbox::Bench
{
namespace
{
using namespace SagaEngine;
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

JPH::RefConst<JPH::Shape> MakeShape(const Physics::CollisionShape& shape)
{
    const auto p = shape.params;
    switch (shape.type)
    {
        case Physics::ShapeType::Box:     return new JPH::BoxShape(ToJolt(p), 0.f);
        case Physics::ShapeType::Sphere:  return new JPH::SphereShape(p.x);
        case Physics::ShapeType::Capsule: return new JPH::CapsuleShape(p.y, p.x);
    }
    throw std::runtime_error("Unsupported benchmark shape");
}
} // namespace

struct JoltBenchmarkWorld::Impl
{
    JPH::BroadPhaseLayerInterfaceTable layers{2, 2};
    JPH::ObjectLayerPairFilterTable pairs{2};
    std::unique_ptr<JPH::ObjectVsBroadPhaseLayerFilterTable> filter;
    JPH::TempAllocatorImplWithMallocFallback scratch{16 * 1024 * 1024};
    JPH::JobSystemThreadPool jobs;
    JPH::PhysicsSystem world;
    std::vector<JPH::BodyID> ids;

    Impl(std::span<const Physics::RigidBodyDesc> bodies, int workers)
        : jobs(JPH::cMaxPhysicsJobs, JPH::cMaxPhysicsBarriers, workers)
    {
        layers.MapObjectToBroadPhaseLayer(StaticLayer, JPH::BroadPhaseLayer(0));
        layers.MapObjectToBroadPhaseLayer(MovingLayer, JPH::BroadPhaseLayer(1));
        pairs.EnableCollision(StaticLayer, MovingLayer);
        pairs.EnableCollision(MovingLayer, MovingLayer);
        filter = std::make_unique<JPH::ObjectVsBroadPhaseLayerFilterTable>(layers, 2, pairs, 2);

        const auto capacity = static_cast<unsigned>(bodies.size());
        world.Init(capacity, 0, std::max(1024u, capacity * 8), std::max(1024u, capacity * 4),
                   layers, *filter, pairs);
        world.SetGravity({0, Physics::kDefaultGravity, 0});
        ids.reserve(capacity);
        for (const auto& desc : bodies)
        {
            if (desc.type == Physics::BodyType::Kinematic || desc.fixedRotation ||
                desc.shape.offset != Math::Vec3{} || desc.collisionLayer != 1u || desc.collisionMask != ~0u)
                throw std::invalid_argument("Unsupported Jolt benchmark body settings");
            const bool moving = desc.type == Physics::BodyType::Dynamic;
            const auto shape = MakeShape(desc.shape);
            JPH::BodyCreationSettings body(shape.GetPtr(), JPH::RVec3(ToJolt(desc.position)),
                ToJolt(desc.rotation), moving ? JPH::EMotionType::Dynamic : JPH::EMotionType::Static,
                moving ? MovingLayer : StaticLayer);
            body.mRestitution = desc.restitution;
            body.mFriction = desc.friction;
            body.mIsSensor = desc.isTrigger;
            body.mGravityFactor = desc.gravityScale;
            if (moving)
            {
                body.mOverrideMassProperties = JPH::EOverrideMassProperties::CalculateInertia;
                body.mMassPropertiesOverride.mMass = desc.mass;
                body.mLinearDamping = desc.linearDamping;
                body.mAngularDamping = desc.angularDamping;
                body.mLinearVelocity = ToJolt(desc.velocity);
                body.mAngularVelocity = ToJolt(desc.angularVelocity);
                body.mAllowSleeping = desc.allowSleep;
            }
            const auto id = world.GetBodyInterface().CreateAndAddBody(body,
                moving ? JPH::EActivation::Activate : JPH::EActivation::DontActivate);
            if (id.IsInvalid()) throw std::runtime_error("Jolt body capacity exceeded");
            ids.push_back(id);
        }
        world.OptimizeBroadPhase();
    }
};

JoltBenchmarkWorld::JoltBenchmarkWorld(std::span<const Physics::RigidBodyDesc> bodies, int workers)
{
    if (bodies.empty() || bodies.size() > 10001 || workers < 0 || workers > 4)
        throw std::invalid_argument("Invalid Jolt benchmark configuration");
    static Runtime runtime;
    m_impl = std::make_unique<Impl>(bodies, workers);
}

JoltBenchmarkWorld::~JoltBenchmarkWorld() = default;

void JoltBenchmarkWorld::Step(float dt)
{
    const auto error = m_impl->world.Update(dt, 1, &m_impl->scratch, &m_impl->jobs);
    if (error != JPH::EPhysicsUpdateError::None)
        throw std::runtime_error("Jolt update exceeded pair or contact capacity");
}

Pose JoltBenchmarkWorld::Read(std::size_t index) const
{
    const auto id = m_impl->ids.at(index);
    auto& bodies = m_impl->world.GetBodyInterface();
    JPH::RVec3 p;
    JPH::Quat q;
    bodies.GetPositionAndRotation(id, p, q);
    return {{float(p.GetX()), float(p.GetY()), float(p.GetZ())},
            {q.GetX(), q.GetY(), q.GetZ(), q.GetW()}, bodies.IsActive(id)};
}
} // namespace SagaSandbox::Bench
