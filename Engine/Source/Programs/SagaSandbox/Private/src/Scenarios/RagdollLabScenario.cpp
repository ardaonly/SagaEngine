// SPDX-License-Identifier: MPL-2.0
#include "SagaSandbox/Core/ScenarioRegistry.h"
#include "PhysicsActorLab.h"

namespace SagaSandbox
{
namespace
{
namespace PL = PhysicsLab;
using namespace SagaEngine::ServerAuthority::Simulation;
using SagaEngine::Math::Vec3;
using SagaEngine::Math::Quat;

struct DollStage
{
    PL::ActorWorld stage;
    PhysicsRagdoll doll;
    PhysicsBinding floor, step;
    Vec3 offset;
    bool gameplay;

    explicit DollStage(bool authoritative) : offset{authoritative ? -2.7f : 2.7f, 0, 0}, gameplay(authoritative)
    {
        floor = stage.Box({0, -.15f, 0}, {2.55f, .15f, 2.5f});
        step = stage.Box({-.95f, .32f, 0}, {.7f, .32f, 1.3f});
        doll = stage.sim.SpawnRagdoll({-.36f, 2.45f, 0},
            Quat::FromAxisAngle({0, 0, 1}, -.24f)).value();
    }

    void Push(float force)
    {
        if (!stage.sim.Impulse(doll[DollPart::Chest], {force, 20, 8}))
            throw std::runtime_error("Chest impulse rejected");
    }

    void Draw(PL::DD::Recorder& draw, bool skeleton) const
    {
        const auto color = gameplay ? PL::Blue : PL::Gold;
        const auto body = [&](PhysicsBinding part, PL::DD::Color tint) {
            const auto state = stage.sim.State(part).value();
            PL::P::DrawCollider(draw, stage.sim.PrimitiveShape(part).value(),
                state.position + offset, state.rotation, PL::SolidStyle(tint));
        };
        body(floor, PL::Muted);
        body(step, PL::Solid);
        for (auto part : doll.parts)
        {
            body(part, part == doll[DollPart::Head] ? PL::Sensor : color);
            if (!skeleton) continue;
            const auto joint = stage.sim.Joint(part);
            if (!joint) continue;
            for (auto parent : doll.parts)
                if (parent.generation == joint->parentGeneration)
                {
                    const auto p = stage.sim.State(part)->position + offset;
                    const auto q = stage.sim.State(parent)->position + offset;
                    draw.Line(p, q, PL::Overlay({}, 1.5f));
                    draw.Sphere(p, .025f, PL::Overlay(joint->kind == PL::P::JointKind::Hinge
                        ? PL::Red : PL::Sensor));
                    break;
                }
        }
        draw.Text3D(offset + Vec3{0, 3.75f, 0}, gameplay ? "SERVER" : "LOCAL EFFECT",
                    PL::Overlay(color), 16, {-42, 0});
    }
};

struct RagdollRun
{
    static constexpr auto title = "Ragdoll Lab";
    static constexpr float yaw = .12f, pitch = .23f;
    static constexpr SagaEngine::Math::Vec2 size{5.9f, 3.3f};
    SagaEngine::Simulation::SimulationTick clock{64};
    DollStage server{true}, effect{false};
    bool skeleton = true;
    float force = 42;

    void Tick()
    {
        server.stage.Step();
        effect.stage.Step();
    }
    Vec3 Focus() const { return {0, 1.65f, 0}; }
    void Draw(PL::DD::Recorder& draw) const
    {
        server.Draw(draw, skeleton);
        effect.Draw(draw, skeleton);
    }
    void Controls()
    {
        ImGui::Text("64 Hz   Tick %llu", static_cast<unsigned long long>(server.stage.sim.LastTick()));
        ImGui::TextDisabled("11 bodies / 4 hinges / 6 cones");
        ImGui::Checkbox("Skeleton overlay", &skeleton);
        ImGui::SliderFloat("Impulse", &force, -80.f, 80.f, "%.0f Ns", ImGuiSliderFlags_AlwaysClamp);
        if (ImGui::Button("Push server")) server.Push(force);
        ImGui::SameLine();
        if (ImGui::Button("Push local")) effect.Push(force);
        ImGui::Separator();
        const auto left = server.stage.sim.State(server.doll[DollPart::Pelvis]).value();
        const auto right = effect.stage.sim.State(effect.doll[DollPart::Pelvis]).value();
        ImGui::Text("Pelvis separation   %.3f m", (left.position - right.position).Length());
        ImGui::Text("Server   %s", left.asleep ? "sleeping" : "awake");
        ImGui::Text("Local    %s", right.asleep ? "sleeping" : "awake");
        ImGui::TextWrapped("Both runs start at the same coordinates in separate worlds. Only the display is offset.");
    }
};

class RagdollLabScenario final : public PL::ActorLab<RagdollRun>
{
public:
    static constexpr ScenarioDescriptor kDescriptor{
        "ragdoll_lab", "Ragdoll Lab", "Physics",
        "Compare a server ragdoll with an isolated local effect under separate impulses."};
    const ScenarioDescriptor& GetDescriptor() const noexcept override { return kDescriptor; }
};
} // namespace
SAGA_SANDBOX_REGISTER_SCENARIO(RagdollLabScenario);
} // namespace SagaSandbox
