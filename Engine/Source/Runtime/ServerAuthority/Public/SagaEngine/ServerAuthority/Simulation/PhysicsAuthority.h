// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEngine/ECS/WorldState.h"
#include "SagaEngine/Gameplay/CharacterMotor.h"
#include "SagaEngine/Physics/RigidBodyWorld.h"
#include "SagaEngine/ServerAuthority/Simulation/ActorOwnershipRegistry.h"
#include "SagaEngine/ServerAuthority/Simulation/AuthoritativeMovementCore.h"
#include "SagaEngine/ServerAuthority/Simulation/PhysicsReplication.h"

#include <array>
#include <map>
#include <memory>
#include <optional>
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

/// Local pose and weld pivot are relative to the anchor, even for nested parts.
/// An empty parent connects directly to the anchor. Others refer to earlier pieces.
struct AssemblyPiece
{
    std::optional<std::size_t> parent{};
    Math::Vec3 position{};
    Math::Quat rotation = Math::Quat::Identity();
    Physics::CollisionShape shape{};
    Physics::CollisionFilter filter{};
    float mass = 1.f;
    Physics::FixedJoint weld{};
};

/// Bindings for one server-owned structure. The host owns the static anchor.
class PhysicsAssembly
{
public:
    [[nodiscard]] PhysicsBinding Anchor() const noexcept { return m_anchor; }
    [[nodiscard]] std::span<const PhysicsBinding> Parts() const noexcept { return m_parts; }
private:
    friend class PhysicsAuthority;
    // Local identity only. A restarted authority can bind the same ECS handles
    // in the same order, even if the previous authority has been destroyed.
    struct Session {};
    std::shared_ptr<const Session> m_session;
    PhysicsBinding m_anchor{};
    std::vector<PhysicsBinding> m_parts;
    std::vector<std::optional<std::size_t>> m_parents;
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

struct DriveCommand
{
    std::uint64_t epoch{}, tick{}, sequence{};
    Physics::VehicleInput input{};
};

enum class DollPart : std::size_t
{
    Pelvis, Chest, Head, LeftArm, LeftForearm, RightArm, RightForearm,
    LeftThigh, LeftShin, RightThigh, RightShin, Count
};

struct PhysicsRagdoll
{
    std::array<PhysicsBinding, static_cast<std::size_t>(DollPart::Count)> parts{};
    PhysicsBinding operator[](DollPart part) const { return parts.at(static_cast<std::size_t>(part)); }
};

/// Host-only, instantaneous impulse. Radii in metres, peak in N s.
struct RadialImpulse
{
    Math::Vec3 origin{};
    float radius{}, peak{}, innerRadius{};
    std::uint32_t targetMask = ~0u;
    std::uint32_t coverMask = ~0u; // Zero disables occlusion.
};

struct RadialImpact
{
    PhysicsBinding target{};
    Math::Vec3 point{}, impulse{};
    std::optional<Math::Vec3> obstruction{}; // Blocked targets receive zero impulse.
};

struct AuthorityContact
{
    PhysicsBinding a, b;
    Physics::CollisionEvent contact; // Local diagnostics only. Use a/b for gameplay.
};

/// Server-local failure loads. Binding generations survive entity slot reuse.
struct AuthorityJointBreak
{
    PhysicsBinding parent, child;
    std::uint64_t tick{};
    Physics::JointKind kind{};
    Math::Vec3 pointA{}, pointB{};
    float force{}, torque{};
};

enum class HistoricalRayStatus
{
    Disabled, Unauthorized, OutOfWindow, IncompleteFrame, MissingSource,
    InvalidRay, Miss, RetiredBlocker, Hit
};

struct HistoricalRayResult
{
    HistoricalRayStatus status{};
    PhysicsBinding target{}; // Usable only on Hit. Never exposes a solver ID.
    Math::Vec3 origin{}, point{}, normal{};
    float distance{};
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
    bool Connect(PhysicsBinding parent, PhysicsBinding child, const Physics::SwingTwistJoint& joint);
    bool Connect(PhysicsBinding parent, PhysicsBinding child, const Physics::FixedJoint& joint);
    bool SetHingeMotor(PhysicsBinding child, Physics::HingeMotor motor);
    /// Also clears a broken joint before attaching its replacement.
    bool Disconnect(PhysicsBinding child);
    [[nodiscard]] std::optional<ReplicatedJoint> Joint(PhysicsBinding child) const;
    /// The server always simulates the chassis. Pass zero to release the seat.
    /// A new nonzero epoch invalidates all previous commands, even on re-entry.
    [[nodiscard]] std::optional<PhysicsBinding> AttachVehicle(ECS::EntityHandle entity,
        Physics::RigidBodyDesc chassis, const Physics::VehicleConfig& config = {});
    [[nodiscard]] std::uint64_t SetDriver(PhysicsBinding car, ClientId driver);
    void ReleaseDriver(ClientId driver);
    bool QueueDrive(ClientId sender, PhysicsBinding car, const DriveCommand& command);
    [[nodiscard]] std::optional<Physics::VehicleState> Vehicle(PhysicsBinding car) const;

    /// Creates root entities, unreplicated by default. Use a separate local
    /// session for cosmetic dolls. The default filter excludes other layer-2 bodies.
    [[nodiscard]] std::optional<PhysicsRagdoll> SpawnRagdoll(Math::Vec3 pelvis,
        Math::Quat rotation = Math::Quat::Identity(), Physics::CollisionFilter filter = {2, ~2u});
    void DestroyRagdoll(const PhysicsRagdoll& doll);

    /// Spawn dynamic pieces on a static solid. Replication requires a replicated
    /// anchor. The host registers each returned entity with its interest manager.
    [[nodiscard]] std::optional<PhysicsAssembly> SpawnAssembly(PhysicsBinding anchor,
        std::span<const AssemblyPiece> pieces, bool replicate = false);
    /// One root per input piece. Supported parts resolve to the anchor, detached
    /// groups to their highest surviving part and missing bindings to {}.
    /// Assemblies from another session yield one empty binding per part.
    void AssemblyRoots(const PhysicsAssembly& assembly, std::vector<PhysicsBinding>& roots) const;
    /// A stale or foreign assembly cannot tear down this session's bodies.
    void DestroyAssembly(const PhysicsAssembly& assembly);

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
    /// Call once per server event between ticks. Only unowned dynamic solids respond.
    /// Linear falloff to the nearest surface, with a single cover ray per target.
    /// Invalid settings return nullopt. Valid calls may have no targets.
    [[nodiscard]] std::optional<std::vector<RadialImpact>> ApplyRadialImpulse(
        const RadialImpulse& blast);
    /// Opt in to recording completed ticks, newest included. (0, 0) releases history.
    /// At most 64 frames and 262144 body poses. Reconfiguration clears the window.
    /// If a frame exceeds maxBodies it is unavailable, never partially recorded.
    bool ConfigureRayHistory(std::uint32_t frames, std::uint32_t maxBodies);
    /// Host supplies authenticated sender, validated tick, range and layers. The
    /// origin is the owned body's historical root. Excludes self and sensors.
    /// No interpolation, live fallback, damage, or mutation of the running world.
    [[nodiscard]] HistoricalRayResult RaycastAt(ClientId sender, PhysicsBinding source,
        std::uint64_t tick, Math::Vec3 direction, float range, std::uint32_t mask = ~0u) const;

    [[nodiscard]] PhysicsTickResult Step(std::uint64_t tick, double fixedDelta);
    [[nodiscard]] std::uint64_t LastTick() const noexcept { return m_tick; }
    [[nodiscard]] std::span<const AuthorityContact> Contacts() const noexcept { return m_events; }
    /// Valid until the next successful Step. ReplicatedJoint retains the broken state.
    [[nodiscard]] std::span<const AuthorityJointBreak> JointBreaks() const noexcept { return m_breaks; }
    [[nodiscard]] std::optional<Physics::CollisionShape> PrimitiveShape(PhysicsBinding target) const;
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
    friend class PhysicsFireControl;
    std::optional<Math::Vec3> ApplyImpact(PhysicsBinding target, std::uint64_t tick,
        Math::Vec3 point, Math::Vec3 impulse);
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
    struct DriverSeat
    {
        ClientId driver{};
        std::uint64_t epoch{}, lastSequence{};
        std::optional<Physics::VehicleInput> pending;
    };
    struct Entry
    {
        PhysicsBinding binding;
        Physics::BodyId id;
        ClientId owner;
        Physics::CollisionShape shape{};
        bool replicated{};
        std::uint32_t teleportSerial{};
        std::uint64_t lastWarpTick{};
        Math::Vec3 requested{};
        std::uint64_t lastSequence{}, queuedTick{};
        std::unique_ptr<Rider> rider{};
        std::unique_ptr<DriverSeat> seat{};
        std::optional<Connection> connection{};
        std::vector<PhysicsBinding> children{};
    };
    std::optional<PhysicsBinding> AttachBody(ECS::EntityHandle entity, Physics::RigidBodyDesc desc,
        ClientId owner, std::unique_ptr<Rider> rider, const Physics::ColliderAsset* asset = nullptr);
    template<class Desc> bool ConnectImpl(PhysicsBinding parent, PhysicsBinding child, const Desc& desc);
    void CollectJointBreaks();
    void PublishJoint(Entry& child);
    void MoveRider(Entry& entry, float dt);
    const Entry* Find(PhysicsBinding binding) const;
    struct Columns;
    void Publish(const Entry& entry, const Columns& columns);
    const std::shared_ptr<const PhysicsAssembly::Session> m_assemblySession =
        std::make_shared<PhysicsAssembly::Session>();
    ECS::WorldState& m_world;
    Physics::RigidBodyWorld m_physics;
    float m_gravity;
    ActorOwnershipRegistry m_owners;
    AuthoritativeMovementCore m_movement;
    std::map<EntityId, Entry> m_bodies;
    std::unordered_map<Physics::BodyId, PhysicsBinding> m_bindings;
    std::vector<Physics::BodyId> m_retired;
    std::vector<AuthorityContact> m_events;
    std::vector<AuthorityJointBreak> m_breaks;
    struct RayRecord
    {
        std::uint64_t tick{};
        std::optional<Physics::RaycastFrame> frame;
    };
    std::vector<RayRecord> m_history;
    std::uint32_t m_frameLimit{};
    std::uint64_t m_tick, m_generation{};
};
} // namespace SagaEngine::ServerAuthority::Simulation
