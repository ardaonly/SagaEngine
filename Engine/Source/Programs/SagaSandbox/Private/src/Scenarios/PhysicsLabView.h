// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaSandbox/Core/IScenario.h"
#include "SagaSandbox/UI/SwissTechnical.h"
#include <SagaEngine/Physics/PhysicsDebugDraw.h>
#include <SagaEngine/Platform/IWindow.h>

#include <algorithm>
#include <cmath>
#include <imgui.h>

namespace SagaSandbox::PhysicsLab
{
namespace DD = SagaEngine::DebugDraw;
namespace Scene = SagaEngine::Render::Scene;
using SagaEngine::Math::Mat4;
using SagaEngine::Math::Vec2;
using SagaEngine::Math::Vec3;

inline constexpr DD::Color Gold{1, .58f, .075f};
inline constexpr DD::Color Blue{.065f, .42f, 1};
inline constexpr DD::Color Red{1, .13f, .09f};
inline constexpr DD::Color Sensor{.04f, .78f, .55f};
inline constexpr DD::Color Solid{.29f, .38f, .52f};
inline constexpr DD::Color Muted{.16f, .19f, .25f};

inline DD::Style Overlay(DD::Color color, float width = 2)
{
    return {.color = color, .width = width, .depth = DD::Depth::Overlay,
            .category = DD::Category::Physics};
}

// The labs inspect the XY plane. Keep the camera oblique enough to see
// depth, but limit the orbit so the plane always remains pickable.
struct Viewport
{
    const Saga::WindowMetrics* metrics{};
    Vec2 canvas{};
    Mat4 projection{}, inverse{};
    float yaw{}, pitch{}, zoom = 1;
    bool ready{}, panelVisible{};

    bool Prepare(Scene::Camera& camera, Scene::RenderView& view, float aspect,
                 Vec3 focus = {}, Vec2 halfSize = {8.1f, 4.65f})
    {
        view.debugDraw.reset();
        ready = false;
        if (!(aspect > 0)) return false;
        canvas = metrics && metrics->Drawable()
            ? Vec2{float(metrics->width), float(metrics->height)} : Vec2{};
        const Vec3 orbit{std::sin(yaw) * std::cos(pitch), std::sin(pitch),
                         std::cos(yaw) * std::cos(pitch)};
        camera.position = focus + orbit * 20.f;
        camera.view = Mat4::LookAtRH(camera.position, focus, Vec3::Up());
        // Keep the focus centred in the space to the right of the inspector.
        const float panel = panelVisible && canvas.x > 0 ? std::min(.45f, 320.f / canvas.x) : 0;
        panelVisible = false;
        const float h = std::max(halfSize.y, halfSize.x / (aspect * (1 - panel))) * zoom;
        const float w = h * aspect;
        camera.projection = Mat4::OrthoRH_ZO(-w * (1 + panel), w * (1 - panel), -h, h, .1f, 60.f);
        camera.RecomputeViewProj();
        camera.RecomputeFrustum();
        projection = camera.viewProj;
        ready = projection.InverseChecked(inverse);
        view.environment = {};
        return ready;
    }

    Vec2 Project(Vec3 point) const
    {
        const auto p = projection.TransformPoint(point);
        return {(.5f + .5f * p.x) * canvas.x, (.5f - .5f * p.y) * canvas.y};
    }

    bool CursorRay(Vec3& origin, Vec3& ray) const
    {
        if (!ready || canvas.x <= 0 || canvas.y <= 0) return false;
        const auto mouse = ImGui::GetIO().MousePos;
        const auto pos = ImGui::GetMainViewport()->Pos;
        const float x = 2 * (mouse.x - pos.x) / canvas.x - 1;
        const float y = 1 - 2 * (mouse.y - pos.y) / canvas.y;
        origin = inverse.TransformPoint({x, y, 0});
        ray = inverse.TransformPoint({x, y, 1}) - origin;
        return origin.IsFinite() && ray.IsFinite() && ray.LengthSq() > 0;
    }

    bool CursorOnPlane(Vec3& point) const
    {
        Vec3 origin, ray;
        if (!CursorRay(origin, ray)) return false;
        if (std::abs(ray.z) < 1.e-5f) return false;
        point = origin - ray * (origin.z / ray.z);
        return point.IsFinite();
    }

    void Orbit()
    {
        const auto& io = ImGui::GetIO();
        if (io.WantCaptureMouse) return;
        if (ImGui::IsMouseDragging(ImGuiMouseButton_Right))
        {
            yaw = std::clamp(yaw - io.MouseDelta.x * .008f, -1.25f, 1.25f);
            pitch = std::clamp(pitch + io.MouseDelta.y * .008f, -1.05f, 1.05f);
        }
        zoom = std::clamp(zoom * std::exp(-io.MouseWheel * .1f), .45f, 2.f);
    }

    void Front() { yaw = pitch = 0; zoom = 1; }

    bool BeginPanel(const char* title)
    {
        panelVisible = true;
        const auto* vp = ImGui::GetMainViewport();
        const float y = Swiss::BarHeight() + 16;
        ImGui::SetNextWindowPos({vp->Pos.x + 16, vp->Pos.y + y}, ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowSizeConstraints({292, 80}, {292, std::max(80.f, vp->Size.y - y - 12)});
        return ImGui::Begin(title, nullptr, ImGuiWindowFlags_AlwaysAutoResize);
    }

    void CameraControls()
    {
        ImGui::Separator();
        if (ImGui::Button("Front")) Front();
        ImGui::SameLine();
        if (ImGui::Button("3D")) { yaw = .52f; pitch = .33f; zoom = 1; }
        ImGui::TextDisabled("Right drag to orbit / wheel to zoom");
    }
};
} // namespace SagaSandbox::PhysicsLab
