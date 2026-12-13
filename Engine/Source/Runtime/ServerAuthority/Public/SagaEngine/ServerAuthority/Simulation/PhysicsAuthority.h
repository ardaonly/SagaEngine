// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEngine/ECS/WorldState.h"
#include "SagaEngine/Physics/RigidBodyWorld.h"
#include "SagaEngine/ServerAuthority/Simulation/ActorOwnershipRegistry.h"
#include "SagaEngine/ServerAuthority/Simulation/AuthoritativeMovementCore.h"

#include <map>
#include <span>
#include <unordered_map>

namespace SagaEngine::ServerAuthority::Simulation
{
// Stored with a root TransformComponent. Register with the host component registry
// at startup. Local solver IDs and connection IDs never enter the ECS component.
struct PhysicsMotion
{
    Math::Vec3 linear{}, angular{};
    std::uint32_t asleep{};
    bool operator==(const PhysicsMotion&) const = default;
};

struct PhysicsBinding
{
    ECS::EntityHandle entity{};
    std::uint64_t generation{};
    bool operator==(const PhysicsBinding&) const = default;
};

struct AuthorityContact
{
    PhysicsBinding a, b;
    Physics::CollisionEvent contact; // Local diagnostics only. Use a/b for gameplay.
};

enum class PhysicsTickResult { Advanced, Duplicate, Gap, WrongDelta };

/// Simulation-thread session. The host owns the clock and the ECS. Attach/detach
/// only between ticks. No sockets, wall clock or render-frame accumulator here.
class PhysicsAuthority final
{
public:
    explicit PhysicsAuthority(ECS::WorldState& world, Physics::RigidBodyWorldConfig config,
                              std::uint64_t completedTick = 0);
    ~PhysicsAuthority();
    PhysicsAuthority(const PhysicsAuthority&) = delete;
    PhysicsAuthority& operator=(const PhysicsAuthority&) = delete;

    /// Existing root transform supplies the initial pose. Owner 0 means server only.
    [[nodiscard]] std::optional<PhysicsBinding> Attach(ECS::EntityHandle entity,
        Physics::RigidBodyDesc desc, ClientId owner = 0);
    bool Detach(PhysicsBinding binding);
    /// Only planar movement from the authenticated owner. No client-supplied poses.
    bool QueueMove(ClientId sender, PhysicsBinding target, InputCommand input);
    /// Server-side operations. They are not network commands.
    bool SetTarget(PhysicsBinding target, Math::Vec3 position, Math::Quat orientation);
    /// Replication is opt-in per binding. RegisterPhysicsReplication must run first.
    /// Register the entity separately with the host's interest/replication manager.
    bool SetReplicated(PhysicsBinding target, bool enabled);
    /// Changes become visible on the next completed tick.
    bool Teleport(PhysicsBinding target, Math::Vec3 position, Math::Quat rotation);
    bool SetShape(PhysicsBinding target, const Physics::CollisionShape& shape);
    bool Sleep(PhysicsBinding target);
    bool Impulse(PhysicsBinding target, Math::Vec3 impulse);
    [[nodiscard]] PhysicsTickResult Step(std::uint64_t tick, double fixedDelta);
    [[nodiscard]] std::uint64_t LastTick() const noexcept { return m_tick; }
    [[nodiscard]] std::span<const AuthorityContact> Contacts() const noexcept { return m_events; }
    [[nodiscard]] std::optional<Physics::BodyState> State(PhysicsBinding target) const;
    /// Authoritative scene inspection on the simulation thread. Resolve hits
    /// before using them for gameplay. Never send a solver handle over the wire.
    [[nodiscard]] const Physics::RigidBodyWorld& Queries() const noexcept { return m_physics; }
    [[nodiscard]] std::optional<PhysicsBinding> ResolveHit(Physics::BodyId body) const;
    [[nodiscard]] std::optional<Physics::BodyId> QueryId(PhysicsBinding binding) const;
    [[nodiscard]] std::optional<Vector3> ValidatedPosition(PhysicsBinding target) const;

private:
    struct Entry
    {
        PhysicsBinding binding;
        Physics::BodyId id;
        ClientId owner;
        Physics::CollisionShape shape{};
        bool replicated{};
        std::uint32_t teleportSerial{};
        Math::Vec3 requested{};
        std::uint64_t lastSequence{}, queuedTick{};
    };
    const Entry* Find(PhysicsBinding binding) const;
    void Publish(const Entry& entry);
    ECS::WorldState& m_world;
    Physics::RigidBodyWorld m_physics;
    ActorOwnershipRegistry m_owners;
    AuthoritativeMovementCore m_movement;
    std::map<EntityId, Entry> m_bodies;
    std::unordered_map<Physics::BodyId, PhysicsBinding> m_bindings;
    std::vector<Physics::BodyId> m_retired;
    std::vector<AuthorityContact> m_events;
    std::uint64_t m_tick, m_generation{};
};
} // namespace SagaEngine::ServerAuthority::Simulation
