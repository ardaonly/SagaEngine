// SPDX-License-Identifier: MPL-2.0
#include "SagaSandbox/Core/ScenarioRegistry.h"
#include "PhysicsLabView.h"
#include <SagaEngine/Math/HeightField.h>
#include <SagaEngine/Physics/RigidBodyWorld.h>

#include <array>
#include <memory>
#include <stdexcept>
#include <string>

namespace SagaSandbox
{
namespace
{
namespace PL = PhysicsLab;
namespace Scene = SagaEngine::Render::Scene;
using namespace SagaEngine::Physics;
using SagaEngine::Math::Quat;
using SagaEngine::Math::Vec3;

struct LabCollider
{
    const char* name;
    ColliderAsset asset;
    BodyType type;
    Vec3 origin;
    PL::DD::Color color;
    BodyId id{};
};

class ColliderLabScenario final : public IScenario
{
public:
    static constexpr ScenarioDescriptor kDescriptor{
        "collider_lab", "Collider Lab", "Physics",
        "Drop a convex hull and a compound body on an indexed ramp and a heightfield. Inspect cooked surfaces."};
    const ScenarioDescriptor& GetDescriptor() const noexcept override { return kDescriptor; }
    void OnAttach(const ScenarioContext& ctx) override { m_view.metrics = ctx.metrics; }
    bool OnInit() override
    {
        m_view.pitch = .28f;
        m_view.yaw = .16f;
        try
        {
            Cook();
            Reset();
        }
        catch (const std::exception& e) { Fail(e); }
        return true;
    }
    void OnShutdown() override
    {
        m_world.reset();
        m_items = {};
        m_draw.Clear();
    }
    void OnUpdate(float dt, uint64_t) override
    {
        if (!m_world || m_paused) return;
        try { m_tick += m_world->Advance(dt); }
        catch (const std::exception& e) { Fail(e); }
    }

    void OnPrepareRender(Scene::Camera& camera, Scene::RenderView& view, float aspect) override
    {
        if (!m_view.Prepare(camera, view, aspect, {0, 2.4f, 0}, {8, 4.4f}) ||
            !m_world || !m_draw.BeginFrame(0, m_view.canvas)) return;
        for (const auto& item : m_items)
        {
            const auto state = m_world->GetBody(item.id).value();
            const auto p = state.position;
            DrawAsset(m_draw, item.asset, p, state.rotation, {.color = item.color, .filled = !m_wire});
            if (m_edges && !m_wire)
                DrawAsset(m_draw, item.asset, p, state.rotation, PL::Overlay(PL::Muted, 1));
            if (m_labels)
            {
                const Vec3 offset = item.type == BodyType::Static
                    ? Vec3{3, -.45f, 2 - p.z} : Vec3{0, 1.1f, 0};
                m_draw.Text3D(p + offset, item.name, PL::Overlay({}), 15, {-32, -6});
            }
        }
        if (m_hit.Hit())
        {
            DrawContactPoint(m_draw, m_hit.point, m_hit.normal, .8f, PL::Overlay(PL::Red));
            for (const auto& item : m_items)
                if (item.id == m_hit.body)
                    m_draw.Text3D(m_hit.point, item.name, PL::Overlay({}), 15, {12, -18});
        }
        view.debugDraw = m_draw.Seal();
    }

    void OnRenderDebugUI() override
    {
        m_view.Orbit();
        m_hit = {};
        Vec3 origin, ray;
        if (m_world && !ImGui::GetIO().WantCaptureMouse && m_view.CursorRay(origin, ray))
            m_hit = m_world->Raycast(origin, ray, 60);
        if (m_view.BeginPanel("Collider Lab"))
        {
            try
            {
                if (ImGui::Button("Drop again")) Reset();
                if (m_world)
                {
                    ImGui::SameLine();
                    ImGui::Checkbox("Pause", &m_paused);
                    ImGui::SameLine();
                    if (ImGui::Button("Step")) { m_paused = true; m_world->Step(); ++m_tick; }
                    if (ImGui::Button("Lift and spin"))
                    {
                        for (const auto& item : m_items)
                            if (item.type == BodyType::Dynamic)
                            {
                                m_world->ApplyImpulse(item.id, {0, 5, 0});
                                m_world->ApplyAngularImpulse(item.id, {0, 0, .45f});
                            }
                    }
                    ImGui::Text("64 Hz   Tick %llu", static_cast<unsigned long long>(m_tick));
                    ImGui::Checkbox("Wireframe", &m_wire);
                    ImGui::SameLine();
                    ImGui::Checkbox("Edges", &m_edges);
                    ImGui::Checkbox("Labels", &m_labels);
                    ImGui::Separator();
                    ImGui::TextDisabled("Hover a surface to sample its normal");
                    for (const auto& item : m_items)
                    {
                        const auto v = item.asset.Version();
                        ImGui::Text("%-11s  r%u  %08X", item.name, v.revision, unsigned(v.content));
                        if (ImGui::IsItemHovered())
                            ImGui::SetTooltip("Format %u / %016llX", v.format,
                                static_cast<unsigned long long>(v.content));
                    }
                    if (m_hit.Hit())
                        ImGui::Text("Hit   %.2f  %.2f  %.2f", m_hit.point.x, m_hit.point.y, m_hit.point.z);
                }
            }
            catch (const std::exception& e) { Fail(e); }
            if (!m_error.empty()) ImGui::TextWrapped("%s", m_error.c_str());
            m_view.CameraControls();
        }
        ImGui::End();
    }

private:
    void Cook()
    {
        const Vec3 ramp[]{{0, 1.2f, -2}, {0, 1.2f, 2}, {6, 0, 2}, {6, 0, -2}};
        const std::uint32_t indices[]{0, 1, 2, 0, 2, 3};
        const auto grid = SagaEngine::Math::HeightField::FromHeights({0, -2, 7, 5}, {
            0, .1f, .2f, .2f, .1f, .2f, .5f,
            0, .1f, .1f, .1f, .1f, .2f, .4f,
            0, .1f, .1f, .1f, .1f, .2f, .3f,
            0, .1f, .1f, .1f, .1f, .2f, .4f,
            0, .1f, .2f, .2f, .1f, .2f, .5f}).value();
        const Vec3 hull[]{{-.7f,-.5f,-.6f}, {-.7f,-.5f,.6f}, {.7f,-.5f,.6f}, {.7f,-.5f,-.6f},
                          {-.3f,.7f,0}, {.3f,.7f,0}};
        const ColliderPart parts[]{{CollisionShape::Box(1, .14f, .2f)},
                                   {CollisionShape::Sphere(.45f), {-1, 0, 0}},
                                   {CollisionShape::Sphere(.45f), {1, 0, 0}}};
        m_items = {{
            {"Mesh", ColliderAsset::Mesh(ramp, indices), BodyType::Static, {-6, 0, 0}, PL::Solid},
            {"Heightfield", ColliderAsset::HeightField(grid), BodyType::Static, {0, 0, -2}, PL::Sensor},
            {"Convex hull", ColliderAsset::ConvexHull(hull), BodyType::Dynamic, {-4, 4, 0}, PL::Gold},
            {"Compound", ColliderAsset::Compound(parts), BodyType::Dynamic, {3, 3, 0}, PL::Blue}
        }};
    }

    void Reset()
    {
        m_error.clear();
        m_hit = {};
        m_paused = false;
        m_tick = 0;
        m_world = std::make_unique<RigidBodyWorld>(RigidBodyWorldConfig{.capacity = 8, .tickRateHz = 64});
        for (auto& item : m_items)
        {
            RigidBodyDesc d;
            d.type = item.type;
            d.position = item.origin;
            d.restitution = .12f;
            item.id = m_world->AddAsset(d, item.asset, item.asset.Version());
            if (item.id == BodyId::kInvalid) throw std::runtime_error(std::string("Invalid collider: ") + item.name);
        }
    }
    void Fail(const std::exception& e) { m_error = e.what(); m_world.reset(); }

    std::unique_ptr<RigidBodyWorld> m_world;
    std::array<LabCollider, 4> m_items{};
    PL::Viewport m_view;
    PL::DD::Recorder m_draw{512};
    RaycastHit m_hit{};
    std::uint64_t m_tick{};
    bool m_paused{}, m_wire{}, m_edges = true, m_labels = true;
    std::string m_error;
};
} // namespace
SAGA_SANDBOX_REGISTER_SCENARIO(ColliderLabScenario);
} // namespace SagaSandbox
