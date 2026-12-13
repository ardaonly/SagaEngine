// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/ServerAuthority/Simulation/PhysicsAuthority.h"

#include "SagaEngine/ECS/Components/TransformComponent.h"
#include "SagaEngine/ServerAuthority/Simulation/PhysicsReplication.h"
#include <cmath>
#include <stdexcept>

namespace SagaEngine::ServerAuthority::Simulation
{
namespace
{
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
    : m_world(world), m_physics(config), m_movement(MovementConfig()), m_tick(completedTick)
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
    if (!m_world.IsValid(entity) || m_world.Parent(entity).IsValid() ||
        m_world.HasComponent<PhysicsMotion>(entity) || m_bodies.contains(entity.id)) return {};
    const auto* transform = m_world.GetComponent<ECS::TransformComponent>(entity);
    if (!transform || (owner && desc.type != Physics::BodyType::Dynamic)) return {};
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
    return entry && m_physics.SetKinematicTarget(entry->id, position, orientation);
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
        const auto state = m_physics.GetBody(entry.id).value();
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
    if (!entry || !m_physics.SetTransform(entry->id, position, rotation)) return false;
    ++m_bodies.at(target.entity.id).teleportSerial;
    return true;
}

bool PhysicsAuthority::SetShape(PhysicsBinding target, const Physics::CollisionShape& shape)
{
    const auto* entry = Find(target);
    if (!entry || !m_physics.SetShape(entry->id, shape)) return false;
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
    if (const auto* entry = Find(target)) return m_physics.GetBody(entry->id);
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
    const auto state = m_physics.GetBody(entry.id).value();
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
        if (!result.mutated) continue;
        const auto p = result.previousPosition;
        const auto q = result.finalPosition;
        m_bodies.at(result.entityId).requested = Math::Vec3{q.x - p.x, 0, q.z - p.z} / float(fixedDelta);
    }
    // The actor motor controls horizontal velocity. The solver retains vertical
    // motion, resolves contacts and pushes unowned dynamic props normally.
    for (auto& [id, entry] : m_bodies)
    {
        if (!entry.owner) continue;
        const auto v = m_physics.GetBody(entry.id)->velocity;
        if (v.x != entry.requested.x || v.z != entry.requested.z)
            m_physics.SetLinearVelocity(entry.id, {entry.requested.x, v.y, entry.requested.z});
        entry.requested = {};
    }
    m_physics.Step();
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
