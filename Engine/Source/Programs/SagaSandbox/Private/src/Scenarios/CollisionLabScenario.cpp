// SPDX-License-Identifier: MPL-2.0
#include "SagaSandbox/Core/ScenarioRegistry.h"
#include "PhysicsLabView.h"
#include <SagaEngine/Physics/RigidBodyWorld.h>
#include <array>

#include <imgui.h>
#include <algorithm>
#include <deque>
#include <memory>
#include <stdexcept>
#include <string>

namespace SagaSandbox
{
namespace
{
using namespace SagaEngine::Physics;
namespace PL = PhysicsLab;
namespace Scene = SagaEngine::Render::Scene;

class CollisionLabScenario final : public IScenario
{
public:
    static constexpr ScenarioDescriptor kDescriptor{
        "collision_lab", "Collision Lab", "Physics",
        "Change both collision masks and watch a gate switch between sensor and solid."};

    const ScenarioDescriptor& GetDescriptor() const noexcept override { return kDescriptor; }
    void OnAttach(const ScenarioContext& ctx) override { m_view.metrics = ctx.metrics; }
    bool OnInit() override { Reset(); return true; }
    void OnShutdown() override { m_world.reset(); m_history.clear(); m_draw.Clear(); }

    void OnUpdate(float dt, uint64_t) override
    {
        if (!m_world || m_paused) return;
        Tick(dt);
    }

    void OnPrepareRender(Scene::Camera& camera, Scene::RenderView& view, float aspect) override
    {
        if (!m_view.Prepare(camera, view, aspect) || !m_world) return;
        const auto ball = m_world->GetBody(m_ball);
        const auto gate = m_world->GetBody(m_gate);
        if (!ball || !gate || !m_draw.BeginFrame(0, m_view.canvas)) return;
        for (auto id : m_walls)
        {
            if (const auto wall = m_world->GetBody(id))
                DrawCollider(m_draw, m_wallShape, wall->position, wall->rotation,
                             {.color = PL::Solid, .filled = true});
        }
        const bool active = ball->filter.Allows(gate->filter);
        const auto color = !active ? PL::Muted : !gate->isTrigger ? PL::Red :
                           m_inside ? PL::Gold : PL::Sensor;
        DrawCollider(m_draw, m_gateShape, gate->position, gate->rotation,
                     {.color = color, .width = 2, .filled = active && !gate->isTrigger});
        DrawCollider(m_draw, m_ballShape, ball->position, ball->rotation,
                     {.color = PL::Gold, .filled = true});
        if (m_velocity && ball->velocity.LengthSq() > 0)
            m_draw.Arrow(ball->position, ball->position + ball->velocity * .15f, PL::Overlay(PL::Blue));

        // Retain the latest sample per pair for 12 physics ticks, including
        // the last known point on exit. Pausing freezes the markers too.
        if (m_contacts)
        {
            for (const auto& event : m_recent)
            {
                if (!event.pointCount || m_step - event.step > 12) continue;
                const auto tint = event.phase == ContactPhase::Exit ? PL::Muted :
                                  event.speculative ? PL::Gold : event.IsTrigger() ? PL::Sensor : PL::Red;
                DrawContacts(m_draw, event, .9f, PL::Overlay(tint));
            }
        }
        view.debugDraw = m_draw.Seal();
    }

    void OnRenderDebugUI() override
    {
        m_view.Orbit();
        if (m_view.BeginPanel("Collision Lab###Collision3D"))
        {
            if (ImGui::Button("Reset")) Reset();
            if (m_world)
            {
                ImGui::SameLine();
                if (ImGui::Button(m_paused ? "Resume" : "Pause")) m_paused = !m_paused;
                ImGui::SameLine();
                ImGui::BeginDisabled(!m_paused);
                const bool singleStep = ImGui::Button("Step");
                ImGui::EndDisabled();
                ImGui::SameLine();
                if (ImGui::Button("Reverse")) Launch(-m_direction);
                ImGui::SetNextItemWidth(155);
                if (ImGui::SliderFloat("Speed", &m_speed, 1.f, 16.f, "%.1f m/s")) Launch(m_direction);

                if (ImGui::Checkbox("Ball accepts gate", &m_ballAccepts))
                    m_world->SetCollisionFilter(m_ball, {Ball, Wall | (m_ballAccepts ? Gate : 0u)});
                if (ImGui::Checkbox("Gate accepts ball", &m_gateAccepts))
                    m_world->SetCollisionFilter(m_gate, {Gate, m_gateAccepts ? Ball : 0u});
                if (ImGui::Checkbox("Solid gate", &m_solid)) m_world->SetTrigger(m_gate, !m_solid);
                if (singleStep) Tick(0);
            }
            if (m_world)
            {
                ImGui::Checkbox("Contacts", &m_contacts);
                ImGui::SameLine();
                ImGui::Checkbox("Velocity", &m_velocity);
                m_view.CameraControls();
                ImGui::Separator();
                DrawHistory();
            }
            else ImGui::TextWrapped("%s", m_error.c_str());
        }
        ImGui::End();
    }

private:
    static constexpr unsigned Ball = 1, Gate = 2, Wall = 4;
    static constexpr float Radius = 0.4f, GateHalf = 1.25f, WallX = 6.f, WallHalf = 0.2f;

    void Reset()
    {
        m_view.Front();
        m_view.yaw = .32f;
        m_view.pitch = .28f;
        m_contacts = m_velocity = true;
        m_recent = {};
        m_history.clear();
        m_paused = m_solid = m_inside = m_showStay = false;
        m_ballAccepts = m_gateAccepts = true;
        m_enter = m_stay = m_exit = 0;
        m_step = 0;
        m_direction = 1;
        m_speed = 5.f;
        try
        {
            m_world = std::make_unique<RigidBodyWorld>(RigidBodyWorldConfig{.capacity = 4, .gravity = 0});
            RigidBodyDesc d;
            d.type = BodyType::Static;
            d.restitution = 1;
            d.linearDamping = d.friction = 0;
            d.collisionLayer = d.userData = Wall;
            d.collisionMask = Ball;
            d.shape = m_wallShape;
            for (std::size_t i = 0; i < m_walls.size(); ++i)
            {
                d.position.x = i == 0 ? -WallX : WallX;
                m_walls[i] = m_world->AddBody(d);
                if (m_walls[i] == BodyId::kInvalid) throw std::runtime_error("Wall creation failed");
            }
            d.collisionLayer = d.userData = Gate;
            d.position.x = 0;
            d.shape = m_gateShape;
            d.isTrigger = true;
            m_gate = m_world->AddBody(d);
            d.collisionLayer = d.userData = Ball;
            d.collisionMask = Gate | Wall;
            d.type = BodyType::Dynamic;
            d.shape = m_ballShape;
            d.isTrigger = false;
            d.position.x = -4.f;
            d.velocity.x = m_speed;
            d.fixedRotation = true;
            d.allowSleep = false;
            m_ball = m_world->AddBody(d);
            if (m_ball == BodyId::kInvalid || m_gate == BodyId::kInvalid)
                throw std::runtime_error("Gate or ball creation failed");
        }
        catch (const std::exception& e) { Fail(e.what()); }
    }

    void Fail(const char* message)
    {
        m_error = message;
        m_world.reset();
    }

    void Launch(float sign)
    {
        m_direction = sign;
        m_world->SetLinearVelocity(m_ball, {m_speed * sign, 0, 0});
    }

    void Tick(float dt)
    {
        try
        {
            if (m_paused) { m_world->Step(); ++m_step; }
            else m_step += m_world->Advance(dt);
            const auto vx = m_world->GetBody(m_ball).value().velocity.x;
            if (vx != 0) m_direction = vx > 0 ? 1.f : -1.f;
            for (const auto& e : m_world->GetContactEvents())
            {
                // Drawing stays independent of the optional Stay log.
                const auto other = e.a.id == m_ball ? e.b.id : e.a.id;
                m_recent[other == m_gate ? 0 : other == m_walls[0] ? 1 : 2] = e;
                if (other == m_gate) m_inside = e.phase != ContactPhase::Exit;
                if (e.phase == ContactPhase::Enter) ++m_enter;
                if (e.phase == ContactPhase::Exit) ++m_exit;
                if (e.phase == ContactPhase::Stay)
                {
                    ++m_stay;
                    if (!m_showStay) continue;
                }
                m_history.push_front(e);
                if (m_history.size() > 8) m_history.pop_back();
            }
        }
        catch (const std::exception& e) { Fail(e.what()); }
    }

    void DrawHistory()
    {
        const auto ball = m_world->GetBody(m_ball).value();
        const auto gate = m_world->GetBody(m_gate).value();
        const bool active = ball.filter.Allows(gate.filter);
        ImGui::Text("%s   v = %+.2f m/s", !active ? "Filtered" : gate.isTrigger ? "Sensor" : "Solid",
                    ball.velocity.x);
        ImGui::Text("Ball mask 0x%02X   Gate mask 0x%02X", ball.filter.mask, gate.filter.mask);
        ImGui::Text("Step %llu", static_cast<unsigned long long>(m_step));
        ImGui::Text("Enter %u   Stay %u   Exit %u", m_enter, m_stay, m_exit);
        ImGui::Separator();
        ImGui::Checkbox("Log Stay", &m_showStay);
        ImGui::SameLine();
        if (ImGui::Button("Clear log")) m_history.clear();
        for (const auto& e : m_history)
        {
            const char* phase = e.phase == ContactPhase::Enter ? "Enter" :
                                e.phase == ContactPhase::Exit ? "Exit" : "Stay";
            ImGui::Text("%llu  %s  %s  %s", static_cast<unsigned long long>(e.step), phase,
                        (e.a.id == m_gate || e.b.id == m_gate) ? "Gate" : "Wall",
                        e.IsTrigger() ? "Sensor" : e.speculative ? "Predicted" : "Solid");
            ImGui::TextDisabled("%.4f m   Est. %.3f N s", e.depth, e.estimatedNormalImpulse);
        }
    }

    PL::Viewport m_view;
    SagaEngine::DebugDraw::Recorder m_draw{64};
    const CollisionShape m_wallShape = CollisionShape::Box(WallHalf, 1, 1);
    const CollisionShape m_gateShape = CollisionShape::Box(GateHalf, 1, 1);
    const CollisionShape m_ballShape = CollisionShape::Sphere(Radius);
    std::array<BodyId, 2> m_walls{};
    std::array<CollisionEvent, 3> m_recent{};
    bool m_contacts{}, m_velocity{};
    std::unique_ptr<RigidBodyWorld> m_world;
    std::deque<CollisionEvent> m_history;
    std::string m_error;
    BodyId m_ball{}, m_gate{};
    std::uint64_t m_step{};
    unsigned m_enter{}, m_stay{}, m_exit{};
    float m_speed{}, m_direction{};
    bool m_paused{}, m_solid{}, m_inside{}, m_ballAccepts{}, m_gateAccepts{}, m_showStay{};
};
} // namespace
SAGA_SANDBOX_REGISTER_SCENARIO(CollisionLabScenario);
} // namespace SagaSandbox
