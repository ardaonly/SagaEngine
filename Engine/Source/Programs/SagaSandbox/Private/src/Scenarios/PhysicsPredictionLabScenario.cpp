// SPDX-License-Identifier: MPL-2.0
#include "SagaSandbox/Core/ScenarioRegistry.h"
#include "PhysicsLabView.h"
#include "SagaEngine/ECS/Components/TransformComponent.h"
#include "SagaEngine/Input/Commands/InputCommand.h"
#include "SagaEngine/ServerAuthority/Simulation/CharacterPrediction.h"
#include "SagaEngine/ServerAuthority/Simulation/PhysicsReplication.h"
#include "SagaEngine/Simulation/SimulationTick.h"

#include <deque>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace SagaSandbox
{
namespace
{
using namespace SagaEngine::Physics;
using namespace SagaEngine::ServerAuthority::Simulation;
using SagaEngine::Math::Vec3;
using SagaEngine::Math::Quat;
namespace PL = PhysicsLab;
namespace Scene = SagaEngine::Render::Scene;

struct PredictionRun
{
    static constexpr RigidBodyWorldConfig config{.capacity = 16, .tickRateHz = 64};
    SagaEngine::ECS::WorldState world;
    PhysicsAuthority server{world, config};
    CharacterPrediction client{config};
    SagaEngine::Simulation::SimulationTick clock{64};
    PhysicsBinding player;
    std::vector<RigidBodyDesc> course;
    std::deque<CharacterCheckpoint> updates;
    CharacterCheckpoint confirmed;
    CharacterCorrection lastCorrection;
    unsigned corrections{}, drops{};
    int delay = 12;
    bool automatic = true, loseJumps = true, dropNext{}, jump{};
    float axis{};

    SagaEngine::ECS::EntityHandle Entity(Vec3 position)
    {
        auto e = world.CreateEntity();
        world.AddComponent<SagaEngine::ECS::TransformComponent>(e).transform.position = position;
        return e;
    }

    void Box(Vec3 p, Vec3 half)
    {
        RigidBodyDesc d;
        d.type = BodyType::Static;
        d.position = p;
        d.shape = CollisionShape::Box(half.x, half.y, half.z);
        if (!server.Attach(Entity(p), d) || !client.AddStatic(d))
            throw std::logic_error("Course creation failed");
        course.push_back(d);
    }

    PredictionRun()
    {
        Box({0, -.25f, 0}, {6, .25f, 1.6f});
        Box({-5.8f, 1, 0}, {.2f, 1, 1.6f});
        Box({5.8f, 1, 0}, {.2f, 1, 1.6f});
        Box({0, .12f, 0}, {1, .12f, 1.6f});
        player = server.AttachCharacter(Entity({-4.5f, .91f, 0}), 1).value();
        confirmed = server.Checkpoint(player).value();
        if (!client.Reset(confirmed)) throw std::logic_error("Owner initialization failed");
    }

    void Deliver(std::size_t remaining)
    {
        while (updates.size() > remaining)
        {
            confirmed = updates.front();
            updates.pop_front();
            const auto result = client.Reconcile(confirmed);
            if (result.action == Correction::Replayed || result.action == Correction::Snapped)
            {
                ++corrections;
                lastCorrection = result;
            }
        }
    }

    void Tick()
    {
        InputCommand input;
        input.sequence = input.clientTick = server.LastTick() + 1;
        const auto phase = (input.clientTick - 1) % 192;
        input.moveX = automatic ? (phase < 96 ? 1.f : -1.f) : axis;
        const bool autoJump = automatic && phase % 96 == 35;
        if (jump || autoJump) input.buttonMask = SagaEngine::Input::kButtonJump;
        jump = false;
        if (!client.Predict(input)) throw std::logic_error("Prediction tick rejected");
        if (dropNext || (autoJump && loseJumps)) ++drops;
        else if (!server.QueueMove(1, player, input)) throw std::logic_error("Server input rejected");
        dropNext = false;
        if (server.Step(input.clientTick, clock.FixedDelta()) != PhysicsTickResult::Advanced)
            throw std::logic_error("Server tick rejected");
        updates.push_back(server.Checkpoint(player).value());
        Deliver(static_cast<std::size_t>(delay));
    }
};

class PhysicsPredictionLabScenario final : public IScenario
{
public:
    static constexpr ScenarioDescriptor kDescriptor{
        "physics_prediction_lab", "Physics Prediction Lab", "Physics",
        "Compare local capsule prediction and server movement under delayed corrections and input loss."};
    const ScenarioDescriptor& GetDescriptor() const noexcept override { return kDescriptor; }
    void OnAttach(const ScenarioContext& ctx) override { m_view.metrics = ctx.metrics; }
    bool OnInit() override { Reset(); return true; }
    void OnShutdown() override { m_run.reset(); m_draw.Clear(); }
    void OnUpdate(float dt, uint64_t) override
    {
        if (m_run && !m_paused) Advance(m_run->clock.Advance(dt));
    }

    void OnPrepareRender(Scene::Camera& camera, Scene::RenderView& view, float aspect) override
    {
        if (!m_view.Prepare(camera, view, aspect, {0, 1.7f, 0}, {7.6f, 3.8f}) ||
            !m_run || !m_draw.BeginFrame(0, m_view.canvas)) return;
        const auto& run = *m_run;
        for (const auto& body : run.course)
            DrawCollider(m_draw, body.shape, body.position, body.rotation, {.color = PL::Solid, .filled = true});
        const auto capsule = CollisionShape::Capsule(.4f, .5f);
        const auto q = Quat::Identity();
        const auto authority = run.server.Character(run.player)->move.position;
        const auto local = run.client.Current().position;
        DrawCollider(m_draw, capsule, authority, q, {.color = PL::Gold, .filled = true});
        DrawCollider(m_draw, capsule, local, q, PL::Overlay(PL::Blue));
        m_draw.Text3D(authority + Vec3{0, 1, 0}, "SERVER", PL::Overlay(PL::Gold), 15, {-64, -18});
        m_draw.Text3D(local + Vec3{0, 1, 0}, "LOCAL", PL::Overlay(PL::Blue), 15, {8, -18});
        if (m_showAck && !run.updates.empty())
        {
            const auto ack = run.confirmed.position;
            DrawCollider(m_draw, capsule, ack, q, PL::Overlay(PL::Sensor, 1));
            m_draw.Text3D(ack, "ACK", PL::Overlay(PL::Sensor), 14, {-14, 8});
        }
        view.debugDraw = m_draw.Seal();
    }

    void OnRenderDebugUI() override
    {
        m_view.Orbit();
        if (m_view.BeginPanel("Physics Prediction Lab"))
        {
            if (ImGui::Button("Reset")) Reset();
            ImGui::SameLine();
            ImGui::Checkbox("Pause", &m_paused);
            ImGui::SameLine();
            if (ImGui::Button("Step") && m_run) { m_paused = true; Advance(1); }
            if (!m_error.empty()) ImGui::TextWrapped("%s", m_error.c_str());
            if (m_run) Controls(*m_run);
            m_view.CameraControls();
        }
        ImGui::End();
    }

private:
    void Controls(PredictionRun& run)
    {
        ImGui::TextDisabled("64 Hz / simulated link");
        ImGui::SliderInt("Delay", &run.delay, 0, 64, "%d ticks");
        ImGui::Text("Update delay   %.1f ms", 1000.f * run.delay / 64);
        ImGui::Checkbox("Show last server ACK", &m_showAck);
        ImGui::Checkbox("Auto run", &run.automatic);
        if (run.automatic) ImGui::Checkbox("Drop automatic jumps", &run.loseJumps);
        else ImGui::SliderFloat("Move X", &run.axis, -1.f, 1.f);
        if (ImGui::Button("Jump")) run.jump = true;
        ImGui::SameLine();
        if (ImGui::Button("Drop next input")) run.dropNext = true;
        if (ImGui::Button("Deliver all updates")) run.Deliver(0);
        ImGui::Separator();
        ImGui::Text("Tick %llu   ACK %llu", static_cast<unsigned long long>(run.server.LastTick()),
                    static_cast<unsigned long long>(run.confirmed.tick));
        ImGui::Text("Pending %zu   Dropped %u", run.client.Pending(), run.drops);
        const auto server = run.server.Character(run.player)->move.position;
        ImGui::Text("Current error   %.3f m", (run.client.Current().position - server).Length());
        ImGui::Text("Corrections   %u", run.corrections);
        ImGui::Text("Last shift   %.3f m", run.lastCorrection.adjustment.Length());
        ImGui::Text("Last replay   %zu ticks", run.lastCorrection.replayed);
    }

    void Reset()
    {
        m_run.reset();
        m_error.clear();
        m_paused = false;
        try
        {
            RegisterPhysicsReplication();
            m_run = std::make_unique<PredictionRun>();
        }
        catch (const std::exception& e) { m_error = e.what(); }
    }

    void Advance(unsigned steps)
    {
        try { for (unsigned i = 0; i < steps; ++i) m_run->Tick(); }
        catch (const std::exception& e) { m_error = e.what(); m_run.reset(); }
    }

    PL::Viewport m_view;
    PL::DD::Recorder m_draw{512};
    std::unique_ptr<PredictionRun> m_run;
    std::string m_error;
    bool m_paused{}, m_showAck = true;
};
} // namespace
SAGA_SANDBOX_REGISTER_SCENARIO(PhysicsPredictionLabScenario);
} // namespace SagaSandbox
