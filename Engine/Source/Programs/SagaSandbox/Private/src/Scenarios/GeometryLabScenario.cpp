// SPDX-License-Identifier: MPL-2.0
#include "SagaSandbox/Core/ScenarioRegistry.h"
#include <SagaEngine/DebugDraw/DebugDraw.h>
#include <SagaEngine/Platform/IWindow.h>
#include "SagaSandbox/UI/SwissTechnical.h"
#include <SagaEngine/Math/ClosestPoints.h>

#include <algorithm>
#include <cmath>
#include <optional>

namespace SagaSandbox
{
namespace
{
using SagaEngine::Math::ClosestPoints;
using SagaEngine::Math::Mat4;
using SagaEngine::Math::Obb3;
using SagaEngine::Math::Quat;
using SagaEngine::Math::Segment3;
using SagaEngine::Math::Vec2;
using SagaEngine::Math::Vec3;
namespace DD = SagaEngine::DebugDraw;
namespace Scene = SagaEngine::Render::Scene;

class GeometryLabScenario final : public IScenario
{
public:
    static constexpr ScenarioDescriptor kDescriptor{
        "geometry_lab", "Geometry Lab", "Physics",
        "Drag a capsule spine across a box or a second segment and inspect the closest points."};

    const ScenarioDescriptor& GetDescriptor() const noexcept override { return kDescriptor; }
    void OnAttach(const ScenarioContext& ctx) override { m_metrics = ctx.metrics; }
    bool OnInit() override
    {
        Load(0);
        return true;
    }
    void OnUpdate(float, uint64_t) override {}
    void OnShutdown() override { m_draw.Clear(); }

    void OnPrepareRender(Scene::Camera& camera, Scene::RenderView& view, float aspect) override
    {
        m_ready = false;
        if (!(aspect > 0)) return;
        const Vec3 orbit{std::sin(m_yaw) * std::cos(m_pitch), std::sin(m_pitch),
                         std::cos(m_yaw) * std::cos(m_pitch)};
        camera.position = orbit * 16.f;
        camera.view = Mat4::LookAtRH(camera.position, {}, Vec3::Up());
        const float h = std::max(3.9f, 6.4f / aspect) * m_zoom;
        const float w = h * aspect;
        camera.projection = Mat4::OrthoRH_ZO(-w, w, -h, h, .1f, 40.f);
        camera.RecomputeViewProj();
        camera.RecomputeFrustum();
        m_projection = camera.viewProj;
        m_ready = m_projection.InverseChecked(m_inverse);

        view.environment = {};
        const auto rotation = Quat::FromAxisAngle(Vec3::Back(), m_angle * .01745329252f);
        const Obb3 box{{}, {2, .5f, 1},
                       {rotation.Rotate(Vec3::Right()), rotation.Rotate(Vec3::Up()), Vec3::Back()}};
        m_drawnRadius = m_radius;
        m_pair = m_segments ? ClosestPoints(m_a, m_b) : ClosestPoints(m_a, box);

        const Vec2 canvas = m_metrics && m_metrics->Drawable()
            ? Vec2{float(m_metrics->width), float(m_metrics->height)} : Vec2{};
        if (!m_draw.BeginFrame(0, canvas)) return;
        if (m_segments)
            m_draw.Capsule(m_b.start, m_b.end, .035f, {.color = {.74f,.78f,.84f}, .filled = true});
        else
            m_draw.Box(box.centre, box.halfExtents, rotation, {.color = {.32f,.36f,.42f}, .filled = true});
        m_draw.Capsule(m_a.start, m_a.end, m_radius > 0 ? m_radius : .011f,
                       {.color = {.015f,.115f,1}, .filled = true});
        if (m_pair)
            m_draw.Line(m_pair->pointA, m_pair->pointB,
                        {.color = {1,.55f,.065f}, .width = 2.f, .depth = DD::Depth::Overlay});
        if (canvas.x > 0 && m_handlesVisible) DrawMarkers(canvas);
        m_handlesVisible = false;
        view.debugDraw = m_draw.Seal();
    }

    void OnRenderDebugUI() override
    {
        auto* vp = ImGui::GetMainViewport();
        if (m_ready && vp->Size.x > 0 && vp->Size.y > 0)
        {
            m_handlesVisible = true;
            HandleInput(*vp);
        }

        ImGui::SetNextWindowPos({vp->Pos.x + 16, vp->Pos.y + Swiss::BarHeight() + 16}, ImGuiCond_FirstUseEver);
        if (ImGui::Begin("Geometry Lab###GeometryLab3D", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
        {
            const char* presets[]{"Edge graze", "Flat face", "Skew segments"};
            ImGui::SetNextItemWidth(162);
            if (ImGui::Combo("##preset", &m_preset, presets, IM_ARRAYSIZE(presets))) Load(m_preset);
            ImGui::SameLine();
            if (ImGui::Button("Reset")) Load(m_preset);
            ImGui::PushItemWidth(156);
            ImGui::SliderFloat("Radius", &m_radius, 0.f, .8f, "%.3f m", ImGuiSliderFlags_AlwaysClamp);
            if (m_segments)
            {
                if (ImGui::SliderFloat("B depth", &m_b.start.z, -2.f, 2.f, "%.3f m", ImGuiSliderFlags_AlwaysClamp))
                    m_b.end.z = m_b.start.z;
            }
            else
                ImGui::SliderFloat("Angle", &m_angle, -180.f, 180.f, "%.1f deg", ImGuiSliderFlags_AlwaysClamp);
            ImGui::PopItemWidth();
            if (ImGui::Button("3D view")) ResetView();
            ImGui::SameLine();
            if (ImGui::Button("Front (XY)")) { m_yaw = m_pitch = 0; m_zoom = 1; }
            ImGui::SameLine();
            ImGui::Checkbox("Grid", &m_grid);
            ImGui::Separator();
            if (m_pair)
            {
                const double distance = std::sqrt(m_pair->distanceSquared);
                ImGui::Text("Axis distance   %.4f m", distance);
                ImGui::Text("Gap   %+.4f m   %s", distance - m_drawnRadius,
                            distance <= m_drawnRadius ? "Contact" : "Separated");
                if (ImGui::TreeNode("Closest points"))
                {
                    const auto& a = m_pair->pointA;
                    const auto& b = m_pair->pointB;
                    ImGui::Text("A    % .3f  % .3f  % .3f", a.x, a.y, a.z);
                    ImGui::Text("B    % .3f  % .3f  % .3f", b.x, b.y, b.z);
                    ImGui::TreePop();
                }
            }
            else ImGui::TextDisabled("No measurement");
            ImGui::TextDisabled("Drag endpoints   /   RMB orbit");
            ImGui::TextDisabled("Wheel zoom   /   Grid 1 m");
        }
        ImGui::End();
    }

private:
    void ResetView()
    {
        m_yaw = m_segments ? .83f : .47f;
        m_pitch = .32f;
        m_zoom = 1.f;
    }

    void Load(int preset)
    {
        m_preset = preset;
        m_segments = preset == 2;
        m_radius = .25f;
        m_angle = 0;
        m_drag = -1;
        m_a = {{4.12f, -.84f, 0}, {.12f, 2.16f, 0}};
        if (preset == 1) m_a = {{-1.5f, .75f, 0}, {1.5f, .75f, 0}};
        if (preset == 2) m_a = {{-3, -1, 0}, {3, 1, 0}};
        m_b = {{-1, 2, .4f}, {1, -2, .4f}};
        ResetView();
    }

    // The camera is orthographic. Input and the renderer use the same
    // logical coordinates even when the swap chain uses a different DPI.
    Vec2 Project(Vec3 world, Vec2 size) const
    {
        const auto p = m_projection.TransformPoint(world);
        return {(.5f + .5f*p.x)*size.x, (.5f - .5f*p.y)*size.y};
    }

    void DrawMarkers(Vec2 size)
    {
        if (m_grid)
        {
            const DD::Style grid{.color = {.38f,.45f,.56f,.18f}, .width = 1};
            for (int x = -5; x <= 5; ++x)
                m_draw.Line2D(Project({float(x),-3,0},size), Project({float(x),3,0},size),grid);
            for (int y = -3; y <= 3; ++y)
                m_draw.Line2D(Project({-5,float(y),0},size), Project({5,float(y),0},size),grid);
        }
        constexpr DD::Color gold{1,.55f,.065f};
        const auto ring = [&](Vec3 p, float radius, DD::Color colour)
        {
            const auto at = Project(p,size);
            m_draw.Circle2D(at, radius, {.color = {.01f,.012f,.02f,.85f}, .width = 4});
            m_draw.Circle2D(at, radius, {.color = colour, .width = 1.6f});
        };
        if (m_pair)
        {
            ring(m_pair->pointA,3,gold);
            ring(m_pair->pointB,6,gold);
        }
        const Vec3 points[]{m_a.start, m_a.end, m_b.start, m_b.end};
        for (int i = 0; i < (m_segments ? 4 : 2); ++i)
            ring(points[i], 7, m_drag == i ? gold : DD::Color{});
    }

    void HandleInput(const ImGuiViewport& vp)
    {
        const auto& io = ImGui::GetIO();
        Vec3* points[]{&m_a.start, &m_a.end, &m_b.start, &m_b.end};
        const char* names[]{"A0", "A1", "B0", "B1"};
        float nearest = 14.f * 14.f;
        int hovered = -1;
        for (int i = 0; i < (m_segments ? 4 : 2); ++i)
        {
            const auto xy = Project(*points[i], {vp.Size.x, vp.Size.y});
            const ImVec2 p{vp.Pos.x + xy.x, vp.Pos.y + xy.y};
            const ImVec2 label{p.x + 11, p.y - ImGui::GetFontSize() * .5f};
            ImGui::GetBackgroundDrawList()->AddText(label, IM_COL32_WHITE, names[i]);
            const float dx = io.MousePos.x - p.x, dy = io.MousePos.y - p.y;
            const float d = dx*dx + dy*dy;
            if (d < nearest) { nearest = d; hovered = i; }
        }
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) m_drag = -1;
        if (io.WantCaptureMouse && m_drag < 0) return;
        if (hovered >= 0 || m_drag >= 0) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) m_drag = hovered;
        if (m_drag >= 0)
        {
            // Intersect the cursor ray with the endpoint's own XY plane.
            // The limited orbit keeps that plane pickable at every angle.
            auto& handle = *points[m_drag];
            const float x = 2 * (io.MousePos.x - vp.Pos.x) / vp.Size.x - 1;
            const float y = 1 - 2 * (io.MousePos.y - vp.Pos.y) / vp.Size.y;
            const Vec3 origin = m_inverse.TransformPoint({x, y, 0});
            const Vec3 ray = m_inverse.TransformPoint({x, y, 1}) - origin;
            if (std::abs(ray.z) < 1.e-5f) return;
            const Vec3 p = origin + ray * ((handle.z - origin.z) / ray.z);
            handle.x = std::clamp(p.x, -4.8f, 4.8f);
            handle.y = std::clamp(p.y, -2.8f, 2.8f);
            return;
        }
        if (ImGui::IsMouseDragging(ImGuiMouseButton_Right))
        {
            m_yaw = std::clamp(m_yaw - io.MouseDelta.x * .008f, -1.32f, 1.32f);
            m_pitch = std::clamp(m_pitch + io.MouseDelta.y * .008f, -1.15f, 1.15f);
        }
        m_zoom = std::clamp(m_zoom * std::exp(-io.MouseWheel * .1f), .48f, 2.f);
    }

    const Saga::WindowMetrics* m_metrics{};
    DD::Recorder m_draw{64};
    bool m_handlesVisible = true;
    Mat4 m_projection, m_inverse;
    std::optional<SagaEngine::Math::ClosestPair3> m_pair;
    Segment3 m_a{}, m_b{};
    float m_radius{}, m_drawnRadius{}, m_angle{}, m_yaw{}, m_pitch{}, m_zoom{};
    int m_preset{}, m_drag = -1;
    bool m_segments{}, m_ready{}, m_grid{};
};
} // namespace

SAGA_SANDBOX_REGISTER_SCENARIO(GeometryLabScenario);
} // namespace SagaSandbox
