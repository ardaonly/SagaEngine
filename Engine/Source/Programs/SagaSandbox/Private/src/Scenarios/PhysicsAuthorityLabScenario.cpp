// SPDX-License-Identifier: MPL-2.0
#include "SagaSandbox/Core/ScenarioRegistry.h"
#include "SagaEngine/ECS/Components/TransformComponent.h"
#include "SagaEngine/ECS/StandardComponents.h"
#include "SagaEngine/ServerAuthority/Simulation/PhysicsAuthority.h"
#include "SagaEngine/Simulation/SimulationTick.h"

#include <imgui.h>
#include <algorithm>
#include <memory>
#include <stdexcept>
#include <string>

namespace SagaSandbox
{
namespace
{
using namespace SagaEngine::Physics;
using namespace SagaEngine::ServerAuthority::Simulation;
namespace ECS = SagaEngine::ECS;
using SagaEngine::Math::Vec3;

class PhysicsAuthorityLabScenario final : public IScenario
{
public:
    static constexpr ScenarioDescriptor kDescriptor{
        "physics_authority_lab", "Physics Authority Lab", "Physics",
        "Push a crate through a sensor with two local input identities and one authoritative world."};
    const ScenarioDescriptor& GetDescriptor() const noexcept override { return kDescriptor; }
    bool OnInit() override { Reset(); return true; }
    void OnShutdown() override { m_session.reset(); m_world.reset(); }

    void OnUpdate(float dt, uint64_t) override
    {
        if (m_session && !m_paused) Advance(dt);
    }

    void OnRenderDebugUI() override
    {
        ImGui::SetNextWindowSize({740, 445}, ImGuiCond_FirstUseEver);
        if (ImGui::Begin("Physics Authority Lab"))
        {
            if (ImGui::Button("Reset")) Reset();
            ImGui::SameLine();
            if (ImGui::Button(m_paused ? "Resume" : "Pause")) m_paused = !m_paused;
            ImGui::SameLine();
            ImGui::BeginDisabled(!m_paused || !m_session);
            if (ImGui::Button("Step") && m_session) Advance(m_clock.FixedDelta());
            ImGui::EndDisabled();
            ImGui::SameLine();
            if (ImGui::RadioButton("64 Hz", m_rate == 64)) { m_rate = 64; Reset(); }
            ImGui::SameLine();
            if (ImGui::RadioButton("60 Hz", m_rate == 60)) { m_rate = 60; Reset(); }
            if (m_session) Draw();
            else ImGui::TextWrapped("%s", m_error.c_str());
        }
        ImGui::End();
    }

private:
    PhysicsBinding Spawn(float x, RigidBodyDesc body, ClientId client = 0)
    {
        const auto entity = m_world->CreateEntity();
        m_world->AddComponent<ECS::TransformComponent>(entity).transform.position.x = x;
        return m_session->Attach(entity, body, client).value();
    }

    void Reset()
    {
        OnShutdown();
        try
        {
            ECS::EnsureStandardComponentsRegistered();
            auto& registry = ECS::ComponentRegistry::Instance();
            if (!registry.IsRegistered<PhysicsMotion>())
                registry.Register<PhysicsMotion>(4101, "PhysicsMotion");
            m_clock = SagaEngine::Simulation::SimulationTick(m_rate);
            m_world = std::make_unique<ECS::WorldState>();
            m_session = std::make_unique<PhysicsAuthority>(*m_world,
                RigidBodyWorldConfig{.capacity = 12, .gravity = 0, .tickRateHz = m_clock.TickRate()});
            m_paused = m_foreign = m_open = false;
            m_queued = m_rejected = m_triggers = 0;
            m_drive = 0.65f;
            m_lift = 0;

            RigidBodyDesc d;
            d.restitution = d.friction = d.linearDamping = 0;
            d.fixedRotation = true;
            d.shape = CollisionShape::Sphere(0.4f);
            m_actor = Spawn(-4.5f, d, 1);
            m_guest = Spawn(-5.5f, d, 2);
            d.shape = CollisionShape::Box(0.45f, 0.45f, 0.45f);
            m_crate = Spawn(-2.5f, d);
            d.type = BodyType::Static;
            d.shape = CollisionShape::Box(0.15f, 1, 1);
            d.isTrigger = true;
            m_sensor = Spawn(0, d);
            d.isTrigger = false;
            m_left = Spawn(-6.4f, d);
            m_right = Spawn(6.4f, d);
            d.type = BodyType::Kinematic;
            m_door = Spawn(3.5f, d);
        }
        catch (const std::exception& e) { Fail(e.what()); }
    }

    void Fail(const char* reason)
    {
        m_error = reason;
        OnShutdown();
    }

    void Advance(double elapsed)
    {
        try
        {
            const auto count = m_clock.Advance(elapsed);
            for (auto n = count; n > 0; --n)
            {
                const auto tick = m_clock.CurrentTick() - n + 1;
                InputCommand input;
                input.sequence = input.clientTick = tick;
                input.moveX = m_drive;
                if (m_session->QueueMove(m_foreign ? 2 : 1, m_actor, input)) ++m_queued;
                else ++m_rejected;
                if (m_open && m_lift < 1.7f)
                {
                    m_lift = std::min(1.7f, m_lift + 6.f * float(m_clock.FixedDelta()));
                    if (!m_session->SetTarget(m_door, {3.5f, m_lift, 0}, SagaEngine::Math::Quat::Identity()))
                        throw std::runtime_error("Door target rejected");
                }
                if (m_session->Step(tick, m_clock.FixedDelta()) != PhysicsTickResult::Advanced)
                    throw std::runtime_error("Simulation tick rejected");
                for (const auto& e : m_session->Contacts())
                {
                    if (e.contact.phase != ContactPhase::Enter || !e.contact.IsTrigger()) continue;
                    if ((e.a == m_crate && e.b == m_sensor) || (e.b == m_crate && e.a == m_sensor))
                    {
                        m_open = true;
                        ++m_triggers;
                    }
                }
            }
        }
        catch (const std::exception& e) { Fail(e.what()); }
    }

    Vec3 Position(PhysicsBinding b) const
    {
        return m_world->GetComponent<ECS::TransformComponent>(b.entity)->transform.position;
    }

    void Draw()
    {
        ImGui::TextDisabled("Local simulation  /  two input identities  /  no network transport");
        ImGui::Checkbox("Send as client 2 (not the owner)", &m_foreign);
        ImGui::SetNextItemWidth(230);
        ImGui::SliderFloat("Client 1 movement", &m_drive, -1.f, 1.f);
        ImGui::SameLine();
        if (ImGui::Button("Stop")) m_drive = 0;
        ImGui::Text("Tick %llu     Queued %u     Rejected %u     Crate entries %u",
                    static_cast<unsigned long long>(m_session->LastTick()), m_queued, m_rejected, m_triggers);
        const auto p = ImGui::GetCursorScreenPos();
        const float width = std::max(150.f, ImGui::GetContentRegionAvail().x);
        const float scale = std::min(width / 14.f, 51.f);
        const float y = p.y + 149;
        auto* draw = ImGui::GetWindowDrawList();
        draw->AddRectFilled(p, {p.x + width, p.y + 216}, IM_COL32(17, 26, 39, 255), 6);
        const auto project = [&](PhysicsBinding b) {
            const auto v = Position(b);
            return ImVec2{p.x + width / 2 + scale * v.x, y - scale * v.y};
        };
        const auto box = [&](PhysicsBinding b, float hx, float hy, ImU32 color) {
            const auto c = project(b);
            draw->AddRectFilled({c.x - hx * scale, c.y - hy * scale},
                                {c.x + hx * scale, c.y + hy * scale}, color, 3);
        };
        box(m_left, .15f, 1, IM_COL32(123, 135, 148, 255));
        box(m_right, .15f, 1, IM_COL32(123, 135, 148, 255));
        box(m_sensor, .15f, 1, IM_COL32(67, 211, 164, 150));
        box(m_door, .15f, 1, m_open ? IM_COL32(67, 211, 164, 255) : IM_COL32(225, 90, 75, 255));
        box(m_crate, .45f, .45f, IM_COL32(255, 186, 73, 255));
        draw->AddCircleFilled(project(m_actor), .4f * scale, IM_COL32(68, 162, 250, 255), 32);
        draw->AddCircleFilled(project(m_guest), .4f * scale, IM_COL32(178, 146, 238, 255), 32);
        draw->AddText({p.x + 12, p.y + 10}, IM_COL32_WHITE, "Blue  /  owner     Purple  /  guest     Gold  /  crate");
        draw->AddText({project(m_sensor).x - 21, y - scale - 22}, IM_COL32_WHITE, "Sensor");
        ImGui::Dummy({width, 216});
        ImGui::Text("Owner X   ECS %.3f   Jolt %.3f   Authority %.3f   Door %s",
                    Position(m_actor).x, m_session->State(m_actor)->position.x,
                    m_session->ValidatedPosition(m_actor)->x, m_open ? "open" : "closed");
    }

    std::unique_ptr<ECS::WorldState> m_world;
    std::unique_ptr<PhysicsAuthority> m_session;
    SagaEngine::Simulation::SimulationTick m_clock;
    PhysicsBinding m_actor, m_guest, m_crate, m_sensor, m_left, m_right, m_door;
    std::string m_error;
    unsigned m_rate = 64, m_queued{}, m_rejected{}, m_triggers{};
    float m_drive{}, m_lift{};
    bool m_paused{}, m_foreign{}, m_open{};
};
} // namespace
SAGA_SANDBOX_REGISTER_SCENARIO(PhysicsAuthorityLabScenario);
} // namespace SagaSandbox
