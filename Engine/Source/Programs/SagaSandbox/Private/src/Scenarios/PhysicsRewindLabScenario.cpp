// SPDX-License-Identifier: MPL-2.0
#include "SagaSandbox/Core/ScenarioRegistry.h"
#include "PhysicsLabView.h"
#include "SagaEngine/ECS/Components/TransformComponent.h"
#include "SagaEngine/ServerAuthority/Simulation/PhysicsFireControl.h"
#include "SagaEngine/Input/Commands/InputCommandSerializer.h"
#include "SagaEngine/Simulation/SimulationTick.h"

#include <array>
#include "SagaEngine/Math/MathConstants.h"
#include "SagaEngine/Math/DeterministicMath.h"
#include <memory>
#include <stdexcept>
#include <string>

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

struct RewindRun
{
    static constexpr unsigned Window = 33;
    struct Pose { Vec3 target, cover; };
    SagaEngine::ECS::WorldState world;
    PhysicsAuthority server{world, {.capacity = 8, .gravity = 0, .tickRateHz = 64}};
    SagaEngine::Simulation::SimulationTick clock{64};
    const CollisionShape muzzle = CollisionShape::Box(.18f, .18f, .18f);
    const CollisionShape sphere = CollisionShape::Sphere(.32f);
    const CollisionShape shutter = CollisionShape::Box(.14f, .58f, .45f);
    const Vec3 start{-3.7f, 0, 0};
    PhysicsBinding player, target, cover;
    std::array<Pose, Window> poses{}; // Drawing only. The server owns collision history.
    bool withCover;
    int delay = 12;
    HistoricalRayResult live, past;
    std::unique_ptr<PhysicsFireControl> fire;
    FireResult lastShot;
    SagaEngine::Input::InputCommandSerializer::WireBuffer packet{};
    std::uint32_t sequence{}, fired{}, blocked{}, cooldown{}, duplicates{};
    bool automatic{}, retry{};

    explicit RewindRun(bool enabled) : withCover(enabled)
    {
        if (!server.ConfigureRayHistory(Window, 8)) throw std::logic_error("History unavailable");
        player = Spawn(start, muzzle, 7);
        fire = std::make_unique<PhysicsFireControl>(server, 7, player,
            FirePolicy{.range = 9, .intervalTicks = 8, .maxRewindTicks = Window - 1,
                       .maxInputAgeTicks = Window - 1});
        target = Spawn({3.7f, 0, 0}, sphere);
        if (withCover) cover = Spawn({}, shutter);
        for (unsigned i = 0; i < Window; ++i) Step();
        Compare();
    }

    PhysicsBinding Spawn(Vec3 position, CollisionShape shape, ClientId owner = 0)
    {
        const auto entity = world.CreateEntity();
        world.AddComponent<SagaEngine::ECS::TransformComponent>(entity).transform.position = position;
        RigidBodyDesc desc;
        desc.type = owner ? BodyType::Dynamic : BodyType::Kinematic;
        desc.shape = shape;
        return server.Attach(entity, desc, owner).value();
    }

    void Step()
    {
        const auto tick = server.LastTick() + 1;
        const auto q = Quat::Identity();
        const float t = float(tick % 256) / 64.f;
        const float phase = SagaEngine::Math::kPi * t;
        if (!server.SetTarget(target, {3.7f, 1.45f * SagaEngine::Math::Deterministic::Sin(phase), 0}, q) ||
            (withCover && !server.SetTarget(cover, {0, 1.35f * SagaEngine::Math::Deterministic::Cos(1.5f * phase), 0}, q)) ||
            server.Step(tick, 1. / 64) != PhysicsTickResult::Advanced)
            throw std::logic_error("Rewind step failed");
        auto& pose = poses[tick % Window];
        pose.target = server.State(target).value().position;
        if (withCover) pose.cover = server.State(cover).value().position;
        // The lab uses a tracking sight. The input packet only carries a trigger.
        if (!fire->RecordAim(pose.target - start)) throw std::logic_error("Aim sample rejected");
        if (automatic) Shoot();
    }

    std::uint64_t Seen() const { return server.LastTick() - static_cast<unsigned>(delay); }

    FireResult Deliver()
    {
        using Codec = SagaEngine::Input::InputCommandSerializer;
        SagaEngine::Input::InputCommand decoded{};
        if (Codec::Deserialize(packet, decoded) != Codec::DeserializeResult::Ok)
            return {FireDecision::InvalidInput};
        const auto result = fire->Submit(7, decoded, static_cast<unsigned>(delay));
        if (result.Fired())
        {
            ++fired;
            if (withCover && result.ray.target == cover) ++blocked;
            lastShot = result;
        }
        if (result.decision == FireDecision::Cooldown) ++cooldown;
        if (result.decision == FireDecision::StaleSequence) ++duplicates;
        return result;
    }

    void Shoot()
    {
        namespace Input = SagaEngine::Input;
        if (++sequence == 0) ++sequence;
        auto cmd = Input::MakeInputCommand(sequence, static_cast<std::uint32_t>(server.LastTick()), 0);
        Input::SetButton(cmd, Input::kButtonFire, true);
        packet = Input::InputCommandSerializer::Serialize(cmd);
        Deliver();
        if (retry) Deliver();
    }

    void Compare()
    {
        const auto aim = poses[Seen() % Window].target - start;
        past = server.RaycastAt(7, player, Seen(), aim, 9);
        live = server.RaycastAt(7, player, server.LastTick(), aim, 9);
    }

    const char* Label(const HistoricalRayResult& hit) const
    {
        if (hit.status == HistoricalRayStatus::Miss) return "MISS";
        if (hit.status != HistoricalRayStatus::Hit) return "UNAVAILABLE";
        return hit.target == target ? "TARGET" : "COVER";
    }
};

class PhysicsRewindLabScenario final : public IScenario
{
public:
    static constexpr ScenarioDescriptor kDescriptor{
        "physics_rewind_lab", "Physics Rewind Lab", "Physics",
        "Aim at the last observed pose. Compare the same ray at two server ticks."};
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
        if (!m_view.Prepare(camera, view, aspect, {}, {5.8f, 5.2f}) ||
            !m_run || !m_draw.BeginFrame(0, m_view.canvas)) return;
        Lane(2.4f, m_run->server.LastTick(), m_run->live, "NOW");
        Lane(-2.4f, m_run->Seen(), m_run->past, "REWIND");
        view.debugDraw = m_draw.Seal();
    }

    void OnRenderDebugUI() override
    {
        m_view.Orbit();
        if (m_view.BeginPanel("Physics Rewind Lab"))
        {
            if (ImGui::Button("Reset")) Reset();
            ImGui::SameLine();
            ImGui::Checkbox("Pause", &m_paused);
            ImGui::SameLine();
            if (ImGui::Button("Step") && m_run) { m_paused = true; Advance(1); }
            if (ImGui::Checkbox("Moving cover", &m_cover)) Reset();
            if (m_run)
            {
                auto& r = *m_run;
                if (ImGui::SliderInt("Delay", &r.delay, 0, 32, "%d ticks")) r.Compare();
                ImGui::Text("64 Hz   /   %.1f ms", 1000.f * r.delay / 64);
                ImGui::Separator();
                ImGui::Text("Now      %llu   %s", static_cast<unsigned long long>(r.server.LastTick()),
                            r.Label(r.live));
                ImGui::Text("Rewind   %llu   %s", static_cast<unsigned long long>(r.Seen()),
                            r.Label(r.past));
                ImGui::Separator();
                if (ImGui::Button("Fire")) r.Shoot();
                ImGui::SameLine();
                ImGui::Checkbox("Hold fire", &r.automatic);
                ImGui::Checkbox("Resend each packet", &r.retry);
                ImGui::TextDisabled("8 tick cooldown / 8 shots per s");
                ImGui::Text("Fired %u   Cover %u", r.fired, r.blocked);
                ImGui::Text("Cooldown %u   Duplicates %u", r.cooldown, r.duplicates);
                if (r.lastShot.Fired())
                    ImGui::Text("Last shot %llu   %s",
                        static_cast<unsigned long long>(r.lastShot.viewTick), r.Label(r.lastShot.ray));
                ImGui::TextWrapped("Both rays aim at the gold target as seen on the earlier tick. "
                                   "The shutter can intercept either ray.");
            }
            else ImGui::TextWrapped("%s", m_error.c_str());
            m_view.CameraControls();
        }
        ImGui::End();
    }

private:
    void Lane(float y, std::uint64_t tick, const HistoricalRayResult& hit, const char* title)
    {
        const auto& r = *m_run;
        const auto& pose = r.poses[tick % RewindRun::Window];
        const auto q = Quat::Identity();
        const Vec3 offset{0, y, 0};
        DrawCollider(m_draw, r.muzzle, r.start + offset, q, {.color = PL::Blue, .filled = true});
        DrawCollider(m_draw, r.sphere, pose.target + offset, q, {.color = PL::Gold, .filled = true});
        if (r.withCover)
            DrawCollider(m_draw, r.shutter, pose.cover + offset, q, {.color = PL::Solid, .filled = true});
        const auto color = hit.status == HistoricalRayStatus::Hit && hit.target == r.target
            ? PL::Sensor : PL::Red;
        const auto aim = r.poses[r.Seen() % RewindRun::Window].target - r.start;
        const auto end = hit.status == HistoricalRayStatus::Hit ? hit.point :
            r.start + aim.TryNormalize().value() * 9.f;
        m_draw.Line(r.start + offset, end + offset, PL::Overlay(color, 2));
        if (hit.status == HistoricalRayStatus::Hit)
            DrawContactPoint(m_draw, end + offset, hit.normal, .35f, PL::Overlay(color, 2));
        m_draw.Text3D({-3.9f, y + 1.35f, 0}, title, PL::Overlay(PL::Blue), 16);
        m_draw.Text3D({-3.9f, y - 1.35f, 0}, r.Label(hit), PL::Overlay(color), 15);
    }

    void Reset()
    {
        m_run.reset();
        m_error.clear();
        m_paused = false;
        try
        {
            RegisterPhysicsReplication();
            m_run = std::make_unique<RewindRun>(m_cover);
        }
        catch (const std::exception& e) { m_error = e.what(); }
    }

    void Advance(unsigned steps)
    {
        try
        {
            for (unsigned i = 0; i < steps; ++i) m_run->Step();
            m_run->Compare();
        }
        catch (const std::exception& e) { m_error = e.what(); m_run.reset(); }
    }
    PL::Viewport m_view;
    PL::DD::Recorder m_draw{512};
    std::unique_ptr<RewindRun> m_run;
    std::string m_error;
    bool m_paused{}, m_cover{true};
};
} // namespace
SAGA_SANDBOX_REGISTER_SCENARIO(PhysicsRewindLabScenario);
} // namespace SagaSandbox
