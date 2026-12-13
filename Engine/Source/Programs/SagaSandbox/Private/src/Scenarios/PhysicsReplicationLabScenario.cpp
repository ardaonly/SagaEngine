// SPDX-License-Identifier: MPL-2.0
// The viewer needs the versioned ECS image path in ReplicationManager.
#if __has_include("SagaEngine/Replication/EcsSnapshotCodec.h")
#include "SagaSandbox/Core/ScenarioRegistry.h"
#include "SagaEngine/ECS/Components/TransformComponent.h"
#include "SagaEngine/Replication/ReplicationManager.h"
#include "SagaEngine/ServerAuthority/Simulation/PhysicsAuthority.h"
#include "SagaEngine/ServerAuthority/Simulation/PhysicsReplicaView.h"
#include "SagaEngine/Simulation/SimulationTick.h"

#include <imgui.h>
#include <algorithm>
#include <memory>
#include <stdexcept>
#include <string>

namespace SagaSandbox
{
namespace
{
using namespace SagaEngine::Physics;
using namespace SagaEngine::ServerAuthority::Simulation;
namespace ECS = SagaEngine::ECS;
namespace Net = SagaEngine::Replication;
using SagaEngine::Client::Replication::ApplyOutcome;
using SagaEngine::Math::Quat;

struct Viewer
{
    PhysicsReplicaView replica;
    std::vector<std::uint8_t> first;
    unsigned packets{}, bytes{};
    bool joined{};
};

struct ReplicationRun
{
    ECS::WorldState world;
    PhysicsAuthority sim{world, {.capacity = 8, .gravity = 0, .tickRateHz = 64}};
    Net::Interest::InterestManager interest{{.viewRadius = 12, .cullRadius = 16}};
    Net::ReplicationManager manager;
    SagaEngine::Simulation::SimulationTick clock{64};
    PhysicsBinding actor, crate;
    ECS::EntityHandle observer;
    Viewer a, b;
    bool away{}, deleted{}, rejected{}, automatic{true};
    const char* event = "Client A pushes the crate";

    ReplicationRun()
    {
        manager.Initialize(2);
        manager.SetWorldState(&world);
        manager.SetInterestManager(&interest);
        manager.SetReplicationFrequency(64);
        RigidBodyDesc body;
        body.restitution = body.friction = body.linearDamping = 0;
        body.fixedRotation = true;
        actor = sim.Attach(Entity(-2), body, 1).value();
        body.shape = CollisionShape::Box(.5f, .5f, .5f);
        crate = sim.Attach(Entity(0), body).value();
        observer = Entity(2);
        if (!sim.SetReplicated(actor, true) || !sim.SetReplicated(crate, true))
            throw std::logic_error("Could not publish the bodies");
        Join(a, 1, actor.entity);
    }

    ECS::EntityHandle Entity(float x)
    {
        const auto entity = world.CreateEntity();
        world.AddComponent<ECS::TransformComponent>(entity).transform.position.x = x;
        manager.RegisterEcsEntity(entity);
        return entity;
    }

    void Join(Viewer& viewer, ClientId client, ECS::EntityHandle target)
    {
        if (viewer.joined) return;
        manager.AddClient(client);
        interest.BindObserver(client, target.id);
        if (!manager.BeginEcsReplication(client, target))
            throw std::logic_error("Observer registration failed");
        viewer.joined = true;
    }

    void MoveObserver(bool far)
    {
        away = far;
        world.GetComponent<ECS::TransformComponent>(observer)->transform.position.x = far ? 80.f : 2.f;
        world.MarkModified<ECS::TransformComponent>(observer);
        event = far ? "B leaves the interest radius" : "B receives the current crate";
    }

    void DeleteCrate()
    {
        if (deleted) return;
        if (!sim.Detach(crate)) throw std::logic_error("Detach failed");
        manager.UnregisterEntity(crate.entity.id);
        interest.RemoveEntity(crate.entity.id);
        if (!world.DestroyEntity(crate.entity)) throw std::logic_error("Despawn failed");
        deleted = true;
        event = "Crate removed on the server";
    }

    void Send(Viewer& viewer, ClientId client)
    {
        if (!viewer.joined) return;
        // Synchronous packet handoff for single-stepping. Only bytes cross worlds.
        manager.SendZoneUpdates(client, [&](const std::uint8_t* data, std::size_t size) {
            if (viewer.replica.Receive({data, size}) != ApplyOutcome::Ok)
                throw std::logic_error("Client rejected a snapshot");
            if (viewer.first.empty()) viewer.first.assign(data, data + size);
            ++viewer.packets;
            viewer.bytes += static_cast<unsigned>(size);
            return true;
        });
    }

    void Replay()
    {
        if (a.first.empty()) return;
        rejected = a.replica.Receive(a.first) == ApplyOutcome::DroppedOld;
        event = rejected ? "Old snapshot rejected" : "No newer packet yet";
    }

    void Tick()
    {
        const auto tick = sim.LastTick() + 1;
        if (automatic)
        {
            if (tick <= 36)
            {
                InputCommand input;
                input.sequence = input.clientTick = tick;
                input.moveX = .65f;
                if (!sim.QueueMove(1, actor, input)) throw std::logic_error("Input rejected");
            }
            if (tick == 54)
            {
                sim.Sleep(crate);
                event = "Server puts the crate to sleep";
            }
            if (tick == 96)
            {
                Join(b, 2, observer);
                event = "B joins while the crate is asleep";
            }
            if (tick == 144)
            {
                sim.Impulse(crate, {2, 0, 0});
                event = "Server impulse wakes the crate";
            }
            if (tick == 192) MoveObserver(true);
            if (tick == 224)
            {
                sim.Teleport(crate, {-4, 0, 0}, Quat::Identity());
                sim.Sleep(crate);
                event = "Server teleports the crate outside B's view";
            }
            if (tick == 272) MoveObserver(false);
            if (tick == 340) DeleteCrate();
            if (tick == 360)
            {
                Replay();
                automatic = false;
            }
        }
        if (sim.Step(tick, clock.FixedDelta()) != PhysicsTickResult::Advanced)
            throw std::logic_error("Physics clock mismatch");
        manager.GatherZoneUpdates(static_cast<float>(clock.FixedDelta()), tick);
        Send(a, 1);
        Send(b, 2);
    }

    void Row(const char* name, const ECS::WorldState& view, const Viewer* client) const
    {
        const auto id = crate.entity.id;
        const auto* motion = view.GetComponent<ReplicatedMotion>(id);
        const auto* pose = view.GetComponent<ECS::TransformComponent>(id);
        const auto* player = view.GetComponent<ECS::TransformComponent>(actor.entity.id);
        const bool visible = motion && pose && view.HasComponent<ReplicatedBody>(id);
        ImGui::Text("%s", name);
        ImGui::SameLine(115);
        if (visible)
            ImGui::Text("x %6.2f    vx %5.2f    %s    teleport %u", pose->transform.position.x,
                        motion->linear.x, motion->asleep ? "asleep" : "awake", motion->teleportSerial);
        else if (client && !client->joined) ImGui::TextDisabled("Waiting for join");
        else ImGui::TextDisabled(view.IsAlive(id) ? "Outside interest radius" : "No crate");
        if (client)
        {
            ImGui::SameLine(506);
            ImGui::TextDisabled("%llu | %u packets | %u B",
                static_cast<unsigned long long>(client->replica.LastTick()), client->packets, client->bytes);
        }
        const auto p = ImGui::GetCursorScreenPos();
        const float w = std::max(1.f, ImGui::GetContentRegionAvail().x);
        auto* draw = ImGui::GetWindowDrawList();
        draw->AddRectFilled(p, {p.x + w, p.y + 56}, IM_COL32(19, 28, 42, 255), 5);
        draw->PushClipRect(p, {p.x + w, p.y + 56}, true);
        const float scale = w / 20.f;
        const float r = std::min(22.f, .5f * scale);
        const auto project = [&](float x) { return ImVec2{p.x + w * .5f + x * scale, p.y + 28}; };
        for (int x = -9; x <= 9; ++x)
        {
            const float at = project(float(x)).x;
            draw->AddLine({at, p.y + 47}, {at, p.y + 54}, IM_COL32(100, 119, 149, 175));
        }
        if (player)
            draw->AddCircleFilled(project(player->transform.position.x), r, IM_COL32(91, 171, 245, 255), 32);
        if (visible)
        {
            const auto c = project(pose->transform.position.x);
            draw->AddRectFilled({c.x - r, c.y - r}, {c.x + r, c.y + r},
                motion->asleep ? IM_COL32(157, 148, 213, 255) : IM_COL32(242, 176, 80, 255), 3);
        }
        draw->PopClipRect();
        ImGui::Dummy({w, 56});
    }
};

class PhysicsReplicationLabScenario final : public IScenario
{
public:
    static constexpr ScenarioDescriptor kDescriptor{
        "physics_replication_lab", "Physics Replication Lab", "Physics",
        "Inspect two ECS packet streams, a late join, visibility and stale snapshots."};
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
            m_run = std::make_unique<ReplicationRun>();
        }
        catch (const std::exception& e) { m_error = e.what(); }
    }

    void OnUpdate(float dt, uint64_t) override
    {
        if (!m_paused && m_run)
            Advance(m_run->clock.Advance(dt));
    }

    void Advance(unsigned steps)
    {
        try
        {
            for (unsigned i = 0; i < steps; ++i) m_run->Tick();
        }
        catch (const std::exception& e) { m_error = e.what(); m_run.reset(); }
    }

    void OnRenderDebugUI() override
    {
        ImGui::SetNextWindowSize({812, 455}, ImGuiCond_FirstUseEver);
        if (ImGui::Begin("Physics Replication Lab"))
        {
            if (ImGui::Button("Restart demo")) Reset();
            ImGui::SameLine();
            if (ImGui::Button(m_paused ? "Resume" : "Pause")) m_paused = !m_paused;
            ImGui::SameLine();
            ImGui::BeginDisabled(!m_paused || !m_run);
            if (ImGui::Button("Step") && m_run) Advance(1);
            ImGui::EndDisabled();
            if (m_run) Draw(*m_run);
            else ImGui::TextWrapped("%s", m_error.c_str());
        }
        ImGui::End();
    }

    void Draw(ReplicationRun& r)
    {
        ImGui::SameLine();
        ImGui::Text("64 Hz   tick %llu   |   %s", static_cast<unsigned long long>(r.sim.LastTick()), r.event);
        ImGui::TextDisabled("In-process packets   /   Blue actor   /   Orange awake   /   Purple asleep");
        r.Row("Server", r.world, nullptr);
        r.Row("Client A", r.a.replica.World(), &r.a);
        r.Row("Client B", r.b.replica.World(), &r.b);
        ImGui::Separator();
        if (r.deleted && !r.automatic && ImGui::Button("New manual session"))
        {
            Reset();
            if (m_run)
            {
                m_run->automatic = false;
                m_run->event = "Manual session";
            }
            return;
        }
        if (r.automatic && ImGui::Button("Take control"))
        {
            r.automatic = false;
            r.event = "Manual session";
        }
        if (r.automatic) return;
        if (r.deleted) ImGui::SameLine();
        try
        {
            if (!r.b.joined)
            {
                if (ImGui::Button("Join B")) r.Join(r.b, 2, r.observer);
            }
            else if (ImGui::Button(r.away ? "Return B" : "Move B away")) r.MoveObserver(!r.away);
            ImGui::SameLine();
            if (ImGui::Button("Replay first packet")) r.Replay();
            if (r.deleted) return;
            ImGui::SameLine();
            if (ImGui::Button("Impulse")) r.sim.Impulse(r.crate, {2, 0, 0});
            ImGui::SameLine();
            if (ImGui::Button("Sleep")) r.sim.Sleep(r.crate);
            ImGui::SameLine();
            if (ImGui::Button("Teleport")) r.sim.Teleport(r.crate, {-4, 0, 0}, Quat::Identity());
            ImGui::SameLine();
            if (ImGui::Button("Delete")) r.DeleteCrate();
        }
        catch (const std::exception& e) { m_error = e.what(); m_run.reset(); }
    }

private:
    std::unique_ptr<ReplicationRun> m_run;
    bool m_paused{};
    std::string m_error;
};
} // namespace
SAGA_SANDBOX_REGISTER_SCENARIO(PhysicsReplicationLabScenario);
} // namespace SagaSandbox
#endif
