// SPDX-License-Identifier: MPL-2.0
/// @file NetworkReplicationScenario.cpp
/// @brief In-process server+client replication scenario over loopback.
///
/// API contract fixes applied (2026-04-07):
///
///   SimulationTick:
///     - Constructor: SimulationTick(uint32_t fixedHz) — no config struct
///     - No SetWorldState()  — SimulationTick is a pure time accumulator
///     - Tick()  → Advance(double wallDeltaSeconds)
///     - GetTickCount() → CurrentTick()
///
///   WorldState:
///     - GetAllEntities() → GetAliveEntities()
///     - world.Query({}) → m_serverWorld->GetAliveEntities()

#include "NetworkReplicationScenario.h"
#include "SagaEngine/Core/Platform/ProcessPaths.h"
#include "SagaSandbox/Core/ScenarioRegistry.h"

#include <SagaEngine/Core/Log/Log.h>
#include <SagaEngine/Simulation/Authority.h>
#include <SagaEngine/ECS/ComponentRegistry.h>
#include <SagaEngine/ECS/ComponentSerializerRegistry.h>
#include <SagaEngine/Input/Commands/InputCommand.h>

#include <imgui.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>

namespace SagaSandbox
{

SAGA_SANDBOX_REGISTER_SCENARIO(NetworkReplicationScenario);

using namespace SagaEngine;
using namespace SagaEngine::Networking;
using namespace SagaEngine::Replication;
using namespace SagaEngine::Replication::Interest;
using SagaEngine::Input::ServerInputProcessor;
using SagaEngine::Input::InputValidationConfig;

static constexpr uint32_t kSimulationHz = 30;
static constexpr const char* kTag = "NetworkReplication";

// ─── Sandbox network component ────────────────────────────────────────────────
//
// SbNetPosition lives in [2001, 2099] — the Network scenario component range.
// Declared in anonymous namespace to avoid ODR collision if other TUs include
// this header through a transitive path.
//
struct SbNetPosition { float x = 0.f, y = 0.f; };

/// Stable ID for SbNetPosition. Must not collide with any engine component ID.
static constexpr SagaEngine::ECS::ComponentTypeId kIdSbNetPosition = 2001u;

// ─── Registration helper ──────────────────────────────────────────────────────

static void RegisterNetworkComponents()
{
    using CR  = SagaEngine::ECS::ComponentRegistry;
    using CSR = SagaEngine::ECS::ComponentSerializerRegistry;

    if (!CR::Instance().IsRegistered<SbNetPosition>())
    {
        CR::Instance().Register<SbNetPosition>(kIdSbNetPosition, "SbNetPosition");

        CSR::Instance().Register<SbNetPosition>(
            kIdSbNetPosition,
            "SbNetPosition",
            [](const SbNetPosition& d, void* buf, size_t sz) -> size_t {
                if (sz < sizeof(SbNetPosition)) return 0;
                std::memcpy(buf, &d, sizeof(SbNetPosition));
                return sizeof(SbNetPosition);
            },
            [](SbNetPosition& d, const void* buf, size_t sz) -> size_t {
                if (sz < sizeof(SbNetPosition)) return 0;
                std::memcpy(&d, buf, sizeof(SbNetPosition));
                return sizeof(SbNetPosition);
            },
            []() -> size_t { return sizeof(SbNetPosition); }
        );
    }
}

// ─── Lifecycle ────────────────────────────────────────────────────────────────

bool NetworkReplicationScenario::OnInit()
{
    LOG_INFO(kTag, "Initialising network replication scenario…");

    // ── Register components ───────────────────────────────────────────────────
    //
    // Must happen before any WorldState::AddComponent call.

    RegisterNetworkComponents();

    // ── Server world ──────────────────────────────────────────────────────────

    m_serverWorld = std::make_unique<Simulation::WorldState>();

    // SimulationTick takes a fixed Hz rate — not a config struct.
    // 30 Hz authoritative server tick rate.
    m_serverSimTick = std::make_unique<Simulation::SimulationTick>(kSimulationHz);

    // SimulationTick is a pure time accumulator. It does NOT own WorldState.
    // WorldState is driven externally each time Advance() returns ticks > 0.

    // ── Server input processor ────────────────────────────────────────────────

    m_stats = {};
    m_replay = {};
    m_replayStatus = Input::ReplayResult::Ok;
    m_loop = m_jump = false;
    m_showTrace = false;
    m_debugger.Reset();
    std::error_code error;
    m_replayFile = std::filesystem::temp_directory_path(error);
    if (!error) m_replayFile /= "SagaSandbox.sagainput";
    else m_replayFile.clear();
    m_commands.Reset();
    m_actions = Input::InputActionSet{};
    const auto axis = Input::ParseAxisBinding(Input::ActionValueType::Axis2D, "Gamepad", "LeftStick", "", {0.f});
    if (!axis || !m_actions.BindAxis("Move", Input::ActionValueType::Axis2D, *axis) ||
        !m_actions.Bind("Jump", Input::GamepadButton::South) ||
        !m_commands.Configure(m_actions, {"Move", "", {{"Jump", Input::kButtonJump}}})) return false;
    InputValidationConfig valCfg;
    m_serverInputProcessor = std::make_unique<ServerInputProcessor>(valCfg);
    m_handler = std::make_unique<Input::InputPacketHandler>(*m_serverInputProcessor);

    for (uint32_t i = 0; i < m_simulatedClients; ++i)
        m_serverInputProcessor->AddClient(i + 1);

    // ── Replication manager ───────────────────────────────────────────────────

    m_replicationManager = std::make_unique<ReplicationManager>();
    m_replicationManager->Initialize(m_simulatedClients + 1);
    m_replicationManager->SetWorldState(m_serverWorld.get());
    m_replicationManager->SetReplicationFrequency(20.f);

    for (uint32_t i = 0; i < m_simulatedClients; ++i)
        m_replicationManager->AddClient(static_cast<ClientId>(i + 1));

    // ── Spawn server entities ─────────────────────────────────────────────────

    for (uint32_t i = 0; i < 16; ++i)
    {
        const auto entity = m_serverWorld->CreateEntity();
        if (i == 0) m_player = entity.id;
        SbNetPosition pos{ static_cast<float>(i) * 5.f, 0.f };
        m_serverWorld->AddComponent<SbNetPosition>(entity.id, pos);
        m_replicationManager->RegisterEntityForReplication(entity.id);
    }

    // ── ReliableChannels (loopback pair) ──────────────────────────────────────

    ReliableChannelConfig chanCfg;
    chanCfg.windowSize         = 64;
    chanCfg.maxRetransmissions = 3;
    chanCfg.rttTimeoutMs       = 50;

    m_serverChannel = std::make_unique<ReliableChannel>(static_cast<ConnectionId>(1));
    m_serverChannel->Initialize(chanCfg);
    m_serverChannel->SetConnected(true);

    m_clientChannel = std::make_unique<ReliableChannel>(static_cast<ConnectionId>(2));
    m_clientChannel->Initialize(chanCfg);
    m_clientChannel->SetConnected(true);

    LOG_INFO(kTag, "Network replication scenario ready (%u simulated clients).",
             m_simulatedClients);
    return true;
}

namespace
{
void Transfer(ReliableChannel& from, ReliableChannel& to)
{
    for (const auto& packet : from.GetPacketsToSend())
    {
        const auto bytes = packet.GetSerializedData();
        to.Receive(bytes.data(), bytes.size());
    }
}
}

void NetworkReplicationScenario::OnUpdate(float dt, uint64_t)
{
    const auto steps = m_serverSimTick->Advance(static_cast<double>(dt));
    for (uint32_t step = 0; step < steps; ++step)
    {
        const auto tick = static_cast<uint32_t>(m_serverSimTick->CurrentTick() - steps + step + 1);
        const auto now = static_cast<uint32_t>(uint64_t(tick) * 1000 / kSimulationHz);
        m_clientChannel->Update(now);
        m_serverChannel->Update(now);
        std::optional<Input::InputTraceScope> trace;
        if (m_showTrace) trace.emplace(m_debugger.trace, tick, &m_actions);
        TickClient(tick);
        Transfer(*m_clientChannel, *m_serverChannel);
        for (const auto& packet : m_serverChannel->GetReceivedPackets())
            m_handler->OnPacketReceived(1, packet);
        TickServer(tick);
        Transfer(*m_serverChannel, *m_clientChannel);
        for (const auto& packet : m_clientChannel->GetReceivedPackets())
            (void)m_commands.ReceiveAck(packet);
    }

    // ── Replication: gather dirty, send deltas ────────────────────────────────

    m_replicationManager->GatherDirtyEntities(dt);

    for (uint32_t i = 0; i < m_simulatedClients; ++i)
    {
        const ClientId cid = static_cast<ClientId>(i + 1);
        m_replicationManager->SendUpdates(cid,
            [this](const uint8_t* data, size_t size)
            {
                // Loopback: bytes would go over the wire in a real scenario.
                m_stats.entitiesReplicated++;
                (void)data; (void)size;
            }
        );
    }

    // ── Channel stats ─────────────────────────────────────────────────────────
    {
        const auto cs      = m_serverChannel->GetStatistics();
        m_stats.avgRttMs       = cs.averageRttMs;
        m_stats.packetLossRate = cs.packetLossRate;
    }
}

void NetworkReplicationScenario::TickServer(uint32_t tick)
{
    const auto result = m_serverInputProcessor->ProcessTick(tick);
    for (const auto& entry : result.entries)
    {
        if (!entry.hasCommand || entry.wasLate || entry.wasInvalid) continue;
        ++m_stats.commandsProcessed;
        if (entry.clientId != 1) continue;
        auto* pos = m_serverWorld->GetComponent<SbNetPosition>(m_player);
        if (!pos) continue;
        if (Input::HasButton(entry.command, Input::kButtonJump)) ++m_stats.jumps;
        const auto distance = 6.f * static_cast<float>(m_serverSimTick->FixedDelta());
        pos->x += Input::FloatFromFixed(entry.command.moveX) * distance;
        pos->y += Input::FloatFromFixed(entry.command.moveY) * distance;
        m_playerPosition[0] = pos->x;
        m_playerPosition[1] = pos->y;
        if (entry.command.moveX || entry.command.moveY)
            m_replicationManager->MarkComponentDirty(m_player, ECS::ComponentRegistry::Instance().GetId<SbNetPosition>());
    }
    for (auto& ack : m_handler->BuildAckPackets(result.acks, tick))
        (void)m_serverChannel->Send(std::move(ack.packet));

    for (const auto eid : m_serverWorld->GetAliveEntities())
    {
        if (eid == m_player) continue;
        auto* pos = m_serverWorld->GetComponent<SbNetPosition>(eid);
        if (!pos) continue;
        const float angle = static_cast<float>(tick) * 0.02f + static_cast<float>(eid) * 0.5f;
        pos->x = std::cos(angle) * 10.f;
        pos->y = std::sin(angle) * 10.f;
        m_replicationManager->MarkComponentDirty(eid, ECS::ComponentRegistry::Instance().GetId<SbNetPosition>());
    }
}

void NetworkReplicationScenario::TickClient(uint32_t tick)
{
    const auto time = uint64_t(tick) * 1000000 / kSimulationHz;
    const auto mode = m_replay.Mode();
    if (mode == Input::ReplayMode::Idle || mode == Input::ReplayMode::Recording)
    {
        const float angle = static_cast<float>(tick) * 0.03f;
        Input::RawInputFrame frame;
        frame.frameIndex = tick;
        frame.frameTimestampUs = time;
        frame.gamepadAxes = {
            {1, Input::GamepadAxis::LeftX, m_autoMove ? std::cos(angle) : m_stick[0], time},
            {1, Input::GamepadAxis::LeftY, m_autoMove ? std::sin(angle) : m_stick[1], time}};
        if (m_jump)
        {
            frame.gamepadButtons = {{1, Input::GamepadButton::South, true, time},
                                    {1, Input::GamepadButton::South, false, time}};
            m_jump = false;
        }
        m_actions.Advance(frame);
        m_commands.Sample(m_actions);
    }
    const auto result = m_replay.QueueTick(m_commands, tick, time, kSimulationHz);
    if (mode == Input::ReplayMode::Recording) m_replayStatus = m_replay.CaptureStatus();
    if (result == Input::QueueInputResult::IncompatibleReplay) m_replay.Stop();
    m_stats.commandsSent += m_commands.Flush([&](const Input::InputCommand& command) {
        Packet packet(PacketType::InputCommand);
        const auto data = Input::InputCommandSerializer::Serialize(command);
        return packet.WriteBytes(data.data(), data.size()) && m_clientChannel->Send(std::move(packet));
    });
}

void NetworkReplicationScenario::OnShutdown()
{
    m_replicationManager->Shutdown();
    m_replicationManager.reset();
    m_handler.reset();
    m_serverInputProcessor.reset();
    m_serverSimTick.reset();
    m_serverWorld.reset();
    m_serverChannel.reset();
    m_clientChannel.reset();
    m_commands.Reset();

    LOG_INFO(kTag, "Network replication scenario shut down. "
                   "cmds_sent=%llu replicated=%llu",
             static_cast<unsigned long long>(m_stats.commandsSent),
             static_cast<unsigned long long>(m_stats.entitiesReplicated));
}

// ─── Debug UI ─────────────────────────────────────────────────────────────────

void NetworkReplicationScenario::OnRenderDebugUI()
{
    RenderServerPanel();
    RenderClientPanel();
    RenderReplicationPanel();
    RenderReliableChannelPanel();
    if (m_showTrace) m_debugger.Draw("Network Input Debugger");
}

void NetworkReplicationScenario::RenderServerPanel()
{
    if (!ImGui::Begin("Server")) { ImGui::End(); return; }

    ImGui::SeparatorText("Simulation");

    // GetAliveEntities() — GetAllEntities() does not exist on WorldState.
    ImGui::Text("Entities : %zu",
                m_serverWorld->GetAliveEntities().size());

    // CurrentTick() — GetTickCount() does not exist on SimulationTick.
    ImGui::Text("Tick     : %llu",
                static_cast<unsigned long long>(m_serverSimTick->CurrentTick()));

    ImGui::SeparatorText("Input Processing");
    ImGui::Text("Clients registered : %zu",
                m_serverInputProcessor->GetConnectedClientCount());
    ImGui::Text("Commands processed : %llu",
                static_cast<unsigned long long>(m_stats.commandsProcessed));

    // Runtime slider: add/remove simulated clients
    int clients = static_cast<int>(m_simulatedClients);
    if (ImGui::SliderInt("Simulated clients", &clients, 1, 32))
    {
        const uint32_t newCount = static_cast<uint32_t>(clients);
        if (newCount > m_simulatedClients)
        {
            for (uint32_t i = m_simulatedClients; i < newCount; ++i)
            {
                m_serverInputProcessor->AddClient(i + 1);
                m_replicationManager->AddClient(static_cast<ClientId>(i + 1));
            }
        }
        else
        {
            for (uint32_t i = newCount; i < m_simulatedClients; ++i)
            {
                m_serverInputProcessor->RemoveClient(i + 1);
                m_replicationManager->RemoveClient(static_cast<ClientId>(i + 1));
            }
        }
        m_simulatedClients = newCount;
    }

    ImGui::End();
}

void NetworkReplicationScenario::RenderClientPanel()
{
    if (!ImGui::Begin("Client")) { ImGui::End(); return; }

    ImGui::Checkbox("Input debugger", &m_showTrace);
    RenderReplayControls();
    ImGui::SeparatorText("Live input");
    ImGui::BeginDisabled(m_replay.Mode() != Input::ReplayMode::Idle &&
                         m_replay.Mode() != Input::ReplayMode::Recording);
    ImGui::Checkbox("Automatic movement", &m_autoMove);
    if (!m_autoMove) ImGui::SliderFloat2("Move", m_stick, -1.f, 1.f);
    if (ImGui::Button("Jump")) m_jump = true;
    ImGui::EndDisabled();
    ImGui::Text("Server position  : %.2f, %.2f", m_playerPosition[0], m_playerPosition[1]);
    ImGui::Text("Jump presses     : %u", m_stats.jumps);
    ImGui::Text("Last input ACK   : %u", m_commands.LastAck());
    ImGui::Text("Commands sent    : %llu",
                static_cast<unsigned long long>(m_stats.commandsSent));
    ImGui::Text("Unacked cmds     : %zu",
                m_commands.History().GetUnackedCount());
    ImGui::Text("Pending cmds     : %zu",
                m_commands.History().GetPendingCount());

    ImGui::End();
}

void NetworkReplicationScenario::RenderReplayControls()
{
    using Input::ReplayMode;
    ImGui::SeparatorText("Input replay");
    const auto mode = m_replay.Mode();
    if (mode == ReplayMode::Idle)
    {
        if (ImGui::Button("Record")) m_replayStatus = m_replay.Record(m_commands, kSimulationHz);
        ImGui::SameLine();
        ImGui::BeginDisabled(m_replay.Commands().empty());
        if (ImGui::Button("Play"))
        {
            m_jump = false;
            m_replayStatus = m_replay.Play(m_commands, kSimulationHz);
        }
        ImGui::SameLine();
        if (ImGui::Button("Save")) m_replayStatus = m_replay.Save(m_replayFile);
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button("Load")) m_replayStatus = m_replay.Load(m_replayFile, m_commands, kSimulationHz);
        const auto path = SagaEngine::Core::PathToUtf8(m_replayFile);
        ImGui::TextDisabled("File: %s", path.c_str());
    }
    else
    {
        if (mode == ReplayMode::Recording) ImGui::TextUnformatted("Recording");
        else if (mode == ReplayMode::Finished) ImGui::TextUnformatted("Finished");
        else if (mode == ReplayMode::Playing)
        {
            if (ImGui::Button("Pause")) m_replay.Pause();
        }
        else
        {
            if (ImGui::Button("Resume")) m_replay.Resume();
            ImGui::SameLine();
            if (ImGui::Button("Step")) (void)m_replay.Step();
        }
        ImGui::SameLine();
        if (ImGui::Button("Stop")) m_replay.Stop();
        if (mode != ReplayMode::Recording)
        {
            ImGui::SameLine();
            if (ImGui::Button("Restart")) m_replayStatus = m_replay.Play(m_commands, kSimulationHz);
            const auto last = static_cast<int>(m_replay.Duration()) - 1;
            int cursor = std::min(last, static_cast<int>(m_replay.Cursor()));
            if (ImGui::SliderInt("Input tick", &cursor, 0, last))
            {
                m_replay.Pause();
                (void)m_replay.Seek(static_cast<uint32_t>(cursor));
            }
            ImGui::TextDisabled("Seeking moves input only. World time continues.");
        }
    }
    if (ImGui::Checkbox("Loop input", &m_loop)) m_replay.SetLoop(m_loop);
    ImGui::Text("%zu commands | %.2f s | %u Hz", m_replay.Commands().size(),
                static_cast<double>(m_replay.Duration()) / kSimulationHz, kSimulationHz);
    if (m_replayStatus != Input::ReplayResult::Ok)
        ImGui::TextUnformatted(Input::ReplayMessage(m_replayStatus));
}

void NetworkReplicationScenario::RenderReplicationPanel()
{
    if (!ImGui::Begin("Replication")) { ImGui::End(); return; }

    ImGui::Text("Entities replicated : %llu",
                static_cast<unsigned long long>(m_stats.entitiesReplicated));
    ImGui::Text("Replication Hz      : %.1f",
                m_replicationManager->GetReplicationFrequency());

    float hz = m_replicationManager->GetReplicationFrequency();
    if (ImGui::SliderFloat("Rep Hz", &hz, 1.f, 60.f))
        m_replicationManager->SetReplicationFrequency(hz);

    ImGui::End();
}

void NetworkReplicationScenario::RenderReliableChannelPanel()
{
    if (!ImGui::Begin("Channel Stats")) { ImGui::End(); return; }

    const auto cs = m_serverChannel->GetStatistics();

    ImGui::Text("RTT          : %.2f ms",  cs.averageRttMs);
    ImGui::Text("Jitter       : %.2f ms",  cs.jitterMs);
    ImGui::Text("Loss rate    : %.1f%%",   cs.packetLossRate * 100.f);
    ImGui::Text("Sent         : %llu",     static_cast<unsigned long long>(cs.packetsSent));
    ImGui::Text("Acked        : %llu",     static_cast<unsigned long long>(cs.packetsAcknowledged));
    ImGui::Text("Lost         : %llu",     static_cast<unsigned long long>(cs.packetsLost));
    ImGui::Text("Retransmit   : %llu",     static_cast<unsigned long long>(cs.packetsRetransmitted));

    ImGui::End();
}

} // namespace SagaSandbox
