// SPDX-License-Identifier: MPL-2.0
#include "SagaSandbox/Core/ScenarioRegistry.h"
#include "PhysicsLabView.h"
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

struct JointRun
{
    RigidBodyWorld world{{.capacity = 16, .tickRateHz = 64}};
    static constexpr Vec3 pivot{-5.4f, 2.4f, 0};
    const CollisionShape slab = CollisionShape::Box(1.45f, 2.1f, .1f);
    const CollisionShape floor = CollisionShape::Box(7, .2f, 3.5f);
    BodyId door{}, ground{};
    JointId hinge{};
    std::array<BodyId, 7> beads{};
    std::array<JointId, 6> rods{};
    std::uint64_t tick{};
    float target = .85f, torque = 32;
    bool powered = true;
    JointBreak last{};
    struct Panel
    {
        float x{}, limit{};
        BodyId body{};
        JointId weld{};
        JointBreak failure{};
    };
    const CollisionShape rail = CollisionShape::Box(1.48f, .11f, .18f);
    const CollisionShape strip = CollisionShape::Box(.42f, 1.48f, .09f);
    BodyId support{};
    std::array<Panel, 3> panels{{{-1.33f, 60}, {-.38f, 120}, {.57f, 210}}};
    float strike = 1.5f;

    BodyId Body(Vec3 p, CollisionShape shape, BodyType type)
    {
        RigidBodyDesc d;
        d.type = type;
        d.shape = shape;
        d.position = p;
        d.restitution = .1f;
        const auto id = world.AddBody(d);
        if (id == BodyId::kInvalid) throw std::runtime_error("Cannot create joint body");
        return id;
    }

    JointRun()
    {
        ground = Body({0, -.2f, 0}, floor, BodyType::Static);
        const auto post = Body(pivot, CollisionShape::Box(.09f, 2.4f, .09f), BodyType::Static);
        door = Body(pivot + Vec3{1.62f, 0, 0}, slab, BodyType::Dynamic);
        hinge = world.AddHingeJoint(post, door, {pivot, {0, 1, 0}, -1.25f, 1.25f});
        if (hinge == JointId::Invalid) throw std::runtime_error("Cannot attach hinge");
        Drive();
        const Vec3 top{3, 6.6f, 0};
        const Vec3 spacing{0, -.86f, 0};
        beads[0] = Body(top, CollisionShape::Sphere(.16f), BodyType::Static);
        for (std::size_t i = 0; i < rods.size(); ++i)
        {
            const auto a = top + spacing * float(i);
            const auto b = a + spacing;
            beads[i+1] = Body(b, CollisionShape::Sphere(i == 5 ? .35f : .14f), BodyType::Dynamic);
            rods[i] = world.AddDistanceJoint(beads[i], beads[i+1], {a, b, .86f, .86f, i == 5 ? 110.f : 0});
            if (rods[i] == JointId::Invalid) throw std::runtime_error("Cannot attach chain");
        }
        Swing();
        support = Body({-.38f, 5.03f, 0}, rail, BodyType::Static);
        for (auto& panel : panels)
        {
            panel.body = Body({panel.x, 3.33f, 0}, strip, BodyType::Dynamic);
            AttachPanel(panel);
        }
    }

    void AttachPanel(Panel& panel)
    {
        panel.weld = world.AddFixedJoint(support, panel.body,
            {.pivot = {panel.x, 4.88f, 0}, .breakTorque = panel.limit});
        if (panel.weld == JointId::Invalid) throw std::runtime_error("Cannot weld panel");
        panel.failure = {};
    }

    void Strike()
    {
        for (const auto& panel : panels)
            if (!panel.failure.step) world.ApplyImpulse(panel.body, {0, 0, -strike});
    }

    void Repair()
    {
        for (auto& panel : panels)
        {
            if (!panel.failure.step) continue;
            if (!world.SetTransform(panel.body, {panel.x, 3.33f, 0}, Quat::Identity()) ||
                !world.SetLinearVelocity(panel.body, {}) || !world.SetAngularVelocity(panel.body, {}))
                throw std::runtime_error("Cannot restore panel pose");
            AttachPanel(panel);
        }
    }

    void Drive()
    {
        const auto motor = powered ? HingeMotor{MotorMode::Position, target, torque} : HingeMotor{};
        if (!world.SetHingeMotor(hinge, motor)) throw std::runtime_error("Hinge target rejected");
    }
    void Swing() { world.ApplyImpulse(beads.back(), {2.5f, 0, 0}); }
    void Pull()
    {
        if (auto joint = world.GetJoint(rods.back()))
            world.ApplyImpulse(beads.back(), (joint->pointB - joint->pointA).Normalized() * 12.f);
    }
    void Advance(double seconds)
    {
        tick += world.Advance(seconds);
        for (const auto& event : world.JointBreaks())
        {
            if (event.id == rods.back()) last = event;
            for (auto& panel : panels)
                if (panel.weld == event.id) panel.failure = event;
        }
    }

    void Draw(PL::DD::Recorder& draw) const
    {
        const auto solid = [](PL::DD::Color c) {
            return PL::DD::Style{.color = c, .category = PL::DD::Category::Physics, .filled = true};
        };
        const auto doorPose = world.GetBody(door).value();
        DrawCollider(draw, floor, world.GetBody(ground)->position, Quat::Identity(), solid(PL::Muted));
        DrawCollider(draw, slab, doorPose.position, doorPose.rotation, solid(PL::Blue));
        DrawCollider(draw, rail, world.GetBody(support)->position, Quat::Identity(), solid(PL::Solid));
        for (const auto& panel : panels)
        {
            const auto pose = world.GetBody(panel.body).value();
            const bool broken = panel.failure.step != 0;
            DrawCollider(draw, strip, pose.position, pose.rotation, solid(broken ? PL::Red : PL::Gold));
            draw.Line({panel.x - .32f, 4.88f, .12f}, {panel.x + .32f, 4.88f, .12f},
                      PL::Overlay(broken ? PL::Red : PL::Sensor, 4));
            draw.Text3D({panel.x - .2f, 5.42f, 0}, std::to_string(int(panel.limit)),
                        PL::Overlay({}), 14);
        }
        draw.Text3D({-1.52f, 5.86f, 0}, "WELDS / Nm", PL::Overlay({}), 15);
        draw.Box(pivot, {.09f, 2.4f, .09f}, Quat::Identity(), solid(PL::Solid));
        draw.Line(pivot - Vec3{0, 2.3f, 0}, pivot + Vec3{0, 2.3f, 0}, PL::Overlay(PL::Gold, 3));
        const Vec3 base = pivot - Vec3{0, 2.35f, 0};
        for (float limit : {-1.25f, 1.25f, target})
        {
            const auto end = base + Quat::FromAxisAngle({0, 1, 0}, limit).Rotate({3.07f, 0, 0});
            draw.Line(base, end, PL::Overlay(limit == target && powered ? PL::Sensor : PL::Solid, 2));
        }
        draw.Text3D(pivot + Vec3{0, 2.7f, 0}, "HINGE", PL::Overlay({}), 15);
        for (std::size_t i = 0; i < beads.size(); ++i)
        {
            const auto body = world.GetBody(beads[i]).value();
            const bool end = i == rods.size();
            const auto color = end && last.step ? PL::Red : body.asleep ? PL::Solid : PL::Gold;
            draw.Sphere(body.position, end ? .35f : i == 0 ? .16f : .14f, solid(color));
            if (i)
                if (auto link = world.GetJoint(rods[i-1]))
                    draw.Line(link->pointA, link->pointB, PL::Overlay(end ? PL::Red : PL::Sensor, 3));
        }
        draw.Text3D({3, 6.95f, 0}, last.step ? "BROKEN" : "CHAIN", PL::Overlay({}), 15);
    }
};

class JointLabScenario final : public IScenario
{
public:
    static constexpr ScenarioDescriptor kDescriptor{
        "joint_lab", "Joint Lab", "Physics",
        "Strike three welded panels, drive a door hinge and pull a breakable chain."};
    const ScenarioDescriptor& GetDescriptor() const noexcept override { return kDescriptor; }
    void OnAttach(const ScenarioContext& ctx) override { m_view.metrics = ctx.metrics; }
    bool OnInit() override { m_view.pitch = .3f; Reset(); return true; }
    void OnShutdown() override { m_run.reset(); m_draw.Clear(); }
    void OnUpdate(float dt, uint64_t) override
    {
        if (!m_run || m_paused) return;
        try { m_run->Advance(dt); }
        catch (const std::exception& e) { Fail(e); }
    }
    void OnPrepareRender(Scene::Camera& camera, Scene::RenderView& view, float aspect) override
    {
        if (!m_view.Prepare(camera, view, aspect, {0, 3.2f, 0}, {7.7f, 4.9f}) ||
            !m_run || !m_draw.BeginFrame(0, m_view.canvas)) return;
        m_run->Draw(m_draw);
        view.debugDraw = m_draw.Seal();
    }
    void OnRenderDebugUI() override
    {
        m_view.Orbit();
        if (m_view.BeginPanel("Joint Lab"))
        {
            try
            {
                if (ImGui::Button("Reset")) Reset();
                ImGui::SameLine();
                ImGui::Checkbox("Pause", &m_paused);
                ImGui::SameLine();
                if (ImGui::Button("Step") && m_run)
                {
                    m_paused = true;
                    m_run->Advance(m_run->world.StepSeconds());
                }
                if (m_run) Controls(*m_run);
            }
            catch (const std::exception& e) { Fail(e); }
            if (!m_error.empty()) ImGui::TextWrapped("%s", m_error.c_str());
            m_view.CameraControls();
        }
        ImGui::End();
    }

private:
    void Controls(JointRun& run)
    {
        ImGui::Text("64 Hz   Tick %llu", static_cast<unsigned long long>(run.tick));
        ImGui::Separator();
        ImGui::Text("Door   %.3f rad", run.world.GetJoint(run.hinge)->value);
        bool changed = ImGui::Checkbox("Motor", &run.powered);
        changed |= ImGui::SliderFloat("Target", &run.target, -1.25f, 1.25f, "%.2f rad", ImGuiSliderFlags_AlwaysClamp);
        changed |= ImGui::SliderFloat("Torque", &run.torque, 1, 80, "%.1f Nm", ImGuiSliderFlags_AlwaysClamp);
        if (changed) run.Drive();
        ImGui::Separator();
        ImGui::TextUnformatted("Fixed joints");
        ImGui::SliderFloat("Impact", &run.strike, .25f, 3.f, "%.2f N s", ImGuiSliderFlags_AlwaysClamp);
        if (ImGui::Button("Strike panels")) run.Strike();
        ImGui::SameLine();
        if (ImGui::Button("Repair")) run.Repair();
        for (const auto& panel : run.panels)
        {
            if (panel.failure.step)
                ImGui::Text("%.0f Nm   broke at %.1f Nm", panel.limit, panel.failure.torque);
            else
                ImGui::Text("%.0f Nm   attached", panel.limit);
        }
        ImGui::Separator();
        ImGui::Text("Chain   %s", run.world.GetBody(run.beads[1])->asleep ? "Sleeping" : "Awake");
        if (ImGui::Button("Sleep")) run.world.SleepBody(run.beads[1]);
        ImGui::SameLine();
        if (ImGui::Button("Wake")) run.world.WakeBody(run.beads[1]);
        if (!run.last.step)
        {
            if (ImGui::Button("Swing")) run.Swing();
            ImGui::SameLine();
            if (ImGui::Button("Pull to break")) run.Pull();
            ImGui::TextDisabled("Red link breaks above 110 N");
        }
        else ImGui::Text("Broke at tick %llu   %.1f N",
            static_cast<unsigned long long>(run.last.step), run.last.force);
    }
    void Fail(const std::exception& e) { m_error = e.what(); m_run.reset(); }
    void Reset()
    {
        m_run.reset();
        m_error.clear();
        m_paused = false;
        try { m_run = std::make_unique<JointRun>(); }
        catch (const std::exception& e) { Fail(e); }
    }
    PL::Viewport m_view;
    PL::DD::Recorder m_draw{512};
    std::unique_ptr<JointRun> m_run;
    bool m_paused{};
    std::string m_error;
};
} // namespace
SAGA_SANDBOX_REGISTER_SCENARIO(JointLabScenario);
} // namespace SagaSandbox
