// SPDX-License-Identifier: MPL-2.0
#include "SagaSandbox/Core/ScenarioRegistry.h"
#include "PhysicsLabView.h"
#include <SagaEngine/Physics/RigidBodyWorld.h>
#include <SagaEngine/Math/HeightField.h>

#include <imgui.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace SagaSandbox
{
namespace
{
using namespace SagaEngine::Physics;
using SagaEngine::Math::Vec3;
namespace PL = PhysicsLab;
namespace DD = SagaEngine::DebugDraw;
namespace Scene = SagaEngine::Render::Scene;

struct LabBody
{
    BodyId id;
    CollisionShape shape;
};

class RigidBodyLabScenario final : public IScenario
{
public:
    static constexpr ScenarioDescriptor kDescriptor{
        "rigid_body_lab", "Rigid Body Lab", "Physics",
        "Select a body to apply forces, change its shape or test a moving platform."};

    const ScenarioDescriptor& GetDescriptor() const noexcept override { return kDescriptor; }
    void OnAttach(const ScenarioContext& ctx) override { m_view.metrics = ctx.metrics; }
    bool OnInit() override { Reset(); return true; }
    void OnShutdown() override
    {
        m_world.reset();
        m_items.clear();
        m_ground.reset();
        m_contacts.clear();
        m_draw.Clear();
    }

    void OnUpdate(float dt, uint64_t) override
    {
        if (!m_world || m_paused) return;
        try
        {
            const int steps = m_world->Advance(dt, [this](float step) { Drive(step); });
            if (steps > 0) CaptureContacts();
        }
        catch (const std::exception& e) { Fail(e.what()); }
    }

    void OnPrepareRender(Scene::Camera& camera, Scene::RenderView& view, float aspect) override
    {
        if (!m_view.Prepare(camera, view, aspect, {0, 4.75f, 0}, {9, 6.6f}) || !m_world) return;
        if (!m_draw.BeginFrame(0, m_view.canvas)) return;
        DrawScene();
        view.debugDraw = m_draw.Seal();
    }

    void OnRenderDebugUI() override
    {
        if (m_world)
        {
            m_view.Orbit();
            if (!ImGui::GetIO().WantCaptureMouse && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
                PickBody();
        }
        if (m_view.BeginPanel("Rigid Body Lab###RigidBody3D"))
        {
            if (ImGui::Button("Reset")) Reset();
            ImGui::SameLine();
            if (ImGui::Checkbox("Terrain (resets scene)", &m_terrain)) Reset();
            if (m_world)
            {
                if (ImGui::Button(m_paused ? "Resume" : "Pause")) m_paused = !m_paused;
                ImGui::SameLine();
                ImGui::BeginDisabled(!m_paused);
                const bool step = ImGui::Button("Step");
                ImGui::EndDisabled();
                ImGui::SameLine();
                ImGui::Checkbox("Moving platform", &m_lift);
                if (step) SingleStep();
                if (m_world) Panel();
            }
            if (!m_world) ImGui::TextWrapped("%s", m_error.c_str());
        }
        ImGui::End();
    }

private:
    void SingleStep()
    {
        try
        {
            Drive(float(m_world->StepSeconds()));
            m_world->Step();
            CaptureContacts();
        }
        catch (const std::exception& e) { Fail(e.what()); }
    }

    void Select(BodyId id)
    {
        m_selected = id;
        m_force = m_torque = 0;
        m_contacts.clear();
    }

    void PickBody()
    {
        Vec3 origin, ray;
        if (!m_view.CursorRay(origin, ray)) return;
        const auto hit = m_world->Raycast(origin, ray, ray.Length());
        if (!hit.Hit()) return;
        const auto state = m_world->GetBody(hit.body);
        if (state && state->type == BodyType::Dynamic && hit.body != m_selected)
            Select(hit.body);
    }

    void CaptureContacts()
    {
        // Keep the latest simulated tick across render-only frames and pauses.
        m_contacts.clear();
        if (m_selected == BodyId::kInvalid) return;
        for (const auto& e : m_world->GetContactEvents())
            if (e.step == m_tick && e.phase != ContactPhase::Exit &&
                (e.a.id == m_selected || e.b.id == m_selected))
                m_contacts.push_back(e);
    }

    void Fail(const char* message)
    {
        m_error = message;
        OnShutdown();
    }

    BodyId Add(BodyType type, CollisionShape shape, Vec3 position)
    {
        RigidBodyDesc body;
        body.type = type;
        body.shape = shape;
        body.position = position;
        body.restitution = 0.12f;
        body.friction = 0.65f;
        const BodyId id = m_world->AddBody(body);
        if (id != BodyId::kInvalid)
        {
            m_items.push_back({id, shape});
            if (type == BodyType::Dynamic) Select(id);
        }
        return id;
    }

    void Reset()
    {
        OnShutdown();
        m_error.clear();
        m_paused = false;
        m_lift = true;
        m_time = m_phase = 0;
        m_tick = 0;
        Select(BodyId::kInvalid);
        m_view.Front();
        m_view.yaw = .28f;
        m_view.pitch = .24f;
        try
        {
            m_world = std::make_unique<RigidBodyWorld>(RigidBodyWorldConfig{128, 2});
            if (m_terrain)
            {
                std::vector<float> heights;
                for (int z = -1; z <= 1; ++z)
                for (int x = -8; x <= 8; ++x)
                    heights.push_back(.5f * std::max(0,3-std::abs(x-5)));
                m_ground = SagaEngine::Math::HeightField::FromHeights({-8,-1,17,3},std::move(heights));
                m_terrainId = m_ground ? m_world->AddTerrain(*m_ground) : BodyId::kInvalid;
                if (m_terrainId == BodyId::kInvalid)
                {
                    Fail("Could not create the terrain collider.");
                    return;
                }
            }
            else Add(BodyType::Static, CollisionShape::Box(8, 0.25f, 1), {0, -0.25f, 0});
            for (float x : {-7.75f, 7.75f})
                Add(BodyType::Static, CollisionShape::Box(0.25f, 5, 1), {x, 5, 0});
            m_platform = Add(BodyType::Kinematic, CollisionShape::Box(1.8f, 0.16f, 1), {-4, 0.4f, 0});
            for (int i = 0; i < 4; ++i)
                Add(BodyType::Dynamic, Shape(0), {-4, 1.1f + float(i), 0});
            Add(BodyType::Dynamic, Shape(1), {4, 5, 0});
            Add(BodyType::Dynamic, Shape(2), {2, 3, 0});
            Add(BodyType::Dynamic, Shape(0), {0, 2, 0});
            m_world->OptimizeBroadPhase();
        }
        catch (const std::exception& e) { Fail(e.what()); }
    }

    static CollisionShape Shape(int kind)
    {
        if (kind == 1) return CollisionShape::Sphere(0.44f);
        if (kind == 2) return CollisionShape::Capsule(0.29f, 0.39f);
        return CollisionShape::Box(0.45f, 0.45f, 0.45f);
    }

    void Drive(float dt)
    {
        ++m_tick;
        m_time += dt;
        if (m_lift)
        {
            m_phase += dt * 1.4f;
            m_world->SetKinematicTarget(m_platform, {-4, 1.9f - 1.5f * std::cos(m_phase), 0}, {});
        }
        if (m_force != 0) m_world->ApplyForce(m_selected, {0, m_force, 0});
        if (m_torque != 0) m_world->ApplyTorque(m_selected, {0, 0, m_torque});
    }

    void Panel()
    {
        ImGui::Text("60 Hz   /   %u bodies   /   %.2f s", m_world->BodyCount(), m_time);
        ImGui::Checkbox("Grid 1 m", &m_grid);
        ImGui::SameLine();
        ImGui::Checkbox("Wire", &m_wire);
        ImGui::SameLine();
        ImGui::Checkbox("Contacts", &m_showContacts);
        ImGui::Checkbox("Velocity", &m_velocity);
        ImGui::SameLine();
        ImGui::Checkbox("Local axes", &m_axes);
        m_view.CameraControls();
        ImGui::Separator();
        ImGui::TextDisabled("Click a dynamic body to select it.");
        ImGui::SetNextItemWidth(136);
        ImGui::Combo("Shape", &m_kind, "Box\0Sphere\0Capsule\0");
        ImGui::BeginDisabled(m_world->BodyCount() >= 128);
        if (ImGui::Button("Drop body"))
        {
            const auto x = float(int(m_world->BodyCount() % 7) - 2);
            Add(BodyType::Dynamic, Shape(m_kind), {x, 9, 0});
        }
        ImGui::EndDisabled();
        const auto state = m_world->GetBody(m_selected);
        if (!state) return;
        ImGui::SameLine();
        if (ImGui::Button("Replace shape") && m_world->SetShape(m_selected, Shape(m_kind)))
        {
            for (auto& item : m_items)
                if (item.id == m_selected) item.shape = Shape(m_kind);
            m_contacts.clear();
        }
        if (ImGui::Button("Remove") && m_world->RemoveBody(m_selected))
        {
            std::erase_if(m_items, [this](const LabBody& b) { return b.id == m_selected; });
            Select(BodyId::kInvalid);
            return;
        }
        ImGui::SameLine();
        if (ImGui::Button("Reposition"))
        {
            m_contacts.clear();
            m_world->SetTransform(m_selected, {0, 7, 0}, {});
            m_world->SetLinearVelocity(m_selected, {});
            m_world->SetAngularVelocity(m_selected, {});
        }
        ImGui::Separator();
        ImGui::Text("Body %u   /   %s", unsigned(m_selected), state->asleep ? "Sleeping" : "Awake");
        ImGui::Text("Y %.2f m   /   %.2f m/s", state->position.y, state->velocity.Length());
        ImGui::Text("Spin Z %.2f rad/s   /   Pairs %u", state->angularVelocity.z, unsigned(m_contacts.size()));
        if (m_velocity) ImGui::TextDisabled("Blue arrow = velocity x 0.15 s");
        if (ImGui::Button("Lift impulse")) m_world->ApplyImpulse(m_selected, {0, 5, 0});
        ImGui::SameLine();
        if (ImGui::Button("Off-centre impulse"))
            m_world->ApplyImpulseAtPoint(m_selected, {0, 4, 0}, state->position + Vec3{0.36f, 0, 0});
        if (ImGui::Button(state->asleep ? "Wake" : "Sleep"))
        {
            m_force = m_torque = 0;
            if (state->asleep) m_world->WakeBody(m_selected);
            else m_world->SleepBody(m_selected);
        }
        ImGui::SameLine();
        if (ImGui::Button("Clear forces")) m_force = m_torque = 0;
        ImGui::SetNextItemWidth(125);
        ImGui::SliderFloat("Vertical force", &m_force, -10, 18, "%.2f N");
        ImGui::SetNextItemWidth(125);
        ImGui::SliderFloat("Torque", &m_torque, -3, 3, "%.2f Nm");
    }

    void DrawScene()
    {
        if (m_grid)
        {
            const DD::Style grid{.color = {.19f, .24f, .34f, .42f}, .width = 1,
                                 .category = DD::Category::Physics};
            for (float x = -8; x <= 8; ++x) m_draw.Line({x, 0, -1}, {x, 10, -1}, grid);
            for (float y = 0; y <= 10; ++y) m_draw.Line({-8, y, -1}, {8, y, -1}, grid);
        }
        if (m_ground)
        {
            if (const auto ground = m_world->GetBody(m_terrainId))
            {
                DrawTerrain(m_draw, *m_ground, ground->position, ground->rotation,
                            {.color = {.08f, .42f, .31f}, .filled = !m_wire});
                // The mesh is edge-on in front view. Trace its near rim as well.
                const auto z = m_ground->Depth() - 1;
                const auto rim = [&](std::size_t x) {
                    return ground->position + ground->rotation.Rotate(m_ground->Vertex(x, z));
                };
                for (std::size_t x = 1; x < m_ground->Width(); ++x)
                    m_draw.Line(rim(x-1), rim(x), {.color = PL::Sensor, .width = 2,
                                                 .category = DD::Category::Physics});
            }
        }
        for (const auto& item : m_items)
        {
            const auto state = m_world->GetBody(item.id);
            if (!state) continue;
            const auto p = state->position;
            const bool selected = item.id == m_selected;
            const auto color = selected ? PL::Gold : state->type == BodyType::Static ? PL::Solid :
                               state->type == BodyType::Kinematic ? PL::Sensor :
                               state->asleep ? PL::Muted : PL::Blue;
            DrawCollider(m_draw, item.shape, p, state->rotation, {.color = color, .filled = !m_wire});
            if (state->type != BodyType::Dynamic) continue;
            if (!selected || !m_axes)
                m_draw.Line(p, p + state->rotation.Rotate(Vec3::Right()) * item.shape.params.x,
                            PL::Overlay({.78f, .85f, .96f}, 1.4f));
            if (!selected) continue;
            char caption[64];
            std::snprintf(caption, sizeof(caption), "#%u  %.2f m/s", unsigned(item.id), state->velocity.Length());
            m_draw.Text3D(p, caption, PL::Overlay({}), 16, {14, -28});
            if (m_axes) m_draw.Axes(p, state->rotation, .85f, PL::Overlay({}));
            if (m_velocity && state->velocity.LengthSq() > 1.e-6f)
                m_draw.Arrow(p, p + state->velocity * .15f, PL::Overlay(PL::Blue, 2.5f));
        }
        if (m_showContacts)
            for (const auto& e : m_contacts)
                DrawContacts(m_draw, e, .65f, PL::Overlay(e.speculative ? PL::Gold : PL::Red));
    }

    PL::Viewport m_view;
    DD::Recorder m_draw{2048};
    std::vector<CollisionEvent> m_contacts;
    std::uint64_t m_tick{};
    BodyId m_terrainId = BodyId::kInvalid;
    bool m_grid = true, m_wire{}, m_showContacts = true, m_velocity = true, m_axes{};
    std::unique_ptr<RigidBodyWorld> m_world;
    std::vector<LabBody> m_items;
    std::optional<SagaEngine::Math::HeightField> m_ground;
    bool m_terrain = false;
    std::string m_error;
    BodyId m_platform{}, m_selected{};
    float m_time{}, m_phase{}, m_force{}, m_torque{};
    int m_kind{};
    bool m_lift = true, m_paused = false;
};
} // namespace
SAGA_SANDBOX_REGISTER_SCENARIO(RigidBodyLabScenario);
} // namespace SagaSandbox
