// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/ServerAuthority/Simulation/PhysicsAuthority.h"

#include "SagaEngine/ECS/Components/TransformComponent.h"
#include "SagaEngine/ServerAuthority/Simulation/PhysicsReplication.h"
#include "SagaEngine/Input/Commands/InputCommand.h"
#include <algorithm>
#include <cmath>
#include <utility>
#include <type_traits>
#include <stdexcept>

namespace SagaEngine::ServerAuthority::Simulation
{
namespace
{
bool Upright(Math::Quat q)
{
    const float lengthSq = q.Dot(q);
    return std::isfinite(lengthSq) && lengthSq > 1e-12f &&
           q.x * q.x + q.z * q.z <= 1e-10f * lengthSq;
}

} // namespace

bool PhysicsAuthority::ValidCharacter(const CharacterConfig& c)
{
    return std::isfinite(c.radius) && c.radius > 0 &&
           std::isfinite(c.halfHeight) && c.halfHeight >= 0 &&
           std::isfinite(c.maxSlopeDegrees) && c.maxSlopeDegrees >= 0 && c.maxSlopeDegrees < 90 &&
           std::isfinite(c.maxStepHeight) && c.maxStepHeight >= 0 &&
           std::isfinite(c.jumpSpeed) && c.jumpSpeed >= 0 &&
           std::isfinite(c.maxFallSpeed) && c.maxFallSpeed > 0 &&
           std::isfinite(c.skin) && c.skin > 0 && c.skin < c.radius &&
           std::isfinite(c.groundProbe) && c.groundProbe >= 0 && c.filter.layer != 0;
}

AuthoritativeMovementCoreConfig PhysicsAuthority::MovementConfig()
{
    AuthoritativeMovementCoreConfig config;
    config.inputQueue.rejectOutOfOrder = true;
    config.inputQueue.alignToTick = true;
    config.maxCommandsPerClientPerTick = 1;
    return config;
}

PhysicsAuthority::PhysicsAuthority(ECS::WorldState& world, Physics::RigidBodyWorldConfig config,
                                   std::uint64_t completedTick)
    : m_world(world), m_physics(config), m_gravity(config.gravity), m_movement(MovementConfig()), m_tick(completedTick)
{
    const auto& registry = ECS::ComponentRegistry::Instance();
    if (!registry.IsRegistered<ECS::TransformComponent>() || !registry.IsRegistered<PhysicsMotion>())
        throw std::logic_error("Register TransformComponent and PhysicsMotion before binding bodies");
}

PhysicsAuthority::~PhysicsAuthority()
{
    while (!m_bodies.empty()) Detach(m_bodies.begin()->second.binding);
}

// Resolve component types once per pass on the simulation thread. No row
// pointers survive an ECS structural change or escape to the next tick.
struct PhysicsAuthority::Columns
{
    const ECS::ComponentBlock *poses, *motions, *bodies, *replicas;

    explicit Columns(const ECS::WorldState& world)
    {
        const auto& registry = ECS::ComponentRegistry::Instance();
        poses = world.GetBlock(registry.TryGetId<ECS::TransformComponent>());
        motions = world.GetBlock(registry.TryGetId<PhysicsMotion>());
        bodies = world.GetBlock(registry.TryGetId<ReplicatedBody>());
        replicas = world.GetBlock(registry.TryGetId<ReplicatedMotion>());
    }

    bool Matches(const ECS::WorldState& world, const Entry& entry) const
    {
        const auto entity = entry.binding.entity;
        return world.IsValid(entity) && !world.Parent(entity).IsValid() &&
               poses && poses->Find<ECS::TransformComponent>(entity.id) &&
               motions && motions->Find<PhysicsMotion>(entity.id) &&
               (!entry.replicated ||
                (bodies && bodies->Find<ReplicatedBody>(entity.id) &&
                 replicas && replicas->Find<ReplicatedMotion>(entity.id)));
    }
};

const PhysicsAuthority::Entry* PhysicsAuthority::Find(PhysicsBinding binding) const
{
    const auto it = m_bodies.find(binding.entity.id);
    if (it == m_bodies.end() || it->second.binding != binding) return nullptr;
    return Columns(m_world).Matches(m_world, it->second) ? &it->second : nullptr;
}

std::optional<PhysicsBinding> PhysicsAuthority::Attach(ECS::EntityHandle entity,
    Physics::RigidBodyDesc desc, ClientId owner)
{
    if (owner && desc.type != Physics::BodyType::Dynamic) return {};
    return AttachBody(entity, desc, owner, nullptr);
}

std::optional<PhysicsBinding> PhysicsAuthority::AttachAsset(ECS::EntityHandle entity,
    Physics::RigidBodyDesc desc, const Physics::ColliderAsset& asset, Physics::ColliderVersion expected)
{
    if (!asset || asset.Version() != expected) return {};
    desc.shape.type = expected.type;
    return AttachBody(entity, desc, 0, nullptr, &asset);
}

std::optional<PhysicsBinding> PhysicsAuthority::AttachCharacter(
    ECS::EntityHandle entity, ClientId owner, CharacterConfig config)
{
    if (!owner || !ValidCharacter(config)) return {};
    Physics::RigidBodyDesc desc;
    desc.type = Physics::BodyType::Kinematic;
    desc.shape = Physics::CollisionShape::Capsule(config.radius, config.halfHeight);
    desc.collisionLayer = config.filter.layer;
    desc.collisionMask = config.filter.mask;
    auto rider = std::make_unique<Rider>();
    rider->config = config;
    return AttachBody(entity, desc, owner, std::move(rider));
}

std::optional<CharacterState> PhysicsAuthority::Character(PhysicsBinding target) const
{
    const auto* entry = Find(target);
    if (!entry || !entry->rider) return {};
    return entry->rider->state;
}

std::optional<PhysicsBinding> PhysicsAuthority::AttachBody(ECS::EntityHandle entity,
    Physics::RigidBodyDesc desc, ClientId owner, std::unique_ptr<Rider> rider,
    const Physics::ColliderAsset* asset)
{
    if (!m_world.IsValid(entity) || m_world.Parent(entity).IsValid() ||
        m_world.HasComponent<PhysicsMotion>(entity) || m_bodies.contains(entity.id)) return {};
    const auto* transform = m_world.GetComponent<ECS::TransformComponent>(entity);
    if (!transform || (rider && !Upright(transform->transform.rotation))) return {};
    desc.position = transform->transform.position;
    desc.rotation = transform->transform.rotation;
    const auto id = asset ? m_physics.AddAsset(desc, *asset, asset->Version()) : m_physics.AddBody(desc);
    if (id == Physics::BodyId::kInvalid) return {};
    if (owner)
    {
        const Vector3 start{desc.position.x, desc.position.y, desc.position.z};
        if (m_owners.RegisterOwnership(owner, entity.id, start) != ActorOwnershipResult::Registered)
        {
            m_physics.RemoveBody(id);
            return {};
        }
        if (!m_movement.RegisterActor(owner, entity.id, start))
        {
            (void)m_owners.UnregisterClient(owner);
            m_physics.RemoveBody(id);
            return {};
        }
    }
    const PhysicsBinding binding{entity, ++m_generation};
    m_bindings.emplace(id, binding);
    const auto it = m_bodies.emplace(entity.id, Entry{binding, id, owner, desc.shape}).first;
    if (rider)
    {
        rider->state.move.position = desc.position;
        it->second.rider = std::move(rider);
    }
    m_world.AddComponent<PhysicsMotion>(entity);
    Publish(it->second, Columns(m_world));
    return binding;
}

template<class Desc>
bool PhysicsAuthority::ConnectImpl(PhysicsBinding parent, PhysicsBinding child, const Desc& desc)
{
    const auto* a = Find(parent);
    const auto* b = Find(child);
    if (!a || !b || a->rider || b->rider || b->connection ||
        m_world.HasComponent<ReplicatedJoint>(child.entity)) return false;
    Physics::JointId id;
    if constexpr (std::is_same_v<Desc, Physics::DistanceJoint>)
        id = m_physics.AddDistanceJoint(a->id, b->id, desc);
    else if constexpr (std::is_same_v<Desc, Physics::HingeJoint>)
        id = m_physics.AddHingeJoint(a->id, b->id, desc);
    else if constexpr (std::is_same_v<Desc, Physics::FixedJoint>)
        id = m_physics.AddFixedJoint(a->id, b->id, desc);
    else
        id = m_physics.AddSwingTwistJoint(a->id, b->id, desc);
    if (id == Physics::JointId::Invalid) return false;
    auto& entry = m_bodies.at(child.entity.id);
    m_bodies.at(parent.entity.id).children.push_back(child);
    entry.connection = Connection{parent, id, {parent.entity.id, parent.entity.version,
        parent.generation, child.generation}};
    PublishJoint(entry);
    return true;
}

bool PhysicsAuthority::Connect(PhysicsBinding parent, PhysicsBinding child, const Physics::DistanceJoint& d)
{
    return ConnectImpl(parent, child, d);
}

bool PhysicsAuthority::Connect(PhysicsBinding parent, PhysicsBinding child, const Physics::HingeJoint& d)
{
    return ConnectImpl(parent, child, d);
}

bool PhysicsAuthority::Connect(PhysicsBinding parent, PhysicsBinding child, const Physics::SwingTwistJoint& d)
{
    return ConnectImpl(parent, child, d);
}

bool PhysicsAuthority::Connect(PhysicsBinding parent, PhysicsBinding child, const Physics::FixedJoint& d)
{
    return ConnectImpl(parent, child, d);
}

bool PhysicsAuthority::SetHingeMotor(PhysicsBinding child, Physics::HingeMotor motor)
{
    const auto* entry = Find(child);
    return entry && entry->connection && m_physics.SetHingeMotor(entry->connection->id, motor);
}

std::optional<ReplicatedJoint> PhysicsAuthority::Joint(PhysicsBinding child) const
{
    const auto* entry = Find(child);
    if (!entry || !entry->connection || !Find(entry->connection->parent)) return {};
    return entry->connection->image;
}

bool PhysicsAuthority::Disconnect(PhysicsBinding child)
{
    const auto it = m_bodies.find(child.entity.id);
    if (it == m_bodies.end() || it->second.binding != child || !it->second.connection) return false;
    auto& link = it->second.connection;
    std::erase(m_bodies.at(link->parent.entity.id).children, child);
    m_physics.RemoveJoint(link->id);
    if (m_world.HasComponent<ReplicatedJoint>(child.entity))
        m_world.RemoveComponent<ReplicatedJoint>(child.entity);
    link.reset();
    return true;
}

static void CopyJointSample(ReplicatedJoint& image, const Physics::JointState& state)
{
    image.kind = state.kind;
    image.value = state.value;
    image.minimum = state.minimum;
    image.maximum = state.maximum;
    image.motor = state.motor;
}

void PhysicsAuthority::CollectJointBreaks()
{
    m_breaks.clear();
    // Each child has one incoming link. Resolve each failure once even when
    // an entire assembly breaks during the same solver step.
    for (const auto& event : m_physics.JointBreaks())
    {
        const auto& state = event.state;
        const auto child = m_bindings.find(state.b);
        if (child == m_bindings.end()) continue;
        const auto entry = m_bodies.find(child->second.entity.id);
        if (entry == m_bodies.end() || entry->second.binding != child->second) continue;
        auto& link = entry->second.connection;
        if (!link || link->id != event.id || link->image.broken) continue;
        CopyJointSample(link->image, state);
        link->image.broken = true;
        m_breaks.push_back({link->parent, entry->second.binding, m_tick, state.kind,
                            state.pointA, state.pointB, event.force, event.torque});
    }
}

void PhysicsAuthority::PublishJoint(Entry& child)
{
    auto& link = *child.connection;
    auto& image = link.image;
    if (!image.broken)
    {
        if (const auto state = m_physics.GetJoint(link.id))
            CopyJointSample(image, *state);
        else
            image.broken = true;
    }
    const auto entity = child.binding.entity;
    auto* current = m_world.GetComponent<ReplicatedJoint>(entity);
    const auto* parent = Find(link.parent);
    if (!child.replicated || !parent || !parent->replicated)
    {
        if (current) m_world.RemoveComponent<ReplicatedJoint>(entity);
        return;
    }
    if (!current) m_world.AddComponent<ReplicatedJoint>(entity) = image;
    else if (*current != image)
    {
        *current = image;
        m_world.MarkModified<ReplicatedJoint>(entity);
    }
}

bool PhysicsAuthority::Detach(PhysicsBinding binding)
{
    const auto it = m_bodies.find(binding.entity.id);
    if (it == m_bodies.end() || it->second.binding != binding) return false;
    const auto& entry = it->second;
    if (entry.connection) Disconnect(binding);
    while (!entry.children.empty()) Disconnect(entry.children.back());
    if (entry.owner)
    {
        m_movement.UnregisterActor(entry.owner);
        (void)m_owners.UnregisterClient(entry.owner);
    }
    m_physics.RemoveBody(entry.id);
    // Preserve identity through the next Exit, even if the ECS slot is reused.
    m_retired.push_back(entry.id);
    if (entry.replicated)
    {
        m_world.RemoveComponent<ReplicatedMotion>(binding.entity);
        m_world.RemoveComponent<ReplicatedBody>(binding.entity);
    }
    m_bodies.erase(it);
    if (m_world.HasComponent<PhysicsMotion>(binding.entity))
        m_world.RemoveComponent<PhysicsMotion>(binding.entity);
    return true;
}

bool PhysicsAuthority::QueueMove(ClientId sender, PhysicsBinding target, InputCommand input)
{
    if (!sender || !Find(target) || !m_owners.Owns(sender, target.entity.id) ||
        input.moveY != 0 || input.clientTick != m_tick + 1) return false;
    auto& entry = m_bodies.at(target.entity.id);
    if (entry.queuedTick == input.clientTick || input.sequence <= entry.lastSequence) return false;
    input.serverRecvTick = m_tick + 1;
    const auto result = m_movement.EnqueueInput(sender, target.entity.id, input);
    if (result.decision != AuthoritativeMovementDecision::Queued) return false;
    entry.lastSequence = input.sequence;
    entry.queuedTick = input.clientTick;
    return true;
}

bool PhysicsAuthority::SetTarget(PhysicsBinding target, Math::Vec3 position, Math::Quat orientation)
{
    const auto* entry = Find(target);
    return entry && !entry->rider && m_physics.SetKinematicTarget(entry->id, position, orientation);
}

bool PhysicsAuthority::SetReplicated(PhysicsBinding target, bool enabled)
{
    if (!Find(target)) return false;
    auto& entry = m_bodies.at(target.entity.id);
    if (enabled && !Physics::IsPrimitive(entry.shape.type)) return false;
    if (entry.replicated == enabled) return true;
    const auto entity = target.entity;
    if (enabled)
    {
        const auto& types = ECS::ComponentRegistry::Instance();
        if (!types.IsRegistered<ReplicatedBody>() || !types.IsRegistered<ReplicatedMotion>() ||
            m_world.HasComponent<ReplicatedBody>(entity) || m_world.HasComponent<ReplicatedMotion>(entity))
            return false;
        const auto state = State(target).value();
        m_world.AddComponent<ReplicatedBody>(entity) = {target.generation, entry.shape,
            state.filter, state.type, state.isTrigger};
        m_world.AddComponent<ReplicatedMotion>(entity) = {state.velocity, state.angularVelocity,
            entry.teleportSerial, state.asleep};
    }
    else
    {
        m_world.RemoveComponent<ReplicatedMotion>(entity);
        m_world.RemoveComponent<ReplicatedBody>(entity);
    }
    entry.replicated = enabled;
    if (entry.connection) PublishJoint(entry);
    for (auto child : entry.children) PublishJoint(m_bodies.at(child.entity.id));
    return true;
}

bool PhysicsAuthority::Teleport(PhysicsBinding target, Math::Vec3 position, Math::Quat rotation)
{
    const auto* entry = Find(target);
    if (!entry || (entry->rider && !Upright(rotation)) ||
        !m_physics.SetTransform(entry->id, position, rotation)) return false;
    if (entry->rider)
    {
        auto& rider = *entry->rider;
        const auto lastInput = rider.state.lastInputSequence;
        rider.state = {};
        rider.state.lastInputSequence = lastInput;
        rider.state.move.position = position;
        rider.vertical = 0;
        rider.jumpHeld = rider.jumpRequested = false;
        rider.firstMove = true;
    }
    if (entry->seat) entry->seat->pending.reset();
    // A platform warp must never turn into a launch velocity.
    for (auto& [id, other] : m_bodies)
    {
        if (other.rider && other.rider->state.move.support.body == entry->id)
        {
            other.rider->state.move.support = {};
            other.rider->state.move.grounded = false;
            other.rider->state.move.groundBody = Physics::BodyId::kInvalid;
        }
    }
    auto& warped = m_bodies.at(target.entity.id);
    ++warped.teleportSerial;
    warped.lastWarpTick = m_tick;
    return true;
}

bool PhysicsAuthority::SetShape(PhysicsBinding target, const Physics::CollisionShape& shape)
{
    const auto* entry = Find(target);
    if (!entry || entry->rider || !m_physics.SetShape(entry->id, shape)) return false;
    m_bodies.at(target.entity.id).shape = shape;
    if (entry->replicated)
    {
        m_world.GetComponent<ReplicatedBody>(target.entity)->shape = shape;
        m_world.MarkModified<ReplicatedBody>(target.entity);
    }
    return true;
}

bool PhysicsAuthority::Sleep(PhysicsBinding target)
{
    const auto* entry = Find(target);
    return entry && m_physics.SleepBody(entry->id);
}

bool PhysicsAuthority::Impulse(PhysicsBinding target, Math::Vec3 impulse)
{
    const auto* entry = Find(target);
    return entry && m_physics.ApplyImpulse(entry->id, impulse);
}

std::optional<std::vector<RadialImpact>> PhysicsAuthority::ApplyRadialImpulse(
    const RadialImpulse& blast)
{
    const float radius = blast.radius;
    if (!blast.origin.IsFinite() || !std::isfinite(radius) || !(radius > 0.f) ||
        !std::isfinite(blast.peak) || !(blast.peak > 0.f) || !blast.targetMask ||
        !(blast.innerRadius >= 0.f && blast.innerRadius < radius)) return {};
    const Math::Vec3 extent{radius, radius, radius};
    if (!(blast.origin + extent).IsFinite() || !(blast.origin - extent).IsFinite()) return {};

    // Penetrations keeps the deepest contact per body, including compound shapes.
    std::vector<Physics::Penetration> contacts;
    m_physics.Penetrations(Physics::CollisionShape::Sphere(radius), blast.origin,
        Math::Quat::Identity(), contacts, {.mask = blast.targetMask, .includeTriggers = false});
    std::vector<RadialImpact> impacts;
    impacts.reserve(contacts.size());
    for (const auto& hit : contacts)
    {
        const auto it = m_bindings.find(hit.body);
        if (it == m_bindings.end()) continue;
        const auto* entry = Find(it->second);
        if (!entry || entry->owner || entry->id != hit.body) continue;
        const auto body = m_physics.GetBody(hit.body);
        if (!body || body->type != Physics::BodyType::Dynamic) continue;

        // Jolt reports the direction that separates the probe from the solid.
        // For an embedded source, apply at the origin with full strength.
        const auto direction = (-hit.normal).TryNormalize(1.e-8f);
        if (!direction || !direction->IsFinite() || !std::isfinite(hit.depth)) continue;
        const float distance = std::max(0.f, radius - hit.depth);
        if (distance >= radius) continue;
        const auto point = blast.origin + *direction * distance;
        if (blast.coverMask && distance > 0.f)
        {
            const auto cover = m_physics.Raycast(blast.origin, *direction, distance,
                {.mask = blast.coverMask, .includeTriggers = false, .ignoreBody = hit.body});
            if (cover.Hit())
            {
                impacts.push_back({entry->binding, point, {}, cover.point});
                continue;
            }
        }
        const float scale = distance <= blast.innerRadius ? 1.f :
            (radius - distance) / (radius - blast.innerRadius);
        const auto impulse = *direction * (blast.peak * scale);
        if (m_physics.ApplyImpulseAtPoint(hit.body, impulse, point))
            impacts.push_back({entry->binding, point, impulse});
    }
    return impacts;
}

std::optional<Physics::CollisionShape> PhysicsAuthority::PrimitiveShape(PhysicsBinding target) const
{
    const auto* entry = Find(target);
    if (!entry || !Physics::IsPrimitive(entry->shape.type)) return {};
    return entry->shape;
}

std::optional<Physics::BodyState> PhysicsAuthority::State(PhysicsBinding target) const
{
    if (const auto* entry = Find(target))
    {
        auto body = m_physics.GetBody(entry->id);
        if (body && entry->rider) body->velocity = entry->rider->state.velocity;
        return body;
    }
    return {};
}

std::optional<PhysicsBinding> PhysicsAuthority::ResolveHit(Physics::BodyId body) const
{
    const auto it = m_bindings.find(body);
    if (it == m_bindings.end() || !Find(it->second)) return {};
    return it->second;
}

std::optional<Physics::BodyId> PhysicsAuthority::QueryId(PhysicsBinding binding) const
{
    if (const auto* entry = Find(binding)) return entry->id;
    return {};
}

std::optional<Vector3> PhysicsAuthority::ValidatedPosition(PhysicsBinding target) const
{
    if (const auto* entry = Find(target); entry && entry->owner)
        return m_movement.GetActorPosition(target.entity.id);
    return {};
}

void PhysicsAuthority::Publish(const Entry& entry, const Columns& columns)
{
    const auto entity = entry.binding.entity;
    auto state = m_physics.GetBody(entry.id).value();
    if (entry.rider) state.velocity = entry.rider->state.velocity;
    if (entry.owner)
    {
        const auto p = state.position;
        if (!m_movement.CommitPhysicsPosition(entry.owner, entity.id, {p.x, p.y, p.z}, m_tick))
            throw std::logic_error("Physics owner changed during a tick");
    }
    const auto& current = columns.poses->Find<ECS::TransformComponent>(entity.id)->transform;
    const bool moved = current.position != state.position;
    const bool rotated = current.rotation != state.rotation;
    if (moved || rotated)
    {
        auto& pose = *m_world.GetComponent<ECS::TransformComponent>(entity);
        if (moved) { pose.transform.position = state.position; pose.MarkPositionDirty(); }
        if (rotated) { pose.transform.rotation = state.rotation; pose.MarkRotationDirty(); }
        m_world.MarkModified<ECS::TransformComponent>(entity);
    }
    const PhysicsMotion next{state.velocity, state.angularVelocity, state.asleep ? 1u : 0u};
    if (*columns.motions->Find<PhysicsMotion>(entity.id) != next)
    {
        *m_world.GetComponent<PhysicsMotion>(entity) = next;
        m_world.MarkModified<PhysicsMotion>(entity);
    }
    if (entry.replicated)
    {
        const ReplicatedMotion update{state.velocity, state.angularVelocity, entry.teleportSerial, state.asleep};
        if (*columns.replicas->Find<ReplicatedMotion>(entity.id) != update)
        {
            *m_world.GetComponent<ReplicatedMotion>(entity) = update;
            m_world.MarkModified<ReplicatedMotion>(entity);
        }
    }
}

std::optional<CharacterCheckpoint> PhysicsAuthority::Checkpoint(PhysicsBinding target) const
{
    const auto* entry = Find(target);
    if (!entry || !entry->rider) return {};
    const auto& rider = *entry->rider;
    const auto& state = rider.state;
    const auto& move = state.move;
    const auto support = move.grounded ? m_physics.GetBody(move.groundBody) : std::nullopt;
    return CharacterCheckpoint{target, m_tick, state.lastInputSequence, entry->teleportSerial,
        move.position, state.velocity, state.inheritedVelocity, rider.vertical,
        support.has_value(), rider.jumpHeld, rider.firstMove,
        support && support->type != Physics::BodyType::Static};
}

void PhysicsAuthority::IntegrateRider(Rider& rider, const Physics::RigidBodyWorld& world,
    Physics::BodyId self, const Physics::CollisionShape& shape, Math::Vec3 position,
    Math::Vec3 requested, bool supported, float gravity, float dt)
{
    const auto& c = rider.config;
    auto& state = rider.state;
    Gameplay::CharacterMoveSettings settings;
    settings.self = self;
    settings.mask = c.filter.mask;
    settings.maxSlopeDegrees = c.maxSlopeDegrees;
    settings.maxStepHeight = c.maxStepHeight;
    settings.skin = c.skin;
    settings.groundProbe = c.groundProbe;
    settings.support = state.move.support;

    // Probe on spawn/teleport as well, so a first-tick jump can be accepted.
    const bool canJump = supported || (rider.jumpRequested && rider.firstMove &&
        Gameplay::MoveCharacter(world, shape, position, {}, settings).grounded);
    rider.firstMove = false;
    state.jumped = rider.jumpRequested && canJump && c.jumpSpeed > 0;
    rider.jumpRequested = false;
    if (state.jumped) rider.vertical = c.jumpSpeed;
    else if (supported) rider.vertical = 0;
    else rider.vertical = std::max(-c.maxFallSpeed, rider.vertical + gravity * dt);

    auto velocity = requested + state.inheritedVelocity;
    velocity.y = rider.vertical;
    state.move = Gameplay::MoveCharacter(world, shape, position, velocity * dt, settings);
    if (state.move.grounded)
    {
        rider.vertical = 0;
        state.inheritedVelocity = {};
    }
    else if (settings.support.body != Physics::BodyId::kInvalid)
    {
        // Carry already moved the capsule this tick. Transfer the swept
        // point velocity once, on the next tick, including platform rotation.
        const auto carry = state.move.supportTravel / dt;
        state.inheritedVelocity = {carry.x, 0, carry.z};
        rider.vertical += carry.y;
    }
    if (state.move.hitCeiling && rider.vertical > 0) rider.vertical = 0;
    state.velocity = (state.move.position - position) / dt;
}

void PhysicsAuthority::MoveRider(Entry& entry, float dt)
{
    auto& rider = *entry.rider;
    auto& state = rider.state;
    const auto body = m_physics.GetBody(entry.id).value();
    const bool supported = state.move.grounded &&
        m_physics.GetBody(state.move.groundBody).has_value();
    IntegrateRider(rider, m_physics, entry.id, entry.shape, body.position,
                   entry.requested, supported, m_gravity, dt);
    entry.requested = {};
    if (state.move.position != body.position &&
        !m_physics.SetTransform(entry.id, state.move.position, body.rotation))
        throw std::logic_error("Invalid character pose");
}

bool PhysicsAuthority::ConfigureRayHistory(std::uint32_t frames, std::uint32_t maxBodies)
{
    if ((frames == 0) != (maxBodies == 0) || frames > 64 || maxBodies > Physics::kMaxBodies ||
        std::uint64_t(frames) * maxBodies > 262144) return false;
    m_history = std::vector<RayRecord>(frames);
    m_frameLimit = maxBodies;
    return true;
}

HistoricalRayResult PhysicsAuthority::RaycastAt(ClientId sender, PhysicsBinding source,
    std::uint64_t tick, Math::Vec3 direction, float range, std::uint32_t mask) const
{
    using Status = HistoricalRayStatus;
    if (m_history.empty()) return {Status::Disabled};
    const auto* actor = Find(source);
    if (!sender || !actor || !m_owners.Owns(sender, source.entity.id))
        return {Status::Unauthorized};
    if (!tick || tick > m_tick || m_tick - tick >= m_history.size())
        return {Status::OutOfWindow};
    const auto& record = m_history[tick % m_history.size()];
    if (record.tick != tick || !record.frame) return {Status::IncompleteFrame};
    if (tick <= actor->lastWarpTick) return {Status::MissingSource};
    const auto origin = record.frame->Origin(actor->id);
    if (!origin) return {Status::MissingSource};

    Physics::RaycastHit hit;
    try
    {
        hit = record.frame->Raycast(*origin, direction, range,
            {.mask = mask, .includeTriggers = false, .ignoreBody = actor->id});
    }
    catch (const std::invalid_argument&) { return {Status::InvalidRay}; }
    if (!hit.Hit()) return {Status::Miss, {}, *origin, {}, {}, range};

    // A despawned wall must still stop the shot. Never retarget a recycled
    // entity or continue through it to a body that was behind it.
    const auto target = ResolveHit(hit.body);
    return {target ? Status::Hit : Status::RetiredBlocker, target.value_or(PhysicsBinding{}),
            *origin, hit.point, hit.normal, hit.distance};
}

std::optional<Math::Vec3> PhysicsAuthority::ApplyImpact(PhysicsBinding target, std::uint64_t tick,
    Math::Vec3 point, Math::Vec3 impulse)
{
    const auto* entry = Find(target);
    // Owner movement is driven separately. Never push across a teleport.
    if (!entry || entry->owner || tick <= entry->lastWarpTick || m_history.empty()) return {};
    const auto& record = m_history[tick % m_history.size()];
    if (record.tick != tick || !record.frame) return {};
    const auto mapped = m_physics.ReprojectPoint(*record.frame, entry->id, point);
    if (!mapped || !m_physics.ApplyImpulseAtPoint(entry->id, impulse, *mapped)) return {};
    return mapped;
}

PhysicsTickResult PhysicsAuthority::Step(std::uint64_t tick, double fixedDelta)
{
    if (tick <= m_tick) return PhysicsTickResult::Duplicate;
    if (tick != m_tick + 1) return PhysicsTickResult::Gap;
    if (!std::isfinite(fixedDelta) || std::abs(fixedDelta - m_physics.StepSeconds()) > 1.e-9)
        return PhysicsTickResult::WrongDelta;

    Columns columns(m_world);
    bool hasDrivers = false, hasRiders = false;
    for (auto it = m_bodies.begin(); it != m_bodies.end();)
    {
        const auto& entry = (it++)->second;
        if (!columns.Matches(m_world, entry))
        {
            Detach(entry.binding);
            columns = Columns(m_world);
            continue;
        }
        hasDrivers |= entry.seat || (entry.owner && !entry.rider);
        hasRiders |= bool(entry.rider);
    }
    const auto report = m_movement.Tick(tick, float(fixedDelta));
    for (const auto& result : report.results)
    {
        if (result.decision != AuthoritativeMovementDecision::Accepted &&
            result.decision != AuthoritativeMovementDecision::Clamped) continue;
        auto& entry = m_bodies.at(result.entityId);
        if (entry.rider)
        {
            auto& rider = *entry.rider;
            const bool jump = (result.buttonMask & Input::kButtonJump) != 0;
            rider.jumpRequested = jump && !rider.jumpHeld;
            rider.jumpHeld = jump;
            rider.state.lastInputSequence = result.inputSequence;
        }
        if (!result.mutated) continue;
        const auto p = result.previousPosition;
        const auto q = result.finalPosition;
        entry.requested = Math::Vec3{q.x - p.x, 0, q.z - p.z} / float(fixedDelta);
    }
    if (hasDrivers)
    {
        // The actor motor controls horizontal velocity. The solver retains vertical
        // motion, resolves contacts and pushes unowned dynamic props normally.
        for (auto& [id, entry] : m_bodies)
        {
            if (entry.seat)
            {
                auto& seat = *entry.seat;
                const Physics::VehicleInput idle{.brake = seat.driver ? 0.f : 1.f};
                m_physics.Drive(entry.id, seat.pending.value_or(idle));
                seat.pending.reset();
                continue;
            }
            if (!entry.owner || entry.rider) continue;
            const auto v = m_physics.GetBody(entry.id)->velocity;
            if (v.x != entry.requested.x || v.z != entry.requested.z)
                m_physics.SetLinearVelocity(entry.id, {entry.requested.x, v.y, entry.requested.z});
            entry.requested = {};
        }
    }
    m_physics.Step();
    if (hasRiders)
    {
        // Query the completed platform poses. The kinematic proxy is placed once
        // and never integrates its published velocity a second time.
        for (auto& [id, entry] : m_bodies)
            if (entry.rider) MoveRider(entry, float(fixedDelta));
    }
    m_tick = tick;
    CollectJointBreaks();
    for (auto& [id, entry] : m_bodies)
    {
        Publish(entry, columns);
        if (entry.connection) PublishJoint(entry);
    }
    (void)m_movement.ConsumeDirtyEntities();

    m_events.clear();
    for (auto hit : m_physics.GetContactEvents())
    {
        hit.step = tick;
        m_events.push_back({m_bindings.at(hit.a.id), m_bindings.at(hit.b.id), hit});
    }
    for (auto id : m_retired) m_bindings.erase(id);
    m_retired.clear();
    if (!m_history.empty())
        m_history[tick % m_history.size()] = {tick, m_physics.CaptureRayFrame(m_frameLimit)};
    return PhysicsTickResult::Advanced;
}
} // namespace SagaEngine::ServerAuthority::Simulation
