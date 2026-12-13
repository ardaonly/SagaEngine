// SPDX-License-Identifier: MPL-2.0
/// @file NetworkReplicationScenario.h
/// @brief Fixed-step input, acknowledgement and replication over in-process reliable channels.

#pragma once

#include <SagaSandbox/Core/IScenario.h>
#include "InputDebuggerPanel.h"
#include <SagaEngine/Input/Networking/ServerInputProcessor.h>
#include <SagaEngine/Input/Networking/ClientPrediction.h>
#include <SagaEngine/Input/Replay/InputReplay.h>
#include <SagaEngine/Input/Networking/InputPacketHandler.h>
#include <SagaEngine/Simulation/WorldState.h>
#include <SagaEngine/Simulation/SimulationTick.h>
#include <SagaEngine/Replication/ReplicationManager.h>
#include <SagaEngine/Networking/ReliableChannel.h>
#include <memory>

namespace SagaSandbox
{

class NetworkReplicationScenario final : public IScenario
{
public:
    static constexpr ScenarioDescriptor kDescriptor
    {
        .id          = "network_replication",
        .displayName = "Network Replication",
        .category    = "Network",
        .description = "In-process authoritative server + client replication over reliable loopback channels.",
    };

    NetworkReplicationScenario()  = default;
    ~NetworkReplicationScenario() override = default;

    [[nodiscard]] const ScenarioDescriptor& GetDescriptor() const noexcept override
    {
        return kDescriptor;
    }

    [[nodiscard]] bool OnInit()                          override;
    void               OnUpdate(float dt, uint64_t tick) override;
    void               OnShutdown()                      override;
    void               OnRenderDebugUI()                 override;

private:
    // ── Server side ──────────────────────────────────────────────────────────

    void TickServer(uint32_t tick);

    std::unique_ptr<SagaEngine::Simulation::WorldState>         m_serverWorld;
    std::unique_ptr<SagaEngine::Simulation::SimulationTick>     m_serverSimTick;
    std::unique_ptr<SagaEngine::Input::ServerInputProcessor> m_serverInputProcessor;
    std::unique_ptr<SagaEngine::Replication::ReplicationManager> m_replicationManager;
    std::unique_ptr<SagaEngine::Networking::ReliableChannel>    m_serverChannel;

    // ── Client side ───────────────────────────────────────────────────────────

    void TickClient(uint32_t tick);

    SagaEngine::Input::InputCommandStream m_commands;
    SagaEngine::Input::InputActionSet m_actions;
    SagaEngine::Input::InputReplay m_replay;
    SagaEngine::Input::ReplayResult m_replayStatus = SagaEngine::Input::ReplayResult::Ok;
    std::filesystem::path m_replayFile;
    bool m_loop = false;
    bool m_showTrace = false;
    InputDebuggerPanel m_debugger;
    std::unique_ptr<SagaEngine::Input::InputPacketHandler> m_handler;
    uint32_t m_player = 0;
    bool m_autoMove = true;
    bool m_jump = false;
    float m_stick[2]{};
    float m_playerPosition[2]{};
    std::unique_ptr<SagaEngine::Networking::ReliableChannel> m_clientChannel;

    uint32_t m_simulatedClients = 4;  ///< Configurable via HUD slider

    // ── HUD state ─────────────────────────────────────────────────────────────

    void RenderServerPanel();
    void RenderClientPanel();
    void RenderReplayControls();
    void RenderReplicationPanel();
    void RenderReliableChannelPanel();

    struct FrameStats
    {
        uint64_t commandsSent      = 0;
        uint64_t commandsProcessed = 0;
        uint64_t entitiesReplicated = 0;
        float    avgRttMs          = 0.f;
        float    packetLossRate    = 0.f;
        uint32_t jumps = 0;
    };
    FrameStats m_stats;
};

} // namespace SagaSandbox
