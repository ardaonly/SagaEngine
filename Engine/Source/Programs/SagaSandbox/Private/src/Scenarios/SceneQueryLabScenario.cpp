// SPDX-License-Identifier: MPL-2.0
#include "SagaSandbox/Core/ScenarioRegistry.h"
#include "PhysicsLabView.h"
#include <SagaEngine/Physics/RigidBodyWorld.h>

#include <imgui.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace SagaSandbox
{
namespace
{
using namespace SagaEngine::Physics;
using SagaEngine::Math::Vec3;
using SagaEngine::Math::Quat;

struct Target
{
    const char* name;
    CollisionShape shape;
    Vec3 centre;
    float angle;
    unsigned layer;
    BodyId id = BodyId::kInvalid;
};

Quat Turn(float radians) { return Quat::FromAxisAngle({0, 0, 1}, radians); }

namespace PL = PhysicsLab;
namespace DD = SagaEngine::DebugDraw;
namespace Scene = SagaEngine::Render::Scene;

class SceneQueryLabScenario final : public IScenario
{
public:
    static constexpr ScenarioDescriptor kDescriptor{
        "scene_query_lab", "Scene Query Lab", "Physics",
        "Drag the query endpoints to compare rays, swept shapes and overlap depths."};
    const ScenarioDescriptor& GetDescriptor() const noexcept override { return kDescriptor; }
    void OnAttach(const ScenarioContext& ctx) override { m_view.metrics = ctx.metrics; }
    bool OnInit() override
    {
        Reset();
        try
        {
            m_world = std::make_unique<RigidBodyWorld>(RigidBodyWorldConfig{.capacity = 8});
            for (auto& item : m_targets)
            {
                RigidBodyDesc d;
                d.type = BodyType::Static;
                d.position = item.centre;
                d.rotation = Turn(item.angle);
                d.shape = item.shape;
                d.isTrigger = item.layer == 2;
                d.collisionLayer = item.layer;
                item.id = m_world->AddBody(d);
                if (item.id == BodyId::kInvalid) throw std::runtime_error("Cannot create query target");
            }
            m_world->OptimizeBroadPhase();
        }
        catch (const std::exception& e) { m_error = e.what(); m_world.reset(); }
        return true;
    }
    void OnShutdown() override { m_world.reset(); m_draw.Clear(); }
    void OnUpdate(float, uint64_t) override {}

    void OnPrepareRender(Scene::Camera& camera, Scene::RenderView& view, float aspect) override
    {
        if (!m_view.Prepare(camera, view, aspect) || !m_world) return;
        if (!m_draw.BeginFrame(0, m_view.canvas)) return;
        try
        {
            m_error.clear();
            QueryAndDraw();
            view.debugDraw = m_draw.Seal();
        }
        catch (const std::exception& e)
        {
            m_draw.Clear();
            m_error = e.what();
        }
    }

    void OnRenderDebugUI() override
    {
        if (m_world) HandleInput();
        if (m_view.BeginPanel("Scene Query Lab###SceneQuery3D"))
        {
            if (m_world)
            {
                Controls();
                m_view.CameraControls();
                ImGui::Separator();
                if (m_error.empty()) Readout();
            }
            if (!m_error.empty()) ImGui::TextWrapped("%s", m_error.c_str());
        }
        ImGui::End();
    }

private:
    void HandleInput()
    {
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) m_dragging = false;
        if (!m_dragging && ImGui::GetIO().WantCaptureMouse) return;
        Vec3 mouse;
        if (m_view.CursorOnPlane(mouse))
        {
            if (ImGui::IsMouseClicked(ImGuiMouseButton_Left))
            {
                m_dragging = true;
                m_dragStart = m_mode == 3 || (mouse - m_start).LengthSq() < (mouse - m_end).LengthSq();
            }
            if (m_dragging)
            {
                auto& handle = m_dragStart ? m_start : m_end;
                handle = {std::clamp(mouse.x, -7.f, 7.f), std::clamp(mouse.y, -3.5f, 3.5f), 0};
                return;
            }
        }
        m_view.Orbit();
    }

    void Reset()
    {
        m_start = {-6, 0, 0};
        m_end = {6, 0, 0};
        m_angle = 0;
        m_radius = .5f;
        m_kind = 2;
        m_mode = 1;
        m_solids = m_sensors = true;
        m_ignore = 0;
        m_normals = true;
        m_wire = m_dragging = false;
        m_view.Front();
    }

    CollisionShape Probe() const
    {
        if (m_kind == 0) return CollisionShape::Sphere(m_radius);
        if (m_kind == 1) return CollisionShape::Box(m_radius, .75f, .5f);
        return CollisionShape::Capsule(m_radius, .65f);
    }

    void Controls()
    {
        if (ImGui::Button("Reset")) Reset();
        ImGui::SameLine();
        ImGui::Checkbox("Wire", &m_wire);
        ImGui::SameLine();
        ImGui::Checkbox("Normals", &m_normals);
        ImGui::PushItemWidth(142);
        ImGui::Combo("Query", &m_mode, "Raycast\0ShapeCast\0CastMotion\0Overlap\0");
        ImGui::BeginDisabled(m_mode == 0);
        ImGui::Combo("Probe", &m_kind, "Sphere\0Box\0Capsule\0");
        ImGui::SliderFloat(m_kind == 1 ? "Half X" : "Radius", &m_radius, .15f, 1.2f, "%.2f m");
        ImGui::SliderAngle("Angle", &m_angle, -90, 90);
        ImGui::EndDisabled();
        ImGui::Combo("Ignore", &m_ignore, "None\0Gate\0Pillar\0Ball\0Ramp\0Floor\0");
        ImGui::PopItemWidth();
        ImGui::Checkbox("Solid", &m_solids);
        ImGui::SameLine();
        ImGui::Checkbox("Sensors", &m_sensors);
        if (ImGui::Button("Slide on floor"))
        {
            Reset();
            m_mode = 2;
            m_sensors = false;
            m_start.y = m_end.y = -3.f + m_radius + .65f;
        }
        ImGui::SameLine();
        if (ImGui::Button("Start inside"))
        {
            Reset();
            m_start = {1.6f, 0, 0};
            m_mode = 3;
        }
        ImGui::TextDisabled(m_mode == 3 ? "Drag the blue probe." : "Drag blue start or white end.");
    }

    const char* Name(BodyId id) const
    {
        for (const auto& t : m_targets) if (t.id == id) return t.name;
        return "None";
    }

    void QueryAndDraw()
    {
        QueryFilter filter;
        filter.mask = (m_solids ? 1u : 0u) | (m_sensors ? 2u : 0u);
        filter.includeTriggers = m_sensors;
        if (m_ignore) filter.ignoreBody = m_targets[m_ignore - 1].id;
        const Vec3 delta = m_end - m_start;
        const auto probe = Probe();
        const auto q = Turn(m_angle);
        m_hit = {};
        m_resultMode = m_mode;
        m_distance = delta.Length();
        m_path.clear();
        m_depths.clear();
        m_overlaps.clear();
        m_shortRay = m_mode == 0 && delta.LengthSq() < 1.e-10f;
        if (m_mode == 0 && !m_shortRay)
        {
            const auto ray = m_world->Raycast(m_start, delta, m_distance, filter);
            if (ray.Hit()) m_hit = {ray.body, ray.distance / m_distance, ray.normal, ray.point, false};
        }
        if (m_mode == 1)
        {
            m_world->ShapeCastAll(probe, m_start, q, delta, m_path, filter);
            if (!m_path.empty()) m_hit = m_path.front();
        }
        if (m_mode == 2) m_hit = m_world->CastMotion(probe, m_start, q, delta, filter);
        if (m_mode == 3)
        {
            m_world->Overlap(probe, m_start, q, m_overlaps, filter);
            m_world->Penetrations(probe, m_start, q, m_depths, filter);
        }

        for (const auto& t : m_targets)
        {
            const auto state = m_world->GetBody(t.id);
            if (!state) continue;
            const bool selected = m_hit.body == t.id ||
                std::find(m_overlaps.begin(), m_overlaps.end(), t.id) != m_overlaps.end();
            const bool active = (state->filter.layer & filter.mask) && t.id != filter.ignoreBody;
            const auto color = !active ? PL::Muted : selected ? PL::Gold :
                               state->isTrigger ? PL::Sensor : PL::Solid;
            DrawCollider(m_draw, t.shape, state->position, state->rotation,
                         {.color = color, .filled = active && !state->isTrigger && !m_wire});
        }
        if (m_mode != 3)
        {
            const Vec3 stop = m_start + delta * m_hit.fraction;
            if (m_hit.fraction < 1) m_draw.Line(stop, m_end, PL::Overlay(PL::Muted, 1.5f));
            if (stop != m_start) m_draw.Line(m_start, stop, PL::Overlay(PL::Blue, 2.5f));
            if (m_mode && stop != m_start)
                DrawCollider(m_draw, probe, stop, q, PL::Overlay({}, 1.25f));
            for (const auto& h : m_path)
                Marker(m_start + delta * h.fraction, 4, PL::Gold);
            if (m_hit.Hit())
            {
                DrawContactPoint(m_draw, m_hit.point, m_hit.normal, m_normals ? 1.f : 0.f, PL::Overlay(PL::Red));
                char caption[64];
                std::snprintf(caption, sizeof(caption), "%s  %.2f m", Name(m_hit.body), m_distance * m_hit.fraction);
                m_draw.Text3D(m_hit.point, caption, PL::Overlay({}), 16, {12, -26});
            }
            Marker(m_end, 6, {});
        }
        if (m_mode) DrawCollider(m_draw, probe, m_start, q, PL::Overlay(PL::Blue, 1.5f));
        if (m_normals)
            for (const auto& d : m_depths)
                m_draw.Arrow(m_start, m_start + d.normal * d.depth, PL::Overlay(PL::Gold));
        Marker(m_start, 8, PL::Blue);
    }

    void Marker(Vec3 p, float radius, DD::Color color)
    {
        if (m_view.canvas.x <= 0) return;
        const auto pos = m_view.Project(p);
        m_draw.Circle2D(pos, radius, PL::Overlay({.01f, .012f, .02f}, 4));
        m_draw.Circle2D(pos, radius, PL::Overlay(color));
    }

    void Readout() const
    {
        if (m_resultMode == 3)
        {
            ImGui::Text("Overlaps %u   Depths %u", unsigned(m_overlaps.size()), unsigned(m_depths.size()));
            for (const auto& d : m_depths)
            {
                ImGui::Text("%s   %.4f m", Name(d.body), d.depth);
                ImGui::Text("N  %+.2f  %+.2f  %+.2f", d.normal.x, d.normal.y, d.normal.z);
            }
        }
        else if (m_shortRay) ImGui::TextWrapped("Move the end away from the origin.");
        else if (!m_hit.Hit()) ImGui::TextUnformatted("No hit");
        else
        {
            const auto& h = m_hit;
            ImGui::Text("Hit %s   %.3f m", Name(h.body), m_distance * h.fraction);
            ImGui::Text("Fraction %.4f%s", h.fraction, h.startsInside ? "  Initial contact" : "");
            ImGui::Text("P  %+.2f  %+.2f  %+.2f", h.point.x, h.point.y, h.point.z);
            ImGui::Text("N  %+.2f  %+.2f  %+.2f", h.normal.x, h.normal.y, h.normal.z);
            if (!m_path.empty()) ImGui::TextDisabled("Full sweep");
            for (const auto& entry : m_path)
                ImGui::Text("%s  %.2f m", Name(entry.body), m_distance * entry.fraction);
        }
    }

    PL::Viewport m_view;
    DD::Recorder m_draw{96};
    ShapeCastHit m_hit{};
    float m_distance{};
    int m_resultMode{};
    bool m_shortRay{}, m_normals{}, m_wire{}, m_dragging{};
    std::array<Target, 5> m_targets{{
        {"Gate", CollisionShape::Box(.04f, 2.6f, 1), {-2.8f, 0, 0}, 0, 2},
        {"Pillar", CollisionShape::Capsule(.55f, 1.6f), {1.6f, 0, 0}, 0, 1},
        {"Ball", CollisionShape::Sphere(.9f), {4.8f, 1.8f, 0}, 0, 1},
        {"Ramp", CollisionShape::Box(1.25f, .35f, 1), {4.8f, -1.6f, 0}, .45f, 1},
        {"Floor", CollisionShape::Box(7, .2f, 1), {0, -3.2f, 0}, 0, 1},
    }};
    std::unique_ptr<RigidBodyWorld> m_world;
    std::string m_error;
    std::vector<ShapeCastHit> m_path;
    std::vector<Penetration> m_depths;
    std::vector<BodyId> m_overlaps;
    Vec3 m_start, m_end;
    float m_angle{}, m_radius{};
    int m_kind{}, m_mode{}, m_ignore{};
    bool m_solids{}, m_sensors{}, m_dragStart{};
};
} // namespace
SAGA_SANDBOX_REGISTER_SCENARIO(SceneQueryLabScenario);
} // namespace SagaSandbox
