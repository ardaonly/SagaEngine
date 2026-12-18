// SPDX-License-Identifier: MPL-2.0
#if __has_include("SagaEngine/Replication/EcsSnapshotCodec.h")
#include "SagaSandbox/Core/ScenarioRegistry.h"
#include "SagaEngine/ECS/Components/TransformComponent.h"
#include "SagaEngine/Replication/ReplicationManager.h"
#include "SagaEngine/ServerAuthority/Simulation/PhysicsAuthority.h"
#include "SagaEngine/ServerAuthority/Simulation/PhysicsReplicaView.h"
#include "SagaEngine/Simulation/SimulationTick.h"

#include <imgui.h>
#include <algorithm>
#include <array>
#include <deque>
#include <memory>
#include <stdexcept>
#include <string>

namespace SagaSandbox
{
namespace
{
using namespace SagaEngine::Physics;
using namespace SagaEngine::ServerAuthority::Simulation;
using SagaEngine::Client::Replication::ApplyOutcome;
using SagaEngine::Math::Quat;
using SagaEngine::Math::Vec3;
namespace ECS = SagaEngine::ECS;
namespace Net = SagaEngine::Replication;
using Tick = std::uint64_t;

constexpr Tick kStop = 132;
constexpr Tick kRestore = 146;
constexpr float kSensorX = -1.4f;

const char* Mode(PoseMode mode)
{
    switch (mode)
    {
        case PoseMode::Interpolated: return "blend";
        case PoseMode::Extrapolated: return "predict";
        case PoseMode::Capped: return "capped";
        default: return "hold";
    }
}

struct Link
{
    Link(ClientId client, int ticks) : id(client), delay(ticks) {}
    ClientId id;
    int delay;
    PhysicsReplicaView view;
    std::deque<std::pair<Tick, std::vector<std::uint8_t>>> queue;
    Tick sent{}, advertised{}, blockUntil{}, repairDue{}, converged{};
    unsigned lost{}, requests{};
    std::array<std::size_t, 64> recentBytes{};
    std::size_t totalBytes{}, bytesPerSecond{}, packets{};
    float error{}, peak{}, correction{}, peakCorrection{};
    std::optional<PresentedPose> crate, door;
};

struct NetworkRun
{
    ECS::WorldState world;
    PhysicsAuthority sim{world, {.capacity = 12, .gravity = 0, .tickRateHz = 64}};
    Net::Interest::InterestManager interest;
    Net::ReplicationManager manager;
    SagaEngine::Simulation::SimulationTick clock{64};
    Link a{1, 2}, b{2, 5};
    PhysicsBinding box, sensor, gate;
    float lift{};
    unsigned opens{};
    bool disrupted{true}, manual{};

    bool budgetB{};

    NetworkRun(bool budget, bool nearby)
        : interest({.cullRadius = nearby ? 5.f : 150.f, .useSpatialIndex = nearby}),
          budgetB(budget)
    {
        manager.Initialize(2);
        manager.SetWorldState(&world);
        manager.SetInterestManager(&interest);
        manager.SetReplicationFrequency(64);
        RigidBodyDesc d;
        d.fixedRotation = true;
        d.linearDamping = 0;
        d.shape = CollisionShape::Box(.42f, .42f, .42f);
        box = Spawn(-4, d);
        d.type = BodyType::Static;
        d.isTrigger = true;
        d.shape = CollisionShape::Box(.08f, .6f, 1);
        sensor = Spawn(kSensorX, d);
        d.isTrigger = false;
        d.type = BodyType::Kinematic;
        d.shape = CollisionShape::Box(.18f, .85f, 1);
        gate = Spawn(4, d);
        for (auto* link : {&a, &b})
        {
            manager.AddClient(link->id);
            interest.BindObserver(link->id, gate.entity.id);
            Begin(*link);
        }
        if (!sim.Impulse(box, {3, 0, 0})) throw std::logic_error("Push failed");
    }

    PhysicsBinding Spawn(float x, const RigidBodyDesc& desc)
    {
        const auto e = world.CreateEntity();
        world.AddComponent<ECS::TransformComponent>(e).transform.position.x = x;
        const auto body = sim.Attach(e, desc).value();
        if (!desc.isTrigger)
        {
            if (!sim.SetReplicated(body, true)) throw std::logic_error("Publish failed");
            manager.RegisterEcsEntity(e);
        }
        return body;
    }

    void Begin(Link& link)
    {
        if (!manager.BeginEcsReplication(link.id, gate.entity))
            throw std::logic_error("Could not start client view");
        // A new baseline resets the per-client policy, including on repair.
        if (budgetB && link.id == b.id &&
            !manager.SetPositionTolerance(link.id, ReplicatedMotion::kTypeId, .10f, 4))
            throw std::logic_error("Could not set B position tolerance");
    }

    void Pump(Link& link, Tick now)
    {
        if (link.repairDue && now >= link.repairDue)
        {
            Begin(link);
            link.repairDue = 0;
        }
        const bool outage = disrupted && link.id == 2 &&
            ((now >= 36 && now < 44) || (now >= 102 && now < kRestore));
        const bool drop = outage || now < link.blockUntil;
        // Count serialized snapshots before simulated loss, including retries.
        auto& slot = link.recentBytes[now % link.recentBytes.size()];
        link.bytesPerSecond -= slot;
        slot = 0;
        manager.SendZoneUpdates(link.id, [&](const std::uint8_t* bytes, std::size_t n) {
            slot += n;
            link.bytesPerSecond += n;
            link.totalBytes += n;
            ++link.packets;
            link.sent = now;
            if (drop) ++link.lost;
            else
            {
                const Tick due = now + static_cast<Tick>(link.delay);
                link.queue.emplace_back(due, std::vector<std::uint8_t>(bytes, bytes + n));
            }
            return true; // Loss after enqueue must not roll the server baseline back.
        });

        // Ordered data channel with independent latency per viewer. Simulate a
        // periodic heartbeat even if the last state change was dropped.
        while (!link.queue.empty() && link.queue.front().first <= now)
        {
            const auto outcome = link.view.Receive(link.queue.front().second);
            link.queue.pop_front();
            if (outcome != ApplyOutcome::DroppedOld && outcome != ApplyOutcome::DroppedDuplicate &&
                outcome != ApplyOutcome::Ok && outcome != ApplyOutcome::MissingBaseline)
                throw std::logic_error("Invalid snapshot");
        }
        if (!drop && now % 8 == 0) link.advertised = link.sent;
        if (link.view.PollResync(now, link.advertised))
        {
            ++link.requests;
            if (!drop) link.repairDue = now + static_cast<Tick>(link.delay) + 1;
        }
    }

    void Step()
    {
        const auto now = sim.LastTick() + 1;
        if (opens && lift < 2)
        {
            lift = std::min(2.f, lift + 1.f / 32);
            if (!sim.SetTarget(gate, {4, lift, 0}, Quat::Identity()))
                throw std::logic_error("Door target failed");
        }
        if (now == kStop) sim.Sleep(box);
        if (sim.Step(now, 1. / 64) != PhysicsTickResult::Advanced)
            throw std::logic_error("Simulation clock mismatch");
        for (const auto& e : sim.Contacts())
        {
            if (e.contact.phase != ContactPhase::Enter || !e.contact.IsTrigger()) continue;
            if (!opens && ((e.a == box && e.b == sensor) || (e.b == box && e.a == sensor)))
                ++opens;
        }
        manager.GatherZoneUpdates(1.f / 64, now);
        Pump(a, now);
        Pump(b, now);
    }

    void Present(Link& link, double now)
    {
        link.crate = link.view.Sample(box.entity.id, now);
        link.door = link.view.Sample(gate.entity.id, now);
        if (!link.crate || !link.door) return;
        link.error = std::max(
            link.crate->transform.position.DistanceTo(sim.State(box)->position),
            link.door->transform.position.DistanceTo(sim.State(gate)->position));
        link.correction = std::max(link.crate->correction, link.door->correction);
        link.peak = std::max(link.peak, link.error);
        link.peakCorrection = std::max(link.peakCorrection, link.correction);
        if (!manual && !link.converged && sim.LastTick() >= kRestore &&
            link.view.LastTick() >= kStop && link.error < .0001f)
            link.converged = sim.LastTick();
    }

    void Update(double elapsed)
    {
        const auto count = clock.Advance(elapsed);
        for (unsigned i = 0; i < count; ++i) Step();
        const auto now = static_cast<double>(sim.LastTick()) + clock.Alpha();
        Present(a, now);
        Present(b, now);
    }

    void Lane(const char* label, const Link* link) const
    {
        const auto serverBox = sim.State(box)->position;
        const auto serverDoor = sim.State(gate)->position;
        const bool ready = !link || (link->crate && link->door);
        ImGui::TextUnformatted(label);
        ImGui::SameLine(100);
        if (!link)
            ImGui::Text("Authority   |   box #%u   x %.3f   |   door y %.3f   |   opens %u",
                        box.entity.id, serverBox.x, serverDoor.y, opens);
        else if (ready)
            ImGui::Text("tick %llu   %s   |   error %.3f m   peak %.3f m   |   correction %.3f m",
                static_cast<unsigned long long>(link->view.LastTick()), Mode(link->crate->mode),
                link->error, link->peak, link->correction);
        else if (link->door) ImGui::TextDisabled("Door received   |   no crate in this snapshot");
        else ImGui::TextDisabled("Waiting for first snapshot");

        const float w = std::max(1.f, ImGui::GetContentRegionAvail().x);
        const auto p = ImGui::GetCursorScreenPos();
        auto* draw = ImGui::GetWindowDrawList();
        draw->AddRectFilled(p, {p.x + w, p.y + 94}, IM_COL32(16, 26, 41, 255), 5);
        draw->PushClipRect(p, {p.x + w, p.y + 94}, true);
        const auto x = [&](float value) { return p.x + (.5f + value / 12.f) * w; };
        const float base = p.y + 76;
        draw->AddLine({p.x, base}, {p.x + w, base}, IM_COL32(98, 119, 149, 255));
        draw->AddRectFilled({x(kSensorX) - 3, base - 36}, {x(kSensorX) + 3, base},
                            IM_COL32(102, 223, 178, 160));
        const auto bodies = [&](const Vec3* crate, Vec3 door, bool ghost) {
            const auto rect = [&](float left, float bottom, float width, float height, ImU32 color) {
                const ImVec2 lo{left - width, bottom - height}, hi{left + width, bottom};
                if (ghost) draw->AddRect(lo, hi, IM_COL32(203, 217, 237, 200), 2, 0, 2);
                else draw->AddRectFilled(lo, hi, color, 2);
            };
            if (crate) rect(x(crate->x), base, 12, 24, IM_COL32(244, 173, 66, 255));
            rect(x(door.x), base - door.y * 18, 7, 34, IM_COL32(91, 168, 244, 255));
        };
        if (link && link->door)
            bodies(link->crate ? &link->crate->transform.position : nullptr,
                   link->door->transform.position, false);
        bodies(&serverBox, serverDoor, link != nullptr);
        draw->PopClipRect();
        ImGui::Dummy({w, 94});
        if (link)
        {
            ImGui::Text("Last 64 ticks %zu B   |   sent %zu B in %zu snapshots",
                        link->bytesPerSecond, link->totalBytes, link->packets);
            ImGui::TextDisabled("Lost %u   |   resync requests %u   |   peak correction %.3f m",
                                link->lost, link->requests, link->peakCorrection);
            if (!manual && link->converged)
            {
                ImGui::SameLine();
                ImGui::Text(" |   settled %.1f ms after restore",
                    static_cast<double>(link->converged - kRestore) * 1000 / 64);
            }
        }
    }
};

class PhysicsNetworkLabScenario final : public IScenario
{
public:
    static constexpr ScenarioDescriptor kDescriptor{
        "physics_network_lab", "Physics Network Lab", "Physics",
        "Compare two delayed views of an authoritative crate and a triggered door under packet loss."};
    const ScenarioDescriptor& GetDescriptor() const noexcept override { return kDescriptor; }
    bool OnInit() override { Reset(); return true; }
    void OnShutdown() override { m_run.reset(); }

    void Reset()
    {
        m_run.reset();
        m_paused = false;
        try
        {
            RegisterPhysicsReplication();
            m_run = std::make_unique<NetworkRun>(m_budgetB, m_nearby);
            m_run->disrupted = m_loss;
        }
        catch (const std::exception& e) { m_error = e.what(); }
    }

    void OnUpdate(float dt, uint64_t) override
    {
        if (!m_run || m_paused) return;
        try { m_run->Update(dt); }
        catch (const std::exception& e) { m_error = e.what(); m_run.reset(); }
    }

    void OnRenderDebugUI() override
    {
        ImGui::SetNextWindowSize({880, 700}, ImGuiCond_FirstUseEver);
        if (ImGui::Begin("Physics Network Lab"))
        {
            if (ImGui::Button("Replay")) Reset();
            ImGui::SameLine();
            if (ImGui::Button(m_paused ? "Resume" : "Pause")) m_paused = !m_paused;
            ImGui::SameLine();
            if (ImGui::Checkbox("Packet loss on B", &m_loss)) Reset();
            if (ImGui::Checkbox("5 m around door", &m_nearby)) Reset();
            ImGui::SameLine();
            if (ImGui::Checkbox("B position tolerance (10 cm, up to 4 ticks)", &m_budgetB)) Reset();
            if (m_run) Draw(*m_run);
            else ImGui::TextWrapped("%s", m_error.c_str());
        }
        ImGui::End();
    }

private:
    void Draw(NetworkRun& run)
    {
        ImGui::SameLine();
        const auto tick = run.sim.LastTick();
        ImGui::Text("64 Hz   |   tick %llu   |   %s", static_cast<unsigned long long>(tick),
            run.disrupted && ((tick >= 36 && tick < 44) || (tick >= 102 && tick < kRestore))
                ? "B offline" : "Connected");
        ImGui::TextDisabled("Snapshot bytes before loss    /    Outline: server    /    Green: sensor    /    Blue: door");
        run.Lane("Server", nullptr);
        run.Lane("A", &run.a);
        run.Lane("B", &run.b);
        ImGui::Separator();
        ImGui::SetNextItemWidth(180);
        ImGui::SliderInt("A delay (ticks)", &run.a.delay, 0, 12);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(180);
        ImGui::SliderInt("B delay (ticks)", &run.b.delay, 0, 12);
        if (ImGui::Button("Drop B for 0.5 s"))
        {
            run.b.blockUntil = tick + 33;
            run.manual = true;
        }
        ImGui::SameLine();
        if (ImGui::Button("Push"))
        {
            run.sim.Impulse(run.box, {2, 0, 0});
            run.manual = true;
        }
        ImGui::SameLine();
        if (ImGui::Button("Sleep"))
        {
            run.sim.Sleep(run.box);
            run.manual = true;
        }
        ImGui::SameLine();
        if (ImGui::Button("Teleport"))
        {
            run.sim.Teleport(run.box, {-4, 0, 0}, Quat::Identity());
            run.manual = true;
        }
    }
    std::unique_ptr<NetworkRun> m_run;
    bool m_paused{}, m_loss{true}, m_budgetB{}, m_nearby{};
    std::string m_error;
};
} // namespace
SAGA_SANDBOX_REGISTER_SCENARIO(PhysicsNetworkLabScenario);
} // namespace SagaSandbox
#endif
