// SPDX-License-Identifier: MPL-2.0
#include "SagaSandbox/Core/ScenarioRegistry.h"
#include "PhysicsActorLab.h"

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

struct FractureRun
{
    static constexpr auto title = "Fracture Lab";
    static constexpr float yaw = .46f, pitch = .43f;
    static constexpr SagaEngine::Math::Vec2 size{6.5f, 5.1f};
    static constexpr Vec3 base{-3.5f, 1.55f, 0};
    static constexpr std::array<float, 3> limits{120.f, 480.f, 1400.f};
    SagaEngine::Simulation::SimulationTick clock{64};
    PL::ActorWorld stage;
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
        structure = stage.sim.SpawnAssembly(support, parts).value();
        stage.sim.AssemblyRoots(structure, roots);
    }

    Vec3 Focus() const { return {0, 3.2f, 0}; }
    Vec3 DropPoint() const { return {1.94f, 3.1f + height + .36f, Track(lane)}; }

    void Drop()
    {
        if (weight)
        {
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
    }

    void Tick()
    {
        stage.Step();
        for (const auto& event : stage.sim.JointBreaks()) last = event;
        stage.sim.AssemblyRoots(structure, roots);
    }

    void Draw(PL::DD::Recorder& draw) const
    {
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
        ImGui::Text("64 Hz   Tick %llu", static_cast<unsigned long long>(stage.sim.LastTick()));
        ImGui::Separator();
        for (int row = 0; row < 3; ++row)
        {
            const bool intact = roots[3 * row + 1] == support;
            ImGui::PushID(row);
            ImGui::RadioButton("##track", &lane, row);
            ImGui::SameLine();
            ImGui::Text("%.0f Nm    %s", limits[row], intact ? "Supported" : "Released");
            ImGui::PopID();
        }
        ImGui::SliderFloat("Mass", &mass, .25f, 12.f, "%.2f kg", ImGuiSliderFlags_AlwaysClamp);
        ImGui::SliderFloat("Height", &height, .25f, 3.5f, "%.2f m", ImGuiSliderFlags_AlwaysClamp);
        if (ImGui::Button("Drop weight")) Drop();
        ImGui::SameLine();
        ImGui::Checkbox("Markers", &markers);
        if (last)
        {
            ImGui::Text("Break tick %llu", static_cast<unsigned long long>(last->tick));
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
