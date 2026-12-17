// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEngine/ECS/WorldState.h"
#include "SagaEngine/Gameplay/CharacterMotor.h"
#include "SagaEngine/Physics/RigidBodyWorld.h"
#include "SagaEngine/ServerAuthority/Simulation/ActorOwnershipRegistry.h"
#include "SagaEngine/ServerAuthority/Simulation/AuthoritativeMovementCore.h"
#include "SagaEngine/ServerAuthority/Simulation/PhysicsReplication.h"

#include <map>
#include <memory>
#include <span>
#include <unordered_map>
#include <vector>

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

/// Upright capsule centred on the root transform. Dimensions in metres.
struct CharacterConfig
{
    float radius = .4f, halfHeight = .5f;
    float maxStepHeight = .3f, maxSlopeDegrees = 50.f;
    float jumpSpeed = 5.f, maxFallSpeed = 45.f;
    float skin = .01f, groundProbe = .05f;
    Physics::CollisionFilter filter{};
};

struct CharacterState
{
    Gameplay::CharacterMoveResult move;
    Math::Vec3 velocity{}; // Actual displacement per second, including carry.
    Math::Vec3 inheritedVelocity{}; // Horizontal carry retained until landing.
    std::uint64_t lastInputSequence{};
    bool jumped{};
};

/// Owner correction at a completed fixed tick. Resolve the binding through the
/// session before use. No solver handles or platform pointers cross worlds.
struct CharacterCheckpoint
{
    PhysicsBinding binding{};
    std::uint64_t tick{}, lastInputSequence{};
    std::uint32_t teleportSerial{};
    Math::Vec3 position{}, velocity{}, inheritedVelocity{};
    float vertical{};
    bool grounded{}, jumpHeld{}, firstMove{}, movingSupport{};
    bool operator==(const CharacterCheckpoint&) const = default;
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
    /// Bind server-owned cooked geometry. The host must load matching assets on
    /// peers. The primitive snapshot codec cannot encode cooked geometry.
    [[nodiscard]] std::optional<PhysicsBinding> AttachAsset(ECS::EntityHandle entity,
        Physics::RigidBodyDesc desc, const Physics::ColliderAsset& asset,
        Physics::ColliderVersion expected);
    /// A server-driven character accepts the owner's planar intent and jump button.
    /// Its collision body is kinematic. Only the motor moves it between teleports.
    [[nodiscard]] std::optional<PhysicsBinding> AttachCharacter(ECS::EntityHandle entity,
        ClientId owner, CharacterConfig config = {});
    [[nodiscard]] std::optional<CharacterState> Character(PhysicsBinding target) const;
    [[nodiscard]] std::optional<CharacterCheckpoint> Checkpoint(PhysicsBinding target) const;
    bool Detach(PhysicsBinding binding);
    /// One incoming joint per child, any number of children per parent.
    /// Server only. Both bodies must opt into replication to publish the link.
    bool Connect(PhysicsBinding parent, PhysicsBinding child, const Physics::DistanceJoint& joint);
    bool Connect(PhysicsBinding parent, PhysicsBinding child, const Physics::HingeJoint& joint);
    bool SetHingeMotor(PhysicsBinding child, Physics::HingeMotor motor);
    /// Also clears a broken joint before attaching its replacement.
    bool Disconnect(PhysicsBinding child);
    [[nodiscard]] std::optional<ReplicatedJoint> Joint(PhysicsBinding child) const;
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
    struct Rider
    {
        CharacterConfig config;
        CharacterState state;
        float vertical{};
        bool firstMove{true}, jumpHeld{}, jumpRequested{};
    };
    friend class CharacterPrediction;
    static bool ValidCharacter(const CharacterConfig& config);
    static AuthoritativeMovementCoreConfig MovementConfig();
    static void IntegrateRider(Rider& rider, const Physics::RigidBodyWorld& world,
        Physics::BodyId self, const Physics::CollisionShape& shape, Math::Vec3 position,
        Math::Vec3 requested, bool supported, float gravity, float dt);
    struct Connection
    {
        PhysicsBinding parent;
        Physics::JointId id;
        ReplicatedJoint image;
    };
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
        std::unique_ptr<Rider> rider{};
        std::optional<Connection> connection{};
        std::vector<PhysicsBinding> children{};
    };
    std::optional<PhysicsBinding> AttachBody(ECS::EntityHandle entity, Physics::RigidBodyDesc desc,
        ClientId owner, std::unique_ptr<Rider> rider, const Physics::ColliderAsset* asset = nullptr);
    template<class Desc> bool ConnectImpl(PhysicsBinding parent, PhysicsBinding child, const Desc& desc);
    void PublishJoint(Entry& child);
    void MoveRider(Entry& entry, float dt);
    const Entry* Find(PhysicsBinding binding) const;
    void Publish(const Entry& entry);
    ECS::WorldState& m_world;
    Physics::RigidBodyWorld m_physics;
    float m_gravity;
    ActorOwnershipRegistry m_owners;
    AuthoritativeMovementCore m_movement;
    std::map<EntityId, Entry> m_bodies;
    std::unordered_map<Physics::BodyId, PhysicsBinding> m_bindings;
    std::vector<Physics::BodyId> m_retired;
    std::vector<AuthorityContact> m_events;
    std::uint64_t m_tick, m_generation{};
};
} // namespace SagaEngine::ServerAuthority::Simulation
