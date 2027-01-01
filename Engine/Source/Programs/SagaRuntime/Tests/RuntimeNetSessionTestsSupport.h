// SPDX-License-Identifier: MPL-2.0
/// @file RuntimeNetSessionTestsSupport.h
/// @brief The fixtures and helpers the tests split out of RuntimeNetSessionTests.cpp share.

#pragma once

#include "RuntimeNetSession.h"
#include "RuntimeScriptSession.h"
#include "RuntimeStateStore.h"
#include <SagaEngine/Scripting/WorldStateScriptWorld.hpp>
#include <SagaEngine/Simulation/WorldState.h>
#include <gtest/gtest.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <deque>
#include <filesystem>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace RuntimeNetSessionTestsSupport
{
using namespace SagaRuntimeApp;
namespace Net = SagaEngine::Networking;
namespace Scripting = SagaEngine::Scripting;

class SimNetwork
{
public:
    void Deliver(const Net::NetworkAddress& from, const Net::NetworkAddress& to,
                 std::span<const std::uint8_t> bytes)
    {
        inboxes[to.ToString()].push_back({from, {bytes.begin(), bytes.end()}});
        bytesTo[to.ToString()] += bytes.size();
    }
    bool Take(const Net::NetworkAddress& self, Net::NetworkAddress& from, std::vector<std::uint8_t>& bytes)
    {
        auto& inbox = inboxes[self.ToString()];
        if (inbox.empty()) return false;
        from = inbox.front().first;
        bytes = std::move(inbox.front().second);
        inbox.pop_front();
        return true;
    }
    std::map<std::string, std::deque<std::pair<Net::NetworkAddress, std::vector<std::uint8_t>>>> inboxes;
    std::map<std::string, std::size_t> bytesTo; ///< Everything delivered to each address.
};

class SimSocket final : public Net::IDatagramSocket
{
public:
    SimSocket(SimNetwork& network, Net::NetworkAddress self) : network_(network), self_(std::move(self)) {}
    bool SendTo(const Net::NetworkAddress& to, std::span<const std::uint8_t> bytes) override
    { network_.Deliver(self_, to, bytes); return true; }
    bool ReceiveFrom(Net::NetworkAddress& from, std::vector<std::uint8_t>& bytes) override
    { return network_.Take(self_, from, bytes); }
    std::uint16_t LocalPort() const override { return self_.port; }
private:
    SimNetwork& network_;
    Net::NetworkAddress self_;
};

constexpr std::size_t kFloor = 0, kCoin = 1, kAda = 2, kBora = 3;
const std::string kBehavior = "CoinRush.Rules";

/// One process: its world, its state and its network session.
struct Process
{
    Process(RuntimeNetOptions options, SimNetwork& network, const std::string& address,
            std::string gameIdentity = "coin-rush-1")
        : script(state)
        , store(RuntimeStateStore::TypedWritePolicy{{kBehavior, {{"score", "Int32"}}}})
    {
        AddEntities(4);
        (void)script.SetPosition(Handle(kCoin), {0.0F, 1.0F, 5.0F});
        (void)script.SetPosition(Handle(kAda), {-3.0F, 0.0F, 0.0F});
        (void)script.SetPosition(Handle(kBora), {3.0F, 0.0F, 0.0F});
        context.instance.value = 1;
        context.entity = Handle(kFloor);
        context.behaviorId = kBehavior;
        context.activeInstanceToken = 77;
        store.OnInstanceActivated(context);
        net = std::make_unique<RuntimeNetSession>(options, script, 4, store, std::move(gameIdentity));
        const auto port = options.role == RuntimeNetRole::Server ? options.port : std::uint16_t{50000};
        const auto error = net->Start(std::make_unique<SimSocket>(network, Net::NetworkAddress(address, port)));
        EXPECT_FALSE(error.has_value()) << error.value_or("");
    }

    void AddEntities(std::size_t count)
    {
        constexpr std::array<const char*, 4> names{"floor", "coin", "ada", "bora"};
        for (std::size_t i = 0; i < count; ++i)
        {
            const std::string id = i < names.size() ? names[i] : "item-" + std::to_string(i);
            script.AddEntity(id, id);
        }
    }

    void ReplaceWorld(std::size_t count)
    {
        std::destroy_at(&script);
        std::destroy_at(&state);
        std::construct_at(&state);
        std::construct_at(&script, state);
        AddEntities(count);
        store.BeginScene();
        if (count != 0) store.OnInstanceActivated(context);
    }

    static Scripting::ScriptEntityHandle Handle(std::size_t index) { return {index + 1}; }
    std::array<float, 3> Position(std::size_t index) const
    {
        const auto p = script.GetPosition(Handle(index)).position;
        return {p.x, p.y, p.z};
    }
    int Score() const
    {
        const auto value = store.SnapshotValue(Handle(kFloor), kBehavior, "score");
        return value ? std::get<std::int32_t>(value->value) : -1;
    }

    SagaEngine::Simulation::WorldState state;
    Scripting::WorldStateScriptWorld script;
    RuntimeStateStore store;
    Scripting::ScriptStateContext context;
    std::unique_ptr<RuntimeNetSession> net;
};

inline RuntimeNetOptions Server(float interestRadius = 0.0F)
{
    RuntimeNetOptions options;
    options.role = RuntimeNetRole::Server;
    options.port = 27015;
    options.interestRadius = interestRadius;
    return options;
}

inline RuntimeNetOptions Client(const std::string& name)
{
    RuntimeNetOptions options;
    options.role = RuntimeNetRole::Client;
    options.host = "10.0.0.1";
    options.port = 27015;
    options.playerName = name;
    return options;
}

inline bool Near(const std::array<float, 3>& a, const std::array<float, 3>& b, float tolerance = 1e-3F)
{
    return std::fabs(a[0] - b[0]) < tolerance && std::fabs(a[1] - b[1]) < tolerance &&
           std::fabs(a[2] - b[2]) < tolerance;
}

struct Arena
{
    explicit Arena(bool record = false, float interestRadius = 0.0F)
        : server(Server(interestRadius), network, "10.0.0.1"),
          ada(Client("Ada"), network, "10.0.0.11"), bora(Client("Bora"), network, "10.0.0.12")
    {
        if (record)
        {
            EXPECT_TRUE(server.net->BeginRecording(60));
            EXPECT_TRUE(ada.net->BeginRecording(60));
        }
        Run(10);
    }

    /// What every process does between two scenes: a fresh world, no values
    /// of the old behaviors, and then the session.
    void Enter(Process& process, const std::string& scene, std::size_t count = 4)
    {
        process.ReplaceWorld(count);
        process.net->BeginScene(process.script, count, scene);
    }

    void JoinLate(Process& player)
    {
        for (int frame = 0; frame < 10; ++frame)
        {
            Run(1);
            player.net->BeginFrame(now);
            player.net->EndFrame(now, 0.016);
        }
    }

    bool FillReliableQueue()
    {
        const std::vector<std::uint8_t> message{1};
        const auto to = ada.net->LocalPlayer();
        for (int i = 0; i < 1024; ++i)
            if (!server.net->SendMessage(to, 7, message, true)) return i > 0;
        return false;
    }

    /// Frames of 16 ms on all three, server last as a real server would be
    /// a separate process anyway.
    void Run(int frames)
    {
        for (int frame = 0; frame < frames; ++frame)
        {
            now += 16;
            for (Process* process : {&ada, &bora, &server})
            {
                process->net->BeginFrame(now);
                process->net->EndFrame(now, 0.016);
                if (process->net->Recording()) process->net->RecordTick(process->script);
            }
        }
    }

    SimNetwork network;
    Process server;
    Process ada;
    Process bora;
    std::uint32_t now = 1000;
};

} // namespace RuntimeNetSessionTestsSupport
