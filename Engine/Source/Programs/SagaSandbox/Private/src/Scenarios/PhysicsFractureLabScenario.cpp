// SPDX-License-Identifier: MPL-2.0
#include "SagaSandbox/Core/ScenarioRegistry.h"
#include "PhysicsActorLab.h"
#if __has_include("SagaEngine/Replication/EcsSnapshotCodec.h")
#include "SagaEngine/Replication/ReplicationManager.h"
#include "SagaEngine/ServerAuthority/Simulation/PhysicsReplicaView.h"
#endif

#include <array>
#include <optional>
#include <vector>

namespace SagaSandbox
{
namespace
{
namespace PL = PhysicsLab;
using namespace SagaEngine::ServerAuthority::Simulation;
using SagaEngine::Math::Vec3;

#if __has_include("SagaEngine/Replication/EcsSnapshotCodec.h")
struct FractureClient
{
    SagaEngine::Replication::Interest::InterestManager interest{{.viewRadius = 24, .cullRadius = 32}};
    SagaEngine::Replication::ReplicationManager manager;
    std::unique_ptr<PhysicsReplicaView> view;
    std::vector<std::uint8_t> packet;
    SagaEngine::ECS::EntityHandle observer{};
    std::uint64_t advertised{};
    unsigned breaks{}, lost{}, repairs{};
    std::optional<Vec3> flash;
    std::uint64_t flashUntil{};
    bool show{}, loseBreak{};

    void Begin()
    {
        if (!manager.BeginEcsReplication(1, observer))
            throw std::logic_error("Cannot start fracture replication");
    }

    void Rejoin()
    {
        view = std::make_unique<PhysicsReplicaView>();
        advertised = breaks = lost = repairs = 0;
        flash.reset();
        Begin();
    }

    void Init(PL::ActorWorld& stage, PhysicsBinding anchor, PhysicsBinding floor,
              const PhysicsAssembly& assembly)
    {
        observer = anchor.entity;
        manager.Initialize(1);
        manager.SetWorldState(&stage.ecs);
        manager.SetInterestManager(&interest);
        manager.SetReplicationFrequency(64);
        if (!stage.sim.SetReplicated(floor, true))
            throw std::logic_error("Cannot replicate the floor");
        manager.RegisterEcsEntity(observer);
        manager.RegisterEcsEntity(floor.entity);
        for (auto part : assembly.Parts()) manager.RegisterEcsEntity(part.entity);
        manager.AddClient(1);
        interest.BindObserver(1, observer.id);
        Rejoin();
    }

    void Tick(std::uint64_t now, bool failure)
    {
        using SagaEngine::Client::Replication::ApplyOutcome;
        if (now >= flashUntil) flash.reset();
        manager.GatherZoneUpdates(1.f / 64, now);
        packet.clear();
        const bool sent = manager.SendZoneUpdates(1, [&](const std::uint8_t* data, std::size_t n) {
            packet.assign(data, data + n);
            return true;
        });
        if (sent)
        {
            advertised = now;
            // Drop after enqueue so the server still advances its baseline.
            if (loseBreak && failure)
            {
                loseBreak = false;
                ++lost;
            }
            else
            {
                const auto outcome = view->Receive(packet);
                if (outcome == ApplyOutcome::Ok)
                {
                    for (const auto& event : view->JointBreaks())
                    {
                        ++breaks;
                        const auto* pose = view->World().GetComponent<SagaEngine::ECS::TransformComponent>(
                            event.child.id);
                        if (pose)
                        {
                            flash = pose->transform.position;
                            flashUntil = now + 24;
                        }
                    }
                }
                else if (outcome != ApplyOutcome::MissingBaseline)
                    throw std::logic_error("Fracture snapshot rejected");
            }
        }
        // The local heartbeat also catches loss of the final motion packet.
        if (view->PollResync(now, advertised))
        {
            Begin();
            ++repairs;
        }
    }

    void Draw(PL::DD::Recorder& draw) const
    {
        // Use only the received ECS image. A partial baseline can lack an ancestor.
        const auto& world = view->World();
        if (flash) draw.Text3D(*flash, "BREAK", PL::Overlay(PL::Gold), 16);
        for (const auto id : world.GetAliveEntities())
        {
            const auto* body = world.GetComponent<ReplicatedBody>(id);
            const auto* pose = world.GetComponent<SagaEngine::ECS::TransformComponent>(id);
            if (!body || !pose) continue;
            auto color = PL::Muted;
            if (body->type == PL::P::BodyType::Static)
                color = id == observer.id ? PL::Solid : PL::Muted;
            else if (body->shape.type == PL::P::ShapeType::Sphere)
                color = PL::Sensor;
            else if (const auto root = view->FixedRoot(id))
                color = root->supported ? PL::Blue : PL::Red;
            PL::P::DrawCollider(draw, body->shape, pose->transform.position,
                                pose->transform.rotation, PL::SolidStyle(color));
        }
    }

    void Controls()
    {
        ImGui::Separator();
        ImGui::Checkbox("Client view", &show);
        ImGui::SameLine();
        if (ImGui::Button("Rejoin")) Rejoin();
        ImGui::Checkbox("Drop next break frame", &loseBreak);
        ImGui::Text("Client tick %llu   Breaks %u", static_cast<unsigned long long>(view->LastTick()), breaks);
        ImGui::Text("Lost %u   Resyncs %u", lost, repairs);
        if (show) ImGui::TextWrapped("Client colors come from received welds. "
                                     "Rejoining restores damage without replaying breaks.");
    }
};
#endif

struct FractureRun
{
    static constexpr auto title = "Fracture Lab";
    static constexpr float yaw = .46f, pitch = .43f;
    static constexpr SagaEngine::Math::Vec2 size{6.5f, 5.1f};
    static constexpr Vec3 base{-3.5f, 1.55f, 0};
    static constexpr std::array<float, 3> limits{120.f, 480.f, 1400.f};
    SagaEngine::Simulation::SimulationTick clock{64};
    PL::ActorWorld stage;
#if __has_include("SagaEngine/Replication/EcsSnapshotCodec.h")
    FractureClient client;
#endif
    PhysicsBinding floor{}, support{};
    PhysicsAssembly structure;
    std::vector<PhysicsBinding> roots;
    std::optional<PhysicsBinding> weight;
    std::optional<AuthorityJointBreak> last;
    int lane = 1;
    float mass = 2.f, height = 2.5f;
    bool markers = true;

    static float Track(int index) { return (float(index) - 1.f) * 1.65f; }

    FractureRun()
    {
        floor = stage.Box({0, -.15f, 0}, {5.6f, .15f, 3.8f});
        support = stage.Box(base, {.42f, 1.55f, 2.5f});
        std::array<AssemblyPiece, 9> parts{};
        for (int row = 0; row < 3; ++row)
        {
            for (int segment = 0; segment < 3; ++segment)
            {
                const auto index = static_cast<std::size_t>(3 * row + segment);
                auto& part = parts[index];
                const float start = .44f + 2.f * float(segment);
                part.position = {start + 1, 1.42f, Track(row)};
                part.shape = PL::P::CollisionShape::Box(.975f, .13f, .75f);
                if (segment) part.parent = index - 1;
                part.weld.pivot = {start, 1.42f, Track(row)};
                // Only the middle weld can fail. The two outer slabs stay together.
                if (segment == 1) part.weld.breakTorque = limits[row];
            }
        }
#if __has_include("SagaEngine/Replication/EcsSnapshotCodec.h")
        if (!stage.sim.SetReplicated(support, true))
            throw std::logic_error("Cannot replicate the support");
        structure = stage.sim.SpawnAssembly(support, parts, true).value();
        client.Init(stage, support, floor, structure);
#else
        structure = stage.sim.SpawnAssembly(support, parts).value();
#endif
        stage.sim.AssemblyRoots(structure, roots);
    }

    Vec3 Focus() const { return {0, 3.2f, 0}; }
    Vec3 DropPoint() const { return {1.94f, 3.1f + height + .36f, Track(lane)}; }

    void Drop()
    {
        if (weight)
        {
#if __has_include("SagaEngine/Replication/EcsSnapshotCodec.h")
            client.manager.UnregisterEntity(weight->entity.id);
            client.interest.RemoveEntity(weight->entity.id);
#endif
            if (stage.sim.Detach(*weight)) (void)stage.ecs.DestroyEntity(weight->entity);
            weight.reset();
        }
        PL::P::RigidBodyDesc d;
        d.type = PL::P::BodyType::Dynamic;
        d.shape = PL::P::CollisionShape::Sphere(.36f);
        d.mass = mass;
        d.restitution = .05f;
        d.continuous = true;
        const auto entity = stage.Entity(DropPoint());
        weight = stage.sim.Attach(entity, d);
        if (!weight)
        {
            (void)stage.ecs.DestroyEntity(entity);
            throw std::logic_error("Cannot create the drop weight");
        }
#if __has_include("SagaEngine/Replication/EcsSnapshotCodec.h")
        if (!stage.sim.SetReplicated(*weight, true))
            throw std::logic_error("Cannot replicate the weight");
        client.manager.RegisterEcsEntity(weight->entity);
#endif
    }

    void Tick()
    {
        stage.Step();
#if __has_include("SagaEngine/Replication/EcsSnapshotCodec.h")
        client.Tick(stage.sim.LastTick(), !stage.sim.JointBreaks().empty());
#endif
        for (const auto& event : stage.sim.JointBreaks()) last = event;
        stage.sim.AssemblyRoots(structure, roots);
    }

    void Draw(PL::DD::Recorder& draw) const
    {
#if __has_include("SagaEngine/Replication/EcsSnapshotCodec.h")
        if (client.show) { client.Draw(draw); return; }
#endif
        stage.Draw(draw, floor, PL::Muted);
        stage.Draw(draw, support, PL::Solid);
        const auto parts = structure.Parts();
        for (std::size_t i = 0; i < parts.size(); ++i)
        {
            const auto tint = roots[i] != support ? PL::Red :
                (int(i / 3) == lane ? PL::Gold : PL::Blue);
            stage.Draw(draw, parts[i], tint);
        }
        if (weight) stage.Draw(draw, *weight, PL::Sensor);
        if (!markers) return;
        const auto drop = DropPoint();
        draw.Sphere(drop, .36f, PL::Overlay(PL::Sensor, 1));
        draw.Line(drop - Vec3{0, .36f, 0}, {drop.x, 3.1f, drop.z}, PL::Overlay(PL::Sensor, 1));
        for (int row = 0; row < 3; ++row)
        {
            const auto color = roots[3 * row + 1] == support ? PL::Sensor : PL::Red;
            const float z = Track(row);
            draw.Line({-1.06f, 3.11f, z - .72f}, {-1.06f, 3.11f, z + .72f}, PL::Overlay(color, 3));
            draw.Text3D({-1.06f, 3.36f, z}, std::to_string(int(limits[row])) + " Nm",
                        PL::Overlay({}), 14);
        }
    }

    void Controls()
    {
        ImGui::Text("Server 64 Hz   Tick %llu", static_cast<unsigned long long>(stage.sim.LastTick()));
#if __has_include("SagaEngine/Replication/EcsSnapshotCodec.h")
        client.Controls();
#endif
        ImGui::Separator();
        for (int row = 0; row < 3; ++row)
        {
            const auto index = static_cast<std::size_t>(3 * row + 1);
            const char* status = roots[index] == support ? "Supported" : "Released";
#if __has_include("SagaEngine/Replication/EcsSnapshotCodec.h")
            if (client.show)
            {
                const auto root = client.view->FixedRoot(structure.Parts()[index].entity.id);
                status = !root ? "Pending" : root->supported ? "Supported" : "Released";
            }
#endif
            ImGui::PushID(row);
            ImGui::RadioButton("##track", &lane, row);
            ImGui::SameLine();
            ImGui::Text("%.0f Nm    %s", limits[row], status);
            ImGui::PopID();
        }
        ImGui::SliderFloat("Mass", &mass, .25f, 12.f, "%.2f kg", ImGuiSliderFlags_AlwaysClamp);
        ImGui::SliderFloat("Height", &height, .25f, 3.5f, "%.2f m", ImGuiSliderFlags_AlwaysClamp);
        if (ImGui::Button("Drop weight")) Drop();
        ImGui::SameLine();
        ImGui::Checkbox("Markers", &markers);
        if (last)
        {
            ImGui::Text("Server break tick %llu", static_cast<unsigned long long>(last->tick));
            ImGui::Text("Load %.1f N    %.1f Nm", last->force, last->torque);
        }
        ImGui::TextWrapped("Select a deck, then drop a weight onto its tip. "
                           "Red slabs have lost their support. Reset restores all three decks.");
    }
};

class PhysicsFractureLabScenario final : public PL::ActorLab<FractureRun>
{
public:
    static constexpr ScenarioDescriptor kDescriptor{
        "physics_fracture_lab", "Fracture Lab", "Physics",
        "Drop a weight on three cantilevers and inspect the welded sections that fall together."};
    const ScenarioDescriptor& GetDescriptor() const noexcept override { return kDescriptor; }
};
} // namespace
SAGA_SANDBOX_REGISTER_SCENARIO(PhysicsFractureLabScenario);
} // namespace SagaSandbox
