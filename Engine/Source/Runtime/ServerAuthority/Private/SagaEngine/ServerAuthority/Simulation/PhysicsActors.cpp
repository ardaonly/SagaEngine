// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/ServerAuthority/Simulation/PhysicsAuthority.h"
#include "SagaEngine/ECS/Components/TransformComponent.h"

#include <cmath>
#include <limits>

namespace SagaEngine::ServerAuthority::Simulation
{
std::optional<PhysicsBinding> PhysicsAuthority::AttachVehicle(ECS::EntityHandle entity,
    Physics::RigidBodyDesc chassis, const Physics::VehicleConfig& config)
{
    if (chassis.type != Physics::BodyType::Dynamic || chassis.shape.type != Physics::ShapeType::Box ||
        chassis.isTrigger || chassis.fixedRotation || !config.Valid()) return {};
    auto seat = std::make_unique<DriverSeat>();
    const auto binding = Attach(entity, chassis);
    if (!binding) return {};
    auto& entry = m_bodies.at(entity.id);
    if (!m_physics.InstallVehicle(entry.id, config))
    {
        Detach(*binding);
        return {};
    }
    entry.seat = std::move(seat);
    return binding;
}

std::uint64_t PhysicsAuthority::SetDriver(PhysicsBinding car, ClientId driver)
{
    const auto* entry = Find(car);
    if (!entry || !entry->seat) return 0;
    auto& seat = *entry->seat;
    if (seat.epoch == std::numeric_limits<std::uint64_t>::max()) return 0;
    ++seat.epoch;
    seat.pending.reset();
    seat.lastSequence = 0;
    seat.driver = driver;
    m_physics.Drive(entry->id, {.brake = driver ? 0.f : 1.f});
    return seat.epoch;
}

void PhysicsAuthority::ReleaseDriver(ClientId driver)
{
    if (!driver) return;
    for (const auto& [id, entry] : m_bodies)
        if (entry.seat && entry.seat->driver == driver) (void)SetDriver(entry.binding, 0);
}

bool PhysicsAuthority::QueueDrive(ClientId sender, PhysicsBinding car, const DriveCommand& command)
{
    const auto* entry = Find(car);
    if (!entry || !entry->seat || !sender || command.tick != m_tick + 1 || !command.input.Valid())
        return false;
    auto& seat = *entry->seat;
    if (seat.driver != sender || command.epoch != seat.epoch || seat.pending ||
        command.sequence <= seat.lastSequence) return false;
    seat.pending = command.input;
    seat.lastSequence = command.sequence;
    return true;
}

std::optional<Physics::VehicleState> PhysicsAuthority::Vehicle(PhysicsBinding car) const
{
    const auto* entry = Find(car);
    return entry && entry->seat ? m_physics.Vehicle(entry->id) : std::nullopt;
}

void PhysicsAuthority::DestroyRagdoll(const PhysicsRagdoll& doll)
{
    for (auto it = doll.parts.rbegin(); it != doll.parts.rend(); ++it)
        if (Detach(*it)) (void)m_world.DestroyEntity(it->entity);
}

std::optional<PhysicsRagdoll> PhysicsAuthority::SpawnRagdoll(Math::Vec3 pelvis,
    Math::Quat rotation, Physics::CollisionFilter filter)
{
    using Math::Vec3;
    using Math::Quat;
    using Shape = Physics::CollisionShape;
    using Part = DollPart;
    if (!pelvis.IsFinite() || !std::isfinite(rotation.NormSq()) || rotation.NormSq() < 1.e-8f ||
        !filter.layer || (filter.layer & filter.mask)) return {};
    rotation = rotation.Normalized();
    PhysicsRagdoll doll;
    const auto point = [&](Vec3 local) { return pelvis + rotation.Rotate(local); };
    const auto add = [&](Part part, Vec3 centre, Shape shape, float mass, Quat orientation = Quat::Identity()) {
        Physics::RigidBodyDesc d;
        d.shape = shape;
        d.mass = mass;
        d.friction = .75f;
        d.restitution = 0;
        d.angularDamping = .35f;
        d.collisionLayer = filter.layer;
        d.collisionMask = filter.mask;
        const auto entity = m_world.CreateEntity();
        if (!entity.IsValid()) return false;
        auto& t = m_world.AddComponent<ECS::TransformComponent>(entity).transform;
        t.position = point(centre);
        t.rotation = rotation * orientation;
        auto binding = Attach(entity, d);
        if (!binding)
        {
            (void)m_world.DestroyEntity(entity);
            return false;
        }
        doll.parts[static_cast<std::size_t>(part)] = *binding;
        return true;
    };
    const auto cone = [&](Part a, Part b, Vec3 p, Vec3 axis, float swing, float twist) {
        return Connect(doll[a], doll[b], Physics::SwingTwistJoint{point(p), rotation.Rotate(axis), swing, twist});
    };
    const auto hinge = [&](Part a, Part b, Vec3 p, float sign) {
        return Connect(doll[a], doll[b], Physics::HingeJoint{point(p), rotation.Rotate({sign, 0, 0}), -.06f, 2.35f});
    };
    const auto side = [&](float sign, Part arm, Part forearm, Part thigh, Part shin) {
        const Vec3 hip{.11f * sign, -.08f, 0};
        const Vec3 shoulder{.22f * sign, .41f, 0};
        const Quat angle = Quat::FromAxisAngle({0, 0, 1}, .38f * sign);
        const Vec3 down = angle.Rotate({0, -1, 0});
        return add(arm, shoulder + down * .16f, Shape::Capsule(.067f, .105f), 3, angle) &&
            add(forearm, shoulder + down * .48f, Shape::Capsule(.06f, .12f), 2, angle) &&
            add(thigh, hip - Vec3{0, .21f, 0}, Shape::Capsule(.09f, .13f), 8) &&
            add(shin, hip - Vec3{0, .635f, 0}, Shape::Capsule(.073f, .15f), 5) &&
            cone(Part::Chest, arm, shoulder, down, 1.45f, .85f) &&
            hinge(arm, forearm, shoulder + down * .32f, -1) &&
            cone(Part::Pelvis, thigh, hip, {0, -1, 0}, .95f, .5f) &&
            hinge(thigh, shin, hip - Vec3{0, .42f, 0}, 1);
    };
    const bool complete = add(Part::Pelvis, {}, Shape::Box(.18f, .105f, .115f), 11) &&
        add(Part::Chest, {0, .29f, 0}, Shape::Box(.2f, .19f, .12f), 17) &&
        add(Part::Head, {0, .64f, 0}, Shape::Sphere(.135f), 5) &&
        cone(Part::Pelvis, Part::Chest, {0, .1f, 0}, Vec3::Up(), .45f, .4f) &&
        cone(Part::Chest, Part::Head, {0, .49f, 0}, Vec3::Up(), .6f, .55f) &&
        side(-1, Part::LeftArm, Part::LeftForearm, Part::LeftThigh, Part::LeftShin) &&
        side(1, Part::RightArm, Part::RightForearm, Part::RightThigh, Part::RightShin);
    if (complete) return doll;
    DestroyRagdoll(doll);
    return {};
}
} // namespace SagaEngine::ServerAuthority::Simulation
