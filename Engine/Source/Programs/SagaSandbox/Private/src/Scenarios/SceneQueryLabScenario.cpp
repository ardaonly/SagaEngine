// SPDX-License-Identifier: MPL-2.0
#include "SagaSandbox/Core/ScenarioRegistry.h"
#include <SagaEngine/Physics/RigidBodyWorld.h>

#include <imgui.h>
#include <algorithm>
#include <array>
#include <cmath>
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

struct Canvas
{
    ImDrawList* draw;
    ImVec2 origin;
    float scale;

    ImVec2 Project(Vec3 v) const { return {origin.x + v.x * scale, origin.y - v.y * scale}; }
    Vec3 World(ImVec2 v) const { return {(v.x - origin.x) / scale, (origin.y - v.y) / scale, 0}; }

    void Shape(CollisionShape shape, Vec3 centre, float angle, ImU32 color, bool filled) const
    {
        const auto q = Turn(angle);
        const auto at = [&](float x, float y) { return Project(centre + q.Rotate({x, y, 0})); };
        const auto r = shape.params.x, h = shape.params.y;
        if (shape.type == ShapeType::Box)
        {
            const auto a = at(-r, -h), b = at(r, -h), c = at(r, h), d = at(-r, h);
            if (filled) draw->AddQuadFilled(a, d, c, b, color);
            else draw->AddQuad(a, b, c, d, color, 2);
        }
        else if (shape.type == ShapeType::Sphere)
        {
            if (filled) draw->AddCircleFilled(Project(centre), r * scale, color, 32);
            else draw->AddCircle(Project(centre), r * scale, color, 32, 2);
        }
        else
        {
            constexpr float pi = 3.14159265f;
            std::array<ImVec2, 34> outline;
            for (int i = 0; i <= 16; ++i)
            {
                const float a = pi * i / 16;
                outline[i] = at(-r * std::cos(a), h + r * std::sin(a));
                outline[i + 17] = at(r * std::cos(a), -h - r * std::sin(a));
            }
            if (filled) draw->AddConvexPolyFilled(outline.data(), 34, color);
            else draw->AddPolyline(outline.data(), 34, color, ImDrawFlags_Closed, 2);
        }
    }
};

class SceneQueryLabScenario final : public IScenario
{
public:
    static constexpr ScenarioDescriptor kDescriptor{
        "scene_query_lab", "Scene Query Lab", "Physics",
        "Drag the query endpoints to compare rays, swept shapes and overlap depths."};
    const ScenarioDescriptor& GetDescriptor() const noexcept override { return kDescriptor; }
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
    void OnShutdown() override { m_world.reset(); }
    void OnUpdate(float, uint64_t) override {}

    void OnRenderDebugUI() override
    {
        ImGui::SetNextWindowSize({810, 610}, ImGuiCond_FirstUseEver);
        if (ImGui::Begin("Scene Query Lab"))
        {
            if (!m_world) ImGui::TextWrapped("%s", m_error.c_str());
            else
            {
                Controls();
                try { DrawQuery(); }
                catch (const std::exception& e) { ImGui::TextWrapped("%s", e.what()); }
            }
        }
        ImGui::End();
    }

private:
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
        ImGui::SetNextItemWidth(145);
        ImGui::Combo("Query", &m_mode, "Raycast\0ShapeCast\0CastMotion\0Overlap\0");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(110);
        ImGui::Combo("Probe", &m_kind, "Sphere\0Box\0Capsule\0");
        ImGui::SameLine();
        ImGui::Checkbox("Solid", &m_solids);
        ImGui::SameLine();
        ImGui::Checkbox("Sensors", &m_sensors);
        ImGui::SetNextItemWidth(140);
        ImGui::SliderFloat("Radius / half X", &m_radius, .15f, 1.2f, "%.2f m");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(130);
        ImGui::SliderAngle("Angle", &m_angle, -90, 90);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(115);
        ImGui::Combo("Ignore", &m_ignore, "None\0Gate\0Pillar\0Ball\0Ramp\0Floor\0");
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
        ImGui::SameLine();
        ImGui::TextDisabled("Drag the blue start or white end. Overlap uses the start.");
    }

    const char* Name(BodyId id) const
    {
        for (const auto& t : m_targets) if (t.id == id) return t.name;
        return "None";
    }

    void DrawQuery()
    {
        const auto pos = ImGui::GetCursorScreenPos();
        const float width = std::max(200.f, ImGui::GetContentRegionAvail().x);
        const float scale = std::min(width / 15.f, 47.f);
        const float height = scale * 8;
        Canvas canvas{ImGui::GetWindowDrawList(), {pos.x + width * .5f, pos.y + height * .5f}, scale};
        auto* draw = canvas.draw;
        ImGui::InvisibleButton("##query", {width, height});
        const auto mouse = canvas.World(ImGui::GetIO().MousePos);
        if (ImGui::IsItemClicked())
            m_dragStart = m_mode == 3 || (mouse - m_start).LengthSq() < (mouse - m_end).LengthSq();
        if (ImGui::IsItemActive())
        {
            auto& handle = m_dragStart ? m_start : m_end;
            handle = {std::clamp(mouse.x, -7.f, 7.f), std::clamp(mouse.y, -3.5f, 3.5f), 0};
        }

        QueryFilter filter;
        filter.mask = (m_solids ? 1u : 0u) | (m_sensors ? 2u : 0u);
        filter.includeTriggers = m_sensors;
        if (m_ignore) filter.ignoreBody = m_targets[m_ignore - 1].id;
        const Vec3 delta = m_end - m_start;
        const auto probe = Probe();
        const auto q = Turn(m_angle);
        ShapeCastHit hit;
        m_path.clear();
        m_depths.clear();
        m_overlaps.clear();
        const bool shortRay = m_mode == 0 && delta.LengthSq() < 1.e-10f;
        if (m_mode == 0 && !shortRay)
        {
            const auto ray = m_world->Raycast(m_start, delta, delta.Length(), filter);
            if (ray.Hit()) hit = {ray.body, ray.distance / delta.Length(), ray.normal, ray.point, false};
        }
        if (m_mode == 1)
        {
            m_world->ShapeCastAll(probe, m_start, q, delta, m_path, filter);
            if (!m_path.empty()) hit = m_path.front();
        }
        if (m_mode == 2) hit = m_world->CastMotion(probe, m_start, q, delta, filter);
        if (m_mode == 3)
        {
            m_world->Overlap(probe, m_start, q, m_overlaps, filter);
            m_world->Penetrations(probe, m_start, q, m_depths, filter);
        }

        draw->AddRectFilled(pos, {pos.x + width, pos.y + height}, IM_COL32(18, 25, 37, 255), 6);
        draw->PushClipRect(pos, {pos.x + width, pos.y + height}, true);
        for (int x = -7; x <= 7; ++x)
            draw->AddLine(canvas.Project({float(x), -4, 0}), canvas.Project({float(x), 4, 0}),
                          IM_COL32(39, 52, 70, 255));
        constexpr auto gold = IM_COL32(255, 190, 79, 255);
        constexpr auto blue = IM_COL32(90, 180, 255, 255);
        for (const auto& t : m_targets)
        {
            const bool selected = hit.body == t.id ||
                std::find(m_overlaps.begin(), m_overlaps.end(), t.id) != m_overlaps.end();
            const bool visible = (t.layer & filter.mask) && t.id != filter.ignoreBody;
            const auto color = selected ? gold : t.layer == 2 ? IM_COL32(45, 201, 168, 185) :
                                                               IM_COL32(93, 115, 148, 255);
            canvas.Shape(t.shape, t.centre, t.angle, visible ? color : IM_COL32(66, 78, 96, 255), visible);
        }
        const auto start = canvas.Project(m_start);
        if (m_mode != 3)
        {
            const Vec3 stop = m_start + delta * hit.fraction;
            draw->AddLine(start, canvas.Project(m_end), IM_COL32(150, 162, 184, 140), 1);
            draw->AddLine(start, canvas.Project(stop), blue, 2);
            draw->AddCircleFilled(canvas.Project(m_end), 5, IM_COL32_WHITE);
            for (const auto& h : m_path)
                draw->AddCircle(canvas.Project(m_start + delta * h.fraction), 5, gold, 16, 2);
            if (m_mode) canvas.Shape(probe, stop, m_angle, IM_COL32_WHITE, false);
            if (hit.Hit())
            {
                draw->AddCircleFilled(canvas.Project(hit.point), 4, IM_COL32_WHITE);
                draw->AddLine(canvas.Project(hit.point), canvas.Project(hit.point + hit.normal),
                              IM_COL32(255, 90, 95, 255), 3);
            }
        }
        if (m_mode) canvas.Shape(probe, m_start, m_angle, blue, false);
        draw->AddCircleFilled(start, 6, blue);
        for (const auto& d : m_depths)
            draw->AddLine(start, canvas.Project(m_start + d.normal * d.depth), gold, 3);
        draw->PopClipRect();
        if (!m_path.empty())
        {
            ImGui::TextDisabled("Full sweep");
            for (const auto& h : m_path)
            {
                ImGui::SameLine();
                ImGui::Text("%s %.2f m", Name(h.body), delta.Length() * h.fraction);
            }
        }
        if (m_mode == 3)
        {
            ImGui::Text("Overlaps %u     Positive depths %u", unsigned(m_overlaps.size()), unsigned(m_depths.size()));
            for (const auto& d : m_depths)
                ImGui::Text("%s    %.4f m    normal (%+.2f, %+.2f, %+.2f)", Name(d.body),
                            d.depth, d.normal.x, d.normal.y, d.normal.z);
        }
        else if (shortRay) ImGui::TextUnformatted("Move the end away from the origin.");
        else if (!hit.Hit()) ImGui::TextUnformatted("No hit");
        else
        {
            ImGui::Text("Hit %s     Fraction %.4f     Travel %.3f m%s", Name(hit.body),
                        hit.fraction, delta.Length() * hit.fraction, hit.startsInside ? "     Initial contact" : "");
            ImGui::Text("Point (%.2f, %.2f, %.2f)     Normal (%+.2f, %+.2f, %+.2f)",
                        hit.point.x, hit.point.y, hit.point.z, hit.normal.x, hit.normal.y, hit.normal.z);
        }
    }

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
