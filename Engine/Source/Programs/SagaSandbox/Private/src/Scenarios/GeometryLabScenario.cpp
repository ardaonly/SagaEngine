// SPDX-License-Identifier: MPL-2.0
#include "SagaSandbox/Core/ScenarioRegistry.h"
#include <SagaEngine/Math/ClosestPoints.h>

#include <imgui.h>
#include <algorithm>
#include <cmath>

namespace SagaSandbox
{
namespace
{
using SagaEngine::Math::ClosestPoints;
using SagaEngine::Math::Obb3;
using SagaEngine::Math::Segment3;
using SagaEngine::Math::Vec3;

class GeometryLabScenario final : public IScenario
{
public:
    static constexpr ScenarioDescriptor kDescriptor{
        "geometry_lab", "Geometry Lab", "Physics",
        "Drag a capsule spine across a box or a second segment and inspect the closest points."};

    const ScenarioDescriptor& GetDescriptor() const noexcept override { return kDescriptor; }
    bool OnInit() override { Load(0); return true; }
    void OnUpdate(float, uint64_t) override {}
    void OnShutdown() override {}

    void OnRenderDebugUI() override
    {
        ImGui::SetNextWindowSize({680, 560}, ImGuiCond_FirstUseEver);
        if (ImGui::Begin("Geometry Lab"))
        {
            if (ImGui::Button("Edge graze")) Load(0);
            ImGui::SameLine();
            if (ImGui::Button("Flat face")) Load(1);
            ImGui::SameLine();
            if (ImGui::Button("Skew segments")) Load(2);
            ImGui::SliderFloat("Radius", &m_radius, 0.f, 0.8f, "%.3f m");
            if (m_segments)
                ImGui::SliderFloat("Segment B height", &m_height, -2.f, 2.f, "%.3f m");
            else
                ImGui::SliderFloat("Box angle", &m_angle, -180.f, 180.f, "%.1f deg");
            ImGui::TextDisabled("XY view   /   Drag the endpoint rings   /   Grid spacing 1 m");
            DrawQuery();
        }
        ImGui::End();
    }

private:
    void Load(int preset)
    {
        m_segments = preset == 2;
        m_radius = 0.25f;
        m_height = 0.4f;
        m_angle = 0;
        m_drag = -1;
        m_a = {{4.12f, -0.84f, 0}, {0.12f, 2.16f, 0}};
        if (preset == 1) m_a = {{-1.5f, 0.75f, 0}, {1.5f, 0.75f, 0}};
        if (preset == 2) m_a = {{-3, -1, 0}, {3, 1, 0}};
        m_b = {{-1, 2, 0}, {1, -2, 0}};
    }

    void DrawQuery()
    {
        const auto top = ImGui::GetCursorScreenPos();
        const auto space = ImGui::GetContentRegionAvail();
        const ImVec2 size{std::max(160.f, space.x),
                          std::max(140.f, space.y - ImGui::GetTextLineHeightWithSpacing() * 3.5f)};
        const ImVec2 end{top.x + size.x, top.y + size.y};
        const ImVec2 centre{top.x + size.x * 0.5f, top.y + size.y * 0.5f};
        const float scale = std::min(size.x / 10.f, size.y / 6.f);
        const auto pixel = [&](Vec3 v) {
            return ImVec2{centre.x + scale * v.x, centre.y - scale * v.y};
        };

        m_b.start.z = m_b.end.z = m_height;
        Vec3* handles[]{&m_a.start, &m_a.end, &m_b.start, &m_b.end};
        const int count = m_segments ? 4 : 2;
        ImGui::InvisibleButton("##geometry", size);
        const ImVec2 mouse = ImGui::GetMousePos();
        if (ImGui::IsItemActivated())
        {
            float best = 14.f * 14.f;
            m_drag = -1;
            for (int i = 0; i < count; ++i)
            {
                const auto p = pixel(*handles[i]);
                const float dx = mouse.x - p.x, dy = mouse.y - p.y;
                if (dx * dx + dy * dy < best)
                {
                    best = dx * dx + dy * dy;
                    m_drag = i;
                }
            }
        }
        if (!ImGui::IsItemActive()) m_drag = -1;
        if (m_drag >= 0)
        {
            handles[m_drag]->x = std::clamp((mouse.x - centre.x) / scale, -4.8f, 4.8f);
            handles[m_drag]->y = std::clamp((centre.y - mouse.y) / scale, -2.8f, 2.8f);
        }

        const float angle = m_angle * 0.01745329252f;
        const float c = std::cos(angle), s = std::sin(angle);
        const Obb3 box{{}, {2, 0.5f, 1}, {Vec3{c, s, 0}, Vec3{-s, c, 0}, Vec3::Back()}};
        const auto pair = m_segments ? ClosestPoints(m_a, m_b) : ClosestPoints(m_a, box);
        if (!pair)
        {
            ImGui::TextUnformatted("Invalid geometry");
            return;
        }

        auto* draw = ImGui::GetWindowDrawList();
        draw->PushClipRect(top, end, true);
        draw->AddRectFilled(top, end, IM_COL32(16, 24, 36, 255));
        constexpr auto grid = IM_COL32(39, 54, 72, 255);
        constexpr auto blue = IM_COL32(84, 178, 250, 255);
        constexpr auto orange = IM_COL32(255, 174, 85, 255);
        constexpr auto white = IM_COL32(245, 250, 255, 255);
        for (int i = -5; i <= 5; ++i)
        {
            const float x = centre.x + scale * float(i);
            const float y = centre.y + scale * float(i);
            draw->AddLine({x, top.y}, {x, end.y}, grid);
            draw->AddLine({top.x, y}, {end.x, y}, grid);
        }
        const auto a = pixel(m_a.start), b = pixel(m_a.end);
        const float r = scale * m_radius;
        if (r > 0)
        {
            constexpr auto fill = IM_COL32(103, 71, 43, 255);
            draw->AddLine(a, b, fill, 2 * r);
            draw->AddCircleFilled(a, r, fill);
            draw->AddCircleFilled(b, r, fill);
        }
        draw->AddLine(a, b, orange, 2);
        if (m_segments)
            draw->AddLine(pixel(m_b.start), pixel(m_b.end), blue, 2);
        else
        {
            const auto x = box.axes[0] * 2.f, y = box.axes[1] * 0.5f;
            draw->AddQuad(pixel(x + y), pixel(x - y), pixel(-x - y), pixel(y - x), blue, 2);
        }
        for (int i = 0; i < count; ++i)
            draw->AddCircle(pixel(*handles[i]), 7, i < 2 ? orange : blue, 20, 2);
        const auto u = pixel(pair->pointA), v = pixel(pair->pointB);
        draw->AddLine(u, v, white, 2);
        draw->AddCircleFilled(u, 4, orange);
        draw->AddCircle(v, 6, blue, 20, 2);
        draw->PopClipRect();

        const double distance = std::sqrt(pair->distanceSquared);
        ImGui::Text("3D distance %.4f m    %s", distance,
                    distance <= m_radius ? "CONTACT" : "SEPARATED");
        ImGui::Text("A   % .3f   % .3f   % .3f", pair->pointA.x, pair->pointA.y, pair->pointA.z);
        ImGui::Text("B   % .3f   % .3f   % .3f", pair->pointB.x, pair->pointB.y, pair->pointB.z);
    }

    Segment3 m_a{}, m_b{};
    float m_radius{}, m_height{}, m_angle{};
    int m_drag = -1;
    bool m_segments = false;
};
} // namespace

SAGA_SANDBOX_REGISTER_SCENARIO(GeometryLabScenario);
} // namespace SagaSandbox
