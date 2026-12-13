// SPDX-License-Identifier: MPL-2.0
#include "SagaSandbox/Core/ScenarioRegistry.h"
#include <SagaEngine/Physics/RigidBodyWorld.h>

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

class CollisionLabScenario final : public IScenario
{
public:
    static constexpr ScenarioDescriptor kDescriptor{
        "collision_lab", "Collision Lab", "Physics",
        "Change both collision masks and watch a gate switch between sensor and solid."};

    const ScenarioDescriptor& GetDescriptor() const noexcept override { return kDescriptor; }
    bool OnInit() override { Reset(); return true; }
    void OnShutdown() override { m_world.reset(); m_history.clear(); }

    void OnUpdate(float dt, uint64_t) override
    {
        if (!m_world || m_paused) return;
        Tick(dt);
    }

    void OnRenderDebugUI() override
    {
        ImGui::SetNextWindowSize({740, 555}, ImGuiCond_FirstUseEver);
        if (ImGui::Begin("Collision Lab"))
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
                ImGui::SameLine();
                ImGui::SetNextItemWidth(180);
                if (ImGui::SliderFloat("Speed", &m_speed, 1.f, 16.f, "%.1f m/s")) Launch(m_direction);

                if (ImGui::Checkbox("Ball accepts gate", &m_ballAccepts))
                    m_world->SetCollisionFilter(m_ball, {Ball, Wall | (m_ballAccepts ? Gate : 0u)});
                ImGui::SameLine();
                if (ImGui::Checkbox("Gate accepts ball", &m_gateAccepts))
                    m_world->SetCollisionFilter(m_gate, {Gate, m_gateAccepts ? Ball : 0u});
                ImGui::SameLine();
                if (ImGui::Checkbox("Solid gate", &m_solid)) m_world->SetTrigger(m_gate, !m_solid);
                if (singleStep) Tick(0);
            }
            if (m_world) { Draw(); DrawHistory(); }
            else ImGui::TextWrapped("%s", m_error.c_str());
        }
        ImGui::End();
    }

private:
    static constexpr unsigned Ball = 1, Gate = 2, Wall = 4;
    static constexpr float Radius = 0.4f, GateHalf = 1.25f, WallX = 6.f, WallHalf = 0.2f;

    void Reset()
    {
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
            d.shape = CollisionShape::Box(WallHalf, 1, 1);
            for (float x : {-WallX, WallX})
            {
                d.position.x = x;
                if (m_world->AddBody(d) == BodyId::kInvalid) throw std::runtime_error("Wall creation failed");
            }
            d.collisionLayer = d.userData = Gate;
            d.position.x = 0;
            d.shape = CollisionShape::Box(GateHalf, 1, 1);
            d.isTrigger = true;
            m_gate = m_world->AddBody(d);
            d.collisionLayer = d.userData = Ball;
            d.collisionMask = Gate | Wall;
            d.type = BodyType::Dynamic;
            d.shape = CollisionShape::Sphere(Radius);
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
                if (e.a.id == m_gate || e.b.id == m_gate) m_inside = e.phase != ContactPhase::Exit;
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

    void Draw() const
    {
        const auto ball = m_world->GetBody(m_ball).value();
        const auto gate = m_world->GetBody(m_gate).value();
        const bool active = ball.filter.Allows(gate.filter);
        ImGui::Text("Ball mask 0x%02X    Gate mask 0x%02X    %s    v = %+.2f m/s",
                    ball.filter.mask, gate.filter.mask, !active ? "Filtered" : m_solid ? "Solid" : "Sensor",
                    ball.velocity.x);
        const auto p = ImGui::GetCursorScreenPos();
        const float width = std::max(180.f, ImGui::GetContentRegionAvail().x);
        const float scale = std::min(width / 13.f, 66.f);
        const float y = p.y + 85;
        const auto x = [&](float value) { return p.x + 0.5f * width + value * scale; };
        auto* draw = ImGui::GetWindowDrawList();
        draw->AddRectFilled(p, {p.x + width, p.y + 170}, IM_COL32(18, 25, 37, 255), 6);
        const auto block = [&](float centre, float half, ImU32 color) {
            draw->AddRectFilled({x(centre - half), y - scale}, {x(centre + half), y + scale}, color, 3);
        };
        for (float wall : {-WallX, WallX}) block(wall, WallHalf, IM_COL32(149, 165, 190, 255));
        block(0, GateHalf, !active ? IM_COL32(56, 63, 76, 255) : m_solid ? IM_COL32(214, 105, 62, 255)
                                : IM_COL32(39, 200, 165, m_inside ? 165 : 65));
        const char* label = !active ? "OFF" : m_solid ? "SOLID" : "SENSOR";
        draw->AddText({x(0) - ImGui::CalcTextSize(label).x / 2, p.y + 3}, IM_COL32_WHITE, label);
        draw->AddCircleFilled({x(ball.position.x), y}, Radius * scale, IM_COL32(255, 199, 78, 255), 32);
        if (!m_history.empty())
        {
            const auto& e = m_history.front();
            if (e.pointCount && m_step - e.step <= 12)
            {
                const auto point = e.points[0];
                const ImVec2 start{x(point.x), y - point.y * scale};
                draw->AddCircleFilled(start, 4, IM_COL32_WHITE);
                draw->AddLine(start, {start.x + e.normal.x * 32, start.y - e.normal.y * 32}, IM_COL32_WHITE, 2);
            }
        }
        ImGui::Dummy({width, 170});
        ImGui::Text("Step %llu     Enter %u     Stay %u     Exit %u",
                    static_cast<unsigned long long>(m_step), m_enter, m_stay, m_exit);
        ImGui::Separator();
    }

    void DrawHistory()
    {
        ImGui::Checkbox("Log Stay", &m_showStay);
        ImGui::SameLine();
        if (ImGui::Button("Clear log")) m_history.clear();
        ImGui::TextDisabled("Step     Phase   Pair          Type       Depth        Est. impulse");
        for (const auto& e : m_history)
        {
            const char* phase = e.phase == ContactPhase::Enter ? "Enter" :
                                e.phase == ContactPhase::Exit ? "Exit" : "Stay";
            ImGui::Text("%-8llu %-7s Ball / %-6s %-10s %7.4f m    %7.3f N s",
                        static_cast<unsigned long long>(e.step), phase,
                        (e.a.id == m_gate || e.b.id == m_gate) ? "Gate" : "Wall",
                        e.IsTrigger() ? "Sensor" : e.speculative ? "Predicted" : "Solid", e.depth, e.estimatedNormalImpulse);
        }
    }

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
