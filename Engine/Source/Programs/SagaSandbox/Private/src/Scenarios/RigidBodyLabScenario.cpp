// SPDX-License-Identifier: MPL-2.0
#include "SagaSandbox/Core/ScenarioRegistry.h"
#include <SagaEngine/Physics/RigidBodyWorld.h>
#include <SagaEngine/Math/HeightField.h>

#include <imgui.h>
#include <algorithm>
#include <cmath>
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
    bool OnInit() override { Reset(); return true; }
    void OnShutdown() override { m_world.reset(); m_items.clear(); m_ground.reset(); }

    void OnUpdate(float dt, uint64_t) override
    {
        if (!m_world || m_paused) return;
        try
        {
            m_world->Advance(dt, [this](float step) { Drive(step); });
        }
        catch (const std::exception& e) { Fail(e.what()); }
    }

    void OnRenderDebugUI() override
    {
        ImGui::SetNextWindowSize({760, 660}, ImGuiCond_FirstUseEver);
        if (ImGui::Begin("Rigid Body Lab"))
        {
            if (ImGui::Button("Reset")) Reset();
            ImGui::SameLine();
            if (ImGui::Checkbox("Terrain (resets scene)", &m_terrain)) Reset();
            if (!m_world)
                ImGui::TextWrapped("%s", m_error.c_str());
            else
            {
                ImGui::SameLine();
                if (ImGui::Button(m_paused ? "Resume" : "Pause")) m_paused = !m_paused;
                ImGui::SameLine();
                ImGui::BeginDisabled(!m_paused);
                const bool step = ImGui::Button("Step");
                ImGui::EndDisabled();
                ImGui::SameLine();
                ImGui::Checkbox("Moving platform", &m_lift);
                ImGui::SameLine();
                ImGui::Text("60 Hz   /   %u bodies   /   %.2f s", m_world->BodyCount(), m_time);
                if (step)
                {
                    try
                    {
                        Drive(float(RigidBodyWorld::FixedSeconds));
                        m_world->Step();
                    }
                    catch (const std::exception& e) { Fail(e.what()); }
                }
                if (m_world) Panel();
            }
        }
        ImGui::End();
    }

private:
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
            if (type == BodyType::Dynamic)
            {
                m_selected = id;
                m_force = m_torque = 0;
            }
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
        m_force = m_torque = 0;
        m_selected = BodyId::kInvalid;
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
                if (!m_ground || m_world->AddTerrain(*m_ground) == BodyId::kInvalid)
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
        ImGui::TextDisabled("Front view   /   Select a dynamic body by clicking it   /   Grid 1 m");
        DrawScene();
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
            for (auto& item : m_items)
                if (item.id == m_selected) item.shape = Shape(m_kind);
        ImGui::SameLine();
        if (ImGui::Button("Remove") && m_world->RemoveBody(m_selected))
        {
            std::erase_if(m_items, [this](const LabBody& b) { return b.id == m_selected; });
            m_selected = BodyId::kInvalid;
            m_force = m_torque = 0;
            return;
        }
        ImGui::SameLine();
        if (ImGui::Button("Reposition"))
        {
            m_world->SetTransform(m_selected, {0, 7, 0}, {});
            m_world->SetLinearVelocity(m_selected, {});
            m_world->SetAngularVelocity(m_selected, {});
        }
        ImGui::Separator();
        ImGui::Text("Body %u   /   %s   /   Y %.2f m   /   %.2f m/s   /   spin %.2f rad/s",
            unsigned(m_selected), state->asleep ? "Sleeping" : "Awake", state->position.y,
            state->velocity.Length(), state->angularVelocity.z);
        if (ImGui::Button("Lift impulse")) m_world->ApplyImpulse(m_selected, {0, 5, 0});
        ImGui::SameLine();
        if (ImGui::Button("Off-centre impulse"))
            m_world->ApplyImpulseAtPoint(m_selected, {0, 4, 0}, state->position + Vec3{0.36f, 0, 0});
        ImGui::SameLine();
        if (ImGui::Button(state->asleep ? "Wake" : "Sleep"))
        {
            m_force = m_torque = 0;
            if (state->asleep) m_world->WakeBody(m_selected);
            else m_world->SleepBody(m_selected);
        }
        ImGui::SameLine();
        if (ImGui::Button("Clear forces")) m_force = m_torque = 0;
        ImGui::SliderFloat("Vertical force", &m_force, -10, 18, "%.2f N");
        ImGui::SliderFloat("Torque", &m_torque, -3, 3, "%.2f Nm");
    }

    void DrawScene()
    {
        const auto pos = ImGui::GetCursorScreenPos();
        const float w = std::max(200.f, ImGui::GetContentRegionAvail().x);
        const float h = std::clamp(ImGui::GetContentRegionAvail().y - 206.f, 190.f, 490.f);
        const float scale = std::min(w / 16.5f, h / 11.f);
        const auto project = [&](Vec3 p) {
            return ImVec2{pos.x + w * 0.5f + p.x * scale, pos.y + h - (p.y + 0.65f) * scale};
        };
        ImGui::InvisibleButton("##world", {w, h});
        auto* draw = ImGui::GetWindowDrawList();
        const ImVec2 end{pos.x + w, pos.y + h};
        draw->PushClipRect(pos, end, true);
        draw->AddRectFilled(pos, end, IM_COL32(14, 23, 35, 255));
        constexpr auto grid = IM_COL32(32, 49, 66, 255);
        for (float x = -8; x <= 8; ++x) draw->AddLine(project({x, 0, 0}), project({x, 10, 0}), grid);
        for (float y = 0; y <= 10; ++y) draw->AddLine(project({-8, y, 0}), project({8, y, 0}), grid);
        if (m_ground)
        {
            const auto anchor = *m_ground->Anchor().ToFloat();
            for (std::size_t x = 1; x < m_ground->Width(); ++x)
            {
                const auto a = project(anchor + m_ground->Vertex(x-1,1));
                const auto b = project(anchor + m_ground->Vertex(x,1));
                const float bottom = project({0,-.4f,0}).y;
                draw->AddQuadFilled(a,b,{b.x,bottom},{a.x,bottom},IM_COL32(38,88,77,255));
                draw->AddLine(a,b,IM_COL32(115,223,167,255),2);
            }
        }
        const auto mouse = ImGui::GetMousePos();
        float nearest = 0.8f * 0.8f * scale * scale;
        for (const auto& item : m_items)
        {
            const auto state = m_world->GetBody(item.id);
            if (!state) continue;
            const auto p = state->position;
            const auto centre = project(p);
            if (state->type == BodyType::Dynamic && ImGui::IsItemClicked())
            {
                const float dx = mouse.x - centre.x, dy = mouse.y - centre.y;
                if (dx * dx + dy * dy < nearest)
                {
                    nearest = dx * dx + dy * dy;
                    m_selected = item.id;
                    m_force = m_torque = 0;
                }
            }
            const auto colour = state->type == BodyType::Static ? IM_COL32(70, 87, 109, 255) :
                state->type == BodyType::Kinematic ? IM_COL32(67, 205, 159, 255) :
                state->asleep ? IM_COL32(122, 132, 167, 255) : IM_COL32(65, 163, 228, 255);
            const Vec3 sizes = item.shape.params;
            const Vec3 x = state->rotation.Rotate(Vec3::Right()) * sizes.x;
            const Vec3 y = state->rotation.Rotate(Vec3::Up()) * sizes.y;
            if (item.shape.type == ShapeType::Box)
                draw->AddQuadFilled(project(p - x + y), project(p + x + y),
                                    project(p + x - y), project(p - x - y), colour);
            else
            {
                const float radius = sizes.x * scale;
                if (item.shape.type == ShapeType::Capsule)
                {
                    draw->AddLine(project(p + y), project(p - y), colour, 2 * radius);
                    draw->AddCircleFilled(project(p + y), radius, colour);
                    draw->AddCircleFilled(project(p - y), radius, colour);
                }
                else draw->AddCircleFilled(centre, radius, colour);
            }
            if (state->type == BodyType::Dynamic)
                draw->AddLine(centre, project(p + x), IM_COL32(220, 237, 250, 255), 2);
            if (item.id == m_selected)
                draw->AddCircle(centre, 0.76f * scale, IM_COL32(255, 190, 76, 255), 36, 2);
        }
        draw->PopClipRect();
    }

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
