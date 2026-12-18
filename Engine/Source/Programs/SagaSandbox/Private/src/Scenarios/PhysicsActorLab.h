// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "PhysicsLabView.h"
#include "SagaEngine/ECS/Components/TransformComponent.h"
#include "SagaEngine/ServerAuthority/Simulation/PhysicsAuthority.h"
#include "SagaEngine/Simulation/SimulationTick.h"
#include <memory>
#include <stdexcept>
#include <string>

namespace SagaSandbox::PhysicsLab
{
namespace SA = SagaEngine::ServerAuthority::Simulation;
namespace P = SagaEngine::Physics;
using SagaEngine::Math::Quat;

inline DD::Style SolidStyle(DD::Color color)
{
    return {.color = color, .category = DD::Category::Physics, .filled = true};
}

struct ActorWorld
{
    SagaEngine::ECS::WorldState ecs;
    SA::PhysicsAuthority sim{ecs, {.capacity = 32, .tickRateHz = 64}};

    SagaEngine::ECS::EntityHandle Entity(Vec3 position)
    {
        const auto entity = ecs.CreateEntity();
        ecs.AddComponent<SagaEngine::ECS::TransformComponent>(entity).transform.position = position;
        return entity;
    }

    SA::PhysicsBinding Box(Vec3 p, Vec3 half)
    {
        P::RigidBodyDesc d;
        d.type = P::BodyType::Static;
        d.shape = P::CollisionShape::Box(half.x, half.y, half.z);
        d.restitution = 0;
        d.friction = 1;
        return sim.Attach(Entity(p), d).value();
    }

    void Draw(DD::Recorder& draw, SA::PhysicsBinding body, DD::Color color) const
    {
        const auto state = sim.State(body).value();
        P::DrawCollider(draw, sim.PrimitiveShape(body).value(), state.position, state.rotation, SolidStyle(color));
    }

    void Step()
    {
        if (sim.Step(sim.LastTick() + 1, 1. / 64) != SA::PhysicsTickResult::Advanced)
            throw std::logic_error("Unexpected physics tick");
    }
};

template<class Run>
class ActorLab : public IScenario
{
public:
    void OnAttach(const ScenarioContext& ctx) override { m_view.metrics = ctx.metrics; }
    bool OnInit() override { Reset(); return true; }
    void OnShutdown() override { m_run.reset(); m_draw.Clear(); }
    void OnUpdate(float seconds, uint64_t) override
    {
        if (!m_run || m_paused) return;
        try
        {
            const auto count = m_run->clock.Advance(seconds);
            for (unsigned i = 0; i < count; ++i) m_run->Tick();
        }
        catch (const std::exception& e) { Fail(e); }
    }
    void OnPrepareRender(Scene::Camera& camera, Scene::RenderView& view, float aspect) override
    {
        view.debugDraw.reset();
        if (!m_run) return;
        try
        {
            if (!m_view.Prepare(camera, view, aspect, m_run->Focus(), Run::size) ||
                !m_draw.BeginFrame(0, m_view.canvas)) return;
            m_run->Draw(m_draw);
            view.debugDraw = m_draw.Seal();
        }
        catch (const std::exception& e) { Fail(e); }
    }
    void OnRenderDebugUI() override
    {
        m_view.Orbit();
        if (m_view.BeginPanel(Run::title))
        {
            try
            {
                if (ImGui::Button("Reset")) Reset();
                ImGui::SameLine();
                ImGui::Checkbox("Pause", &m_paused);
                ImGui::SameLine();
                if (ImGui::Button("Step") && m_run) { m_paused = true; m_run->Tick(); }
                if (m_run) m_run->Controls();
            }
            catch (const std::exception& e) { Fail(e); }
            if (!m_error.empty()) ImGui::TextWrapped("%s", m_error.c_str());
            m_view.CameraControls();
        }
        ImGui::End();
    }

protected:
    void Reset()
    {
        m_run.reset();
        m_error.clear();
        m_paused = false;
        m_view.yaw = Run::yaw;
        m_view.pitch = Run::pitch;
        m_view.zoom = 1;
        try
        {
            SA::RegisterPhysicsReplication();
            m_run = std::make_unique<Run>();
        }
        catch (const std::exception& e) { Fail(e); }
    }
    void Fail(const std::exception& e) { m_error = e.what(); m_run.reset(); m_draw.Clear(); }
    Viewport m_view;
    DD::Recorder m_draw{2048};
    std::unique_ptr<Run> m_run;
    bool m_paused{};
    std::string m_error;
};
} // namespace SagaSandbox::PhysicsLab
