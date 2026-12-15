// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/ServerAuthority/Simulation/PhysicsAuthority.h"

#include "SagaEngine/ECS/Components/TransformComponent.h"
#include "SagaEngine/ServerAuthority/Simulation/PhysicsReplication.h"
#include "SagaEngine/Input/Commands/InputCommand.h"
#include <algorithm>
#include <cmath>
#include <utility>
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

bool ValidCharacter(const CharacterConfig& c)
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

AuthoritativeMovementCoreConfig MovementConfig()
{
    AuthoritativeMovementCoreConfig config;
    config.inputQueue.rejectOutOfOrder = true;
    config.inputQueue.alignToTick = true;
    config.maxCommandsPerClientPerTick = 1;
    return config;
}
} // namespace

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

const PhysicsAuthority::Entry* PhysicsAuthority::Find(PhysicsBinding binding) const
{
    auto it = m_bodies.find(binding.entity.id);
    if (it == m_bodies.end() || it->second.binding != binding ||
        !m_world.HasComponent<ECS::TransformComponent>(binding.entity) ||
        (it->second.replicated && (!m_world.HasComponent<ReplicatedBody>(binding.entity) ||
                                   !m_world.HasComponent<ReplicatedMotion>(binding.entity))) ||
        !m_world.HasComponent<PhysicsMotion>(binding.entity) ||
        m_world.Parent(binding.entity).IsValid()) return nullptr;
    return &it->second;
}

std::optional<PhysicsBinding> PhysicsAuthority::Attach(ECS::EntityHandle entity,
    Physics::RigidBodyDesc desc, ClientId owner)
{
    if (owner && desc.type != Physics::BodyType::Dynamic) return {};
    return AttachBody(entity, desc, owner, nullptr);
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
    Physics::RigidBodyDesc desc, ClientId owner, std::unique_ptr<Rider> rider)
{
    if (!m_world.IsValid(entity) || m_world.Parent(entity).IsValid() ||
        m_world.HasComponent<PhysicsMotion>(entity) || m_bodies.contains(entity.id)) return {};
    const auto* transform = m_world.GetComponent<ECS::TransformComponent>(entity);
    if (!transform || (rider && !Upright(transform->transform.rotation))) return {};
    desc.position = transform->transform.position;
    desc.rotation = transform->transform.rotation;
    const auto id = m_physics.AddBody(desc);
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
    Publish(it->second);
    return binding;
}

bool PhysicsAuthority::Detach(PhysicsBinding binding)
{
    const auto it = m_bodies.find(binding.entity.id);
    if (it == m_bodies.end() || it->second.binding != binding) return false;
    const auto& entry = it->second;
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
    ++m_bodies.at(target.entity.id).teleportSerial;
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

void PhysicsAuthority::Publish(const Entry& entry)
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
    auto& pose = *m_world.GetComponent<ECS::TransformComponent>(entity);
    const bool moved = pose.transform.position != state.position;
    const bool rotated = pose.transform.rotation != state.rotation;
    if (moved) { pose.transform.position = state.position; pose.MarkPositionDirty(); }
    if (rotated) { pose.transform.rotation = state.rotation; pose.MarkRotationDirty(); }
    if (moved || rotated) m_world.MarkModified<ECS::TransformComponent>(entity);
    const PhysicsMotion next{state.velocity, state.angularVelocity, state.asleep ? 1u : 0u};
    auto& motion = *m_world.GetComponent<PhysicsMotion>(entity);
    if (motion != next)
    {
        motion = next;
        m_world.MarkModified<PhysicsMotion>(entity);
    }
    if (entry.replicated)
    {
        const ReplicatedMotion update{state.velocity, state.angularVelocity, entry.teleportSerial, state.asleep};
        auto& replica = *m_world.GetComponent<ReplicatedMotion>(entity);
        if (replica != update)
        {
            replica = update;
            m_world.MarkModified<ReplicatedMotion>(entity);
        }
    }
}

void PhysicsAuthority::MoveRider(Entry& entry, float dt)
{
    auto& rider = *entry.rider;
    const auto& c = rider.config;
    auto& state = rider.state;
    const auto body = m_physics.GetBody(entry.id).value();
    Gameplay::CharacterMoveSettings settings;
    settings.self = entry.id;
    settings.mask = c.filter.mask;
    settings.maxSlopeDegrees = c.maxSlopeDegrees;
    settings.maxStepHeight = c.maxStepHeight;
    settings.skin = c.skin;
    settings.groundProbe = c.groundProbe;
    settings.support = state.move.support;

    const bool supported = state.move.grounded &&
        m_physics.GetBody(state.move.groundBody).has_value();
    // Probe on spawn/teleport as well, so a first-tick jump can be accepted.
    const bool canJump = supported || (rider.jumpRequested && rider.firstMove &&
        Gameplay::MoveCharacter(m_physics, entry.shape, body.position, {}, settings).grounded);
    rider.firstMove = false;
    state.jumped = rider.jumpRequested && canJump && c.jumpSpeed > 0;
    rider.jumpRequested = false;
    if (state.jumped) rider.vertical = c.jumpSpeed;
    else if (supported) rider.vertical = 0;
    else rider.vertical = std::max(-c.maxFallSpeed, rider.vertical + m_gravity * dt);

    auto velocity = entry.requested + state.inheritedVelocity;
    velocity.y = rider.vertical;
    entry.requested = {};
    state.move = Gameplay::MoveCharacter(m_physics, entry.shape, body.position, velocity * dt, settings);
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
    state.velocity = (state.move.position - body.position) / dt;
    if (state.move.position != body.position &&
        !m_physics.SetTransform(entry.id, state.move.position, body.rotation))
        throw std::logic_error("Invalid character pose");
}

PhysicsTickResult PhysicsAuthority::Step(std::uint64_t tick, double fixedDelta)
{
    if (tick <= m_tick) return PhysicsTickResult::Duplicate;
    if (tick != m_tick + 1) return PhysicsTickResult::Gap;
    if (!std::isfinite(fixedDelta) || std::abs(fixedDelta - m_physics.StepSeconds()) > 1.e-9)
        return PhysicsTickResult::WrongDelta;

    for (auto it = m_bodies.begin(); it != m_bodies.end();)
    {
        const auto binding = (it++)->second.binding;
        if (!Find(binding)) Detach(binding);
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
    // The actor motor controls horizontal velocity. The solver retains vertical
    // motion, resolves contacts and pushes unowned dynamic props normally.
    for (auto& [id, entry] : m_bodies)
    {
        if (!entry.owner || entry.rider) continue;
        const auto v = m_physics.GetBody(entry.id)->velocity;
        if (v.x != entry.requested.x || v.z != entry.requested.z)
            m_physics.SetLinearVelocity(entry.id, {entry.requested.x, v.y, entry.requested.z});
        entry.requested = {};
    }
    m_physics.Step();
    // Query the completed platform poses. The kinematic proxy is placed once
    // and never integrates its published velocity a second time.
    for (auto& [id, entry] : m_bodies)
        if (entry.rider) MoveRider(entry, float(fixedDelta));
    m_tick = tick;
    for (const auto& [id, entry] : m_bodies) Publish(entry);
    (void)m_movement.ConsumeDirtyEntities();

    m_events.clear();
    for (auto hit : m_physics.GetContactEvents())
    {
        hit.step = tick;
        m_events.push_back({m_bindings.at(hit.a.id), m_bindings.at(hit.b.id), hit});
    }
    for (auto id : m_retired) m_bindings.erase(id);
    m_retired.clear();
    return PhysicsTickResult::Advanced;
}
} // namespace SagaEngine::ServerAuthority::Simulation
