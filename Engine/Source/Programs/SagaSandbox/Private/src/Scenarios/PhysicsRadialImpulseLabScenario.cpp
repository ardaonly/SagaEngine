// SPDX-License-Identifier: MPL-2.0
#include "SagaSandbox/Core/ScenarioRegistry.h"
#include "PhysicsLabView.h"
#include "SagaEngine/ECS/Components/TransformComponent.h"
#include "SagaEngine/ServerAuthority/Simulation/PhysicsAuthority.h"
#include "SagaEngine/Simulation/SimulationTick.h"

#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace SagaSandbox
{
namespace
{
using namespace SagaEngine::Physics;
using namespace SagaEngine::ServerAuthority::Simulation;
using SagaEngine::Math::Vec3;
namespace PL = PhysicsLab;
namespace Scene = SagaEngine::Render::Scene;

struct ImpulseRun
{
    struct Prop
    {
        PhysicsBinding binding;
        CollisionShape shape;
        PL::DD::Color color;
    };
    SagaEngine::ECS::WorldState world;
    PhysicsAuthority server{world, {.capacity = 48, .tickRateHz = 64}};
    SagaEngine::Simulation::SimulationTick clock{64};
    std::vector<Prop> props;
    std::vector<RadialImpact> contacts;
    unsigned pushed{}, blocked{};

    explicit ImpulseRun(bool wall)
    {
        Spawn({0, -.18f, 0}, CollisionShape::Box(7, .18f, 5), PL::Muted, 4);
        for (float side : {-1.f, 1.f})
        {
            Spawn({side * 6.9f, .28f, 0}, CollisionShape::Box(.1f, .28f, 5), PL::Solid, 4);
            Spawn({0, .28f, side * 4.9f}, CollisionShape::Box(6.8f, .28f, .1f), PL::Solid, 4);
        }
        if (wall) Spawn({1.5f, 1, 0}, CollisionShape::Box(.1f, 1, 1.1f), PL::Solid, 2);
        // The two banks have identical geometry. Only the right bank has cover.
        for (float side : {-1.f, 1.f})
        {
            for (int row = -2; row <= 2; ++row)
            {
                const float z = float(row) * 1.24f;
                for (int level = 0; level < 2; ++level)
                    Spawn({side * 3, .41f + float(level) * .82f, z},
                          CollisionShape::Box(.4f, .4f, .4f), level ? PL::Gold : PL::Blue);
                Spawn({side * 4.7f, .32f, z}, CollisionShape::Sphere(.31f), PL::Sensor);
            }
        }
        Advance(32);
    }

    void Spawn(Vec3 position, CollisionShape shape, PL::DD::Color color, unsigned layer = 1)
    {
        const auto entity = world.CreateEntity();
        world.AddComponent<SagaEngine::ECS::TransformComponent>(entity).transform.position = position;
        RigidBodyDesc d;
        d.type = layer == 1 ? BodyType::Dynamic : BodyType::Static;
        d.collisionLayer = layer;
        d.shape = shape;
        d.restitution = .05f;
        d.friction = .55f;
        props.push_back({server.Attach(entity, d).value(), shape, color});
    }

    void Advance(unsigned steps)
    {
        for (unsigned i = 0; i < steps; ++i)
            if (server.Step(server.LastTick() + 1, 1. / 64) != PhysicsTickResult::Advanced)
                throw std::logic_error("Impulse step rejected");
    }

    void Pulse(const RadialImpulse& settings)
    {
        auto result = server.ApplyRadialImpulse(settings);
        if (!result) throw std::logic_error("Invalid impulse settings");
        contacts = std::move(*result);
        pushed = blocked = 0;
        for (const auto& hit : contacts)
        {
            if (hit.obstruction) ++blocked;
            else ++pushed;
        }
    }
};

class PhysicsRadialImpulseLabScenario final : public IScenario
{
public:
    static constexpr ScenarioDescriptor kDescriptor{
        "physics_radial_impulse_lab", "Radial Impulse Lab", "Physics",
        "Compare two banks of crates with surface falloff and a removable shield."};
    const ScenarioDescriptor& GetDescriptor() const noexcept override { return kDescriptor; }
    void OnAttach(const ScenarioContext& ctx) override
    {
        m_view.metrics = ctx.metrics;
        m_view.yaw = .38f;
        m_view.pitch = .58f;
    }
    bool OnInit() override { Reset(); return true; }
    void OnShutdown() override { m_run.reset(); m_draw.Clear(); }
    void OnUpdate(float dt, uint64_t) override
    {
        if (m_run && !m_paused) Advance(m_run->clock.Advance(dt));
    }

    void OnPrepareRender(Scene::Camera& camera, Scene::RenderView& view, float aspect) override
    {
        if (!m_view.Prepare(camera, view, aspect, {0, .6f, 0}, {8.5f, 5.8f}) ||
            !m_run || !m_draw.BeginFrame(0, m_view.canvas)) return;
        for (const auto& prop : m_run->props)
        {
            const auto body = m_run->server.State(prop.binding);
            if (body && body->position.y > -8)
                DrawCollider(m_draw, prop.shape, body->position, body->rotation,
                             {.color = prop.color, .filled = true});
        }
        m_draw.Sphere(m_blast.origin, .11f, {.color = PL::Gold, .filled = true});
        if (m_range)
        {
            m_draw.Sphere(m_blast.origin, m_blast.radius, {.color = PL::Blue});
            m_draw.Sphere(m_blast.origin, m_blast.innerRadius, {.color = PL::Gold});
        }
        if (m_vectors)
        {
            for (const auto& hit : m_run->contacts)
            {
                if (hit.obstruction)
                {
                    m_draw.Line(m_blast.origin, *hit.obstruction, PL::Overlay(PL::Red, 1));
                    m_draw.Sphere(*hit.obstruction, .045f, PL::Overlay(PL::Red));
                }
                else
                    m_draw.Arrow(hit.point, hit.point + hit.impulse * .18f, PL::Overlay(PL::Sensor));
            }
        }
        view.debugDraw = m_draw.Seal();
    }

    void OnRenderDebugUI() override
    {
        m_view.Orbit();
        if (m_view.BeginPanel("Radial Impulse Lab"))
        {
            if (ImGui::Button("Reset")) Reset();
            ImGui::SameLine();
            if (ImGui::Button("Pulse") && m_run)
            {
                try { m_run->Pulse(m_blast); }
                catch (const std::exception& e) { Fail(e); }
            }
            ImGui::SameLine();
            ImGui::Checkbox("Pause", &m_paused);
            ImGui::SameLine();
            if (ImGui::Button("Step") && m_run) { m_paused = true; Advance(1); }
            if (ImGui::Checkbox("Shield on right", &m_wall)) Reset();
            ImGui::SliderFloat("Radius", &m_blast.radius, 2.f, 7.f, "%.1f m");
            ImGui::SliderFloat("Peak", &m_blast.peak, 1.f, 18.f, "%.1f N s");
            ImGui::Checkbox("Show radius", &m_range);
            ImGui::Checkbox("Last impulse vectors", &m_vectors);
            if (m_run)
            {
                ImGui::Text("Pushed %u   Blocked %u", m_run->pushed, m_run->blocked);
                ImGui::TextWrapped("Green arrows show the last push. Red lines stop at cover. "
                                   "Pause before a pulse to inspect the contact points.");
            }
            else ImGui::TextWrapped("%s", m_error.c_str());
            m_view.CameraControls();
        }
        ImGui::End();
    }

private:
    void Fail(const std::exception& e) { m_error = e.what(); m_run.reset(); }
    void Reset()
    {
        m_run.reset();
        m_error.clear();
        try
        {
            RegisterPhysicsReplication();
            m_run = std::make_unique<ImpulseRun>(m_wall);
        }
        catch (const std::exception& e) { Fail(e); }
    }
    void Advance(unsigned steps)
    {
        try { m_run->Advance(steps); }
        catch (const std::exception& e) { Fail(e); }
    }
    PL::Viewport m_view;
    PL::DD::Recorder m_draw{512};
    std::unique_ptr<ImpulseRun> m_run;
    RadialImpulse m_blast{.origin = {0, .22f, 0}, .radius = 5.5f, .peak = 9,
                          .innerRadius = 1, .targetMask = 1, .coverMask = 2};
    std::string m_error;
    bool m_wall{true}, m_paused{}, m_range{}, m_vectors{true};
};
} // namespace
SAGA_SANDBOX_REGISTER_SCENARIO(PhysicsRadialImpulseLabScenario);
} // namespace SagaSandbox
