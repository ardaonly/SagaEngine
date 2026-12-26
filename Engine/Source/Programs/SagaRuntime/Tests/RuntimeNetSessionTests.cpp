// SPDX-License-Identifier: MPL-2.0
/// @file RuntimeNetSessionTests.cpp
/// @brief A server and two players keeping one arena in step.
///
/// Three worlds, as three SagaRuntime processes would have them, talk over
/// a simulated network. The arena has a floor, a coin and two characters.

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

namespace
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

RuntimeNetOptions Server(float interestRadius = 0.0F)
{
    RuntimeNetOptions options;
    options.role = RuntimeNetRole::Server;
    options.port = 27015;
    options.interestRadius = interestRadius;
    return options;
}

RuntimeNetOptions Client(const std::string& name)
{
    RuntimeNetOptions options;
    options.role = RuntimeNetRole::Client;
    options.host = "10.0.0.1";
    options.port = 27015;
    options.playerName = name;
    return options;
}

/// Scripts reach the session only through its script port.
void ISagaScriptNetPortCheck(Scripting::ISagaScriptNetPort& port) { (void)port; }

bool Near(const std::array<float, 3>& a, const std::array<float, 3>& b, float tolerance = 1e-3F)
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

TEST(RuntimeNetSession, PlayersJoinAndEveryoneKnowsWhoIsPlaying)
{
    Arena arena;
    ASSERT_TRUE(arena.ada.net->Ready());
    ASSERT_TRUE(arena.bora.net->Ready());
    EXPECT_NE(arena.ada.net->LocalPlayer(), 0U);
    EXPECT_NE(arena.ada.net->LocalPlayer(), arena.bora.net->LocalPlayer());

    ASSERT_EQ(arena.server.net->Players().size(), 2U);
    EXPECT_EQ(arena.server.net->Players()[0].name, "Ada");
    EXPECT_EQ(arena.server.net->Players()[1].name, "Bora");
    const auto serverEvents = arena.server.net->TakePlayerEvents();
    ASSERT_EQ(serverEvents.size(), 2U);
    EXPECT_TRUE(serverEvents[0].joined);

    // Ada was first, so she hears about Bora joining after her.
    ASSERT_EQ(arena.ada.net->Players().size(), 2U);
    ASSERT_EQ(arena.bora.net->Players().size(), 2U);
    EXPECT_EQ(arena.bora.net->Players()[0].name, "Ada");
}

TEST(RuntimeNetSession, DifferentBuildIsRefusedWithoutInterruptingTheMatch)
{
    Arena arena;
    ASSERT_TRUE(arena.ada.net->Ready());
    ASSERT_TRUE(arena.bora.net->Ready());
    const auto ada = arena.ada.net->LocalPlayer();
    const auto bora = arena.bora.net->LocalPlayer();
    (void)arena.server.net->TakePlayerEvents();

    Process stale(Client("Cem"), arena.network, "10.0.0.13", "coin-rush-2");
    arena.JoinLate(stale);
    ASSERT_TRUE(stale.net->EndedBeforeJoining());
    EXPECT_FALSE(stale.net->Ready());
    EXPECT_NE(stale.net->Ended()->find(Net::RejectReasonText(Net::RejectReason::DifferentGame)),
              std::string::npos);
    EXPECT_TRUE(arena.server.net->TakePlayerEvents().empty());
    EXPECT_EQ(arena.server.net->Players().size(), 2U);

    ASSERT_TRUE(arena.server.store.SetInt32(arena.server.context, "score", 7).Succeeded());
    arena.Run(5);
    EXPECT_EQ(arena.ada.net->LocalPlayer(), ada);
    EXPECT_EQ(arena.bora.net->LocalPlayer(), bora);
    EXPECT_EQ(arena.ada.Score(), 7);
    EXPECT_EQ(arena.bora.Score(), 7);
}

TEST(RuntimeNetSession, ServerChangesReachEveryPlayer)
{
    Arena arena;
    (void)arena.server.script.SetVisible(Process::Handle(kCoin), false);
    (void)arena.server.script.SetColor(Process::Handle(kCoin), {1.0F, 0.8F, 0.1F, 1.0F});
    (void)arena.server.script.SetPosition(Process::Handle(kCoin), {2.0F, 1.0F, -4.0F});
    arena.Run(40);

    for (Process* player : {&arena.ada, &arena.bora})
    {
        EXPECT_FALSE(player->script.GetVisible(Process::Handle(kCoin)).value);
        EXPECT_NEAR(player->script.GetColor(Process::Handle(kCoin)).color.g, 0.8F, 1e-5F);
        EXPECT_TRUE(Near(player->Position(kCoin), {2.0F, 1.0F, -4.0F}));
    }
}

TEST(RuntimeNetSession, TheScoreIsTheServers)
{
    Arena arena;
    ASSERT_TRUE(arena.server.store.SetInt32(arena.server.context, "score", 3).Succeeded());
    arena.Run(5);
    EXPECT_EQ(arena.ada.Score(), 3);
    EXPECT_EQ(arena.bora.Score(), 3);

    ASSERT_TRUE(arena.server.store.SetInt32(arena.server.context, "score", 5).Succeeded());
    arena.Run(5);
    EXPECT_EQ(arena.ada.Score(), 5);
    EXPECT_EQ(arena.bora.Score(), 5);
}

TEST(RuntimeNetSession, EachPlayerMovesTheirOwnCharacter)
{
    Arena arena;
    const auto adaId = arena.ada.net->LocalPlayer();
    const auto boraId = arena.bora.net->LocalPlayer();
    ASSERT_TRUE(arena.server.net->SetOwner(Process::Handle(kAda), adaId));
    ASSERT_TRUE(arena.server.net->SetOwner(Process::Handle(kBora), boraId));
    arena.Run(5);

    // Who runs which behaviors.
    EXPECT_TRUE(arena.ada.net->RunsBehaviorsOn(Process::Handle(kAda)));
    EXPECT_FALSE(arena.ada.net->RunsBehaviorsOn(Process::Handle(kBora)));
    EXPECT_FALSE(arena.ada.net->RunsBehaviorsOn(Process::Handle(kCoin)));
    EXPECT_TRUE(arena.server.net->RunsBehaviorsOn(Process::Handle(kCoin)));
    EXPECT_FALSE(arena.server.net->RunsBehaviorsOn(Process::Handle(kAda)));
    EXPECT_TRUE(arena.server.net->RunsBehaviorsOn("coin"));
    EXPECT_FALSE(arena.server.net->RunsBehaviorsOn("ada"));
    // A copy made while playing belongs to the process that made it.
    const Scripting::ScriptEntityHandle copy{Process::Handle(kBora).value + 1};
    EXPECT_EQ(arena.ada.net->OwnerOf(copy), adaId);
    EXPECT_TRUE(arena.ada.net->RunsBehaviorsOn(copy));
    EXPECT_EQ(arena.server.net->OwnerOf(copy), 0U);
    EXPECT_TRUE(arena.server.net->RunsBehaviorsOn(copy));
    EXPECT_EQ(arena.ada.net->OwnerOf(Scripting::ScriptEntityHandle{}), 0U);

    // Ada walks 3 m over half a second, as her own behaviors would move her.
    for (int step = 1; step <= 30; ++step)
    {
        (void)arena.ada.script.SetPosition(Process::Handle(kAda),
            {-3.0F + 0.1F * static_cast<float>(step), 0.0F, 0.0F});
        arena.Run(1);
    }
    arena.Run(60);
    EXPECT_TRUE(Near(arena.ada.Position(kAda), {0.0F, 0.0F, 0.0F}));
    EXPECT_TRUE(Near(arena.server.Position(kAda), {0.0F, 0.0F, 0.0F}));
    EXPECT_TRUE(Near(arena.bora.Position(kAda), {0.0F, 0.0F, 0.0F}, 1e-2F));
    // Bora's character did not move.
    EXPECT_TRUE(Near(arena.server.Position(kBora), {3.0F, 0.0F, 0.0F}));
}

/// An arena whose server sends each player only what is within 10 m of
/// the character they own; Ada owns hers and Bora his.
struct RangedArena : Arena
{
    RangedArena() : Arena(false, 10.0F)
    {
        EXPECT_TRUE(server.net->SetOwner(Process::Handle(kAda), ada.net->LocalPlayer()));
        EXPECT_TRUE(server.net->SetOwner(Process::Handle(kBora), bora.net->LocalPlayer()));
        Run(5);
    }

    /// Bora walks along x to `x`, no faster than the server allows.
    void WalkBora(float x)
    {
        auto at = bora.Position(kBora)[0];
        while (std::fabs(at - x) > 1e-4F)
        {
            at += std::clamp(x - at, -0.3F, 0.3F);
            (void)bora.script.SetPosition(Process::Handle(kBora), {at, 0.0F, 0.0F});
            Run(1);
        }
        Run(10);
    }

    void MoveCoin(std::array<float, 3> to)
    {
        (void)server.script.SetPosition(Process::Handle(kCoin), {to[0], to[1], to[2]});
        Run(10);
    }

    static bool Shows(const Process& player, std::size_t index)
    {
        return player.script.GetVisible(Process::Handle(index)).value;
    }
};

TEST(RuntimeNetSession, FarObjectsAreHiddenUntilAPlayerComesNear)
{
    RangedArena arena;
    for (const Process* player : {&arena.ada, &arena.bora})
        EXPECT_TRUE(RangedArena::Shows(*player, kCoin));

    // The coin goes 40 m away: out of both players' range.
    arena.MoveCoin({40.0F, 1.0F, 0.0F});
    for (const Process* player : {&arena.ada, &arena.bora})
    {
        EXPECT_FALSE(RangedArena::Shows(*player, kCoin));
        EXPECT_TRUE(Near(player->Position(kCoin), {0.0F, 1.0F, 5.0F}));
    }
    EXPECT_TRUE(RangedArena::Shows(arena.server, kCoin));

    // Bora walks over to it and sees it where it is; Ada, far behind, sees
    // neither the coin nor Bora any more, though Bora still sees himself.
    arena.WalkBora(33.0F);
    EXPECT_TRUE(RangedArena::Shows(arena.bora, kCoin));
    EXPECT_TRUE(Near(arena.bora.Position(kCoin), {40.0F, 1.0F, 0.0F}));
    EXPECT_FALSE(RangedArena::Shows(arena.ada, kCoin));
    EXPECT_FALSE(RangedArena::Shows(arena.ada, kBora));
    EXPECT_TRUE(RangedArena::Shows(arena.bora, kBora));
    EXPECT_FALSE(RangedArena::Shows(arena.bora, kFloor));

    // Back beside Ada, the coin shows again for her and not for Bora.
    arena.MoveCoin({0.0F, 1.0F, 5.0F});
    EXPECT_TRUE(RangedArena::Shows(arena.ada, kCoin));
    EXPECT_TRUE(Near(arena.ada.Position(kCoin), {0.0F, 1.0F, 5.0F}));
    EXPECT_FALSE(RangedArena::Shows(arena.bora, kCoin));
    EXPECT_TRUE(Near(arena.bora.Position(kCoin), {40.0F, 1.0F, 0.0F}));
}

TEST(RuntimeNetSession, AnObjectAtTheEdgeStaysUntilItIsATenthFurther)
{
    RangedArena arena;
    // Ada stands at x = -3; the coin's edge is 0.87 m from its middle, so it
    // comes into range at 10.87 m and leaves past 11.87 m.
    const auto at = [](float distance) { return std::array<float, 3>{-3.0F, 0.0F, distance}; };
    arena.MoveCoin(at(10.5F));
    EXPECT_TRUE(RangedArena::Shows(arena.ada, kCoin));
    arena.MoveCoin(at(11.5F));
    arena.Run(50); // A short move glides there.
    EXPECT_TRUE(RangedArena::Shows(arena.ada, kCoin));
    EXPECT_TRUE(Near(arena.ada.Position(kCoin), at(11.5F), 1e-2F));
    arena.MoveCoin(at(12.5F));
    EXPECT_FALSE(RangedArena::Shows(arena.ada, kCoin));
    arena.MoveCoin(at(11.5F));
    EXPECT_FALSE(RangedArena::Shows(arena.ada, kCoin));
    arena.MoveCoin(at(10.5F));
    EXPECT_TRUE(RangedArena::Shows(arena.ada, kCoin));
}

TEST(RuntimeNetSession, AWideObjectIsInRangeByItsEdge)
{
    RangedArena arena;
    // The floor's middle is 63 m from Ada, but at 100 m across it reaches her.
    (void)arena.server.script.SetScale(Process::Handle(kFloor), {100.0F, 1.0F, 100.0F});
    arena.MoveCoin({0.0F, 1.0F, 5.0F});
    (void)arena.server.script.SetPosition(Process::Handle(kFloor), {60.0F, 0.0F, 0.0F});
    arena.Run(10);
    EXPECT_TRUE(RangedArena::Shows(arena.ada, kFloor));
    EXPECT_TRUE(Near(arena.ada.Position(kFloor), {60.0F, 0.0F, 0.0F}, 1e-2F));
    (void)arena.server.script.SetScale(Process::Handle(kFloor), {1.0F, 1.0F, 1.0F});
    arena.Run(10);
    EXPECT_FALSE(RangedArena::Shows(arena.ada, kFloor));
}

TEST(RuntimeNetSession, WithoutARangeOrACharacterEveryPlayerGetsEverything)
{
    Arena arena;
    ASSERT_TRUE(arena.server.net->SetOwner(Process::Handle(kAda), arena.ada.net->LocalPlayer()));
    (void)arena.server.script.SetPosition(Process::Handle(kCoin), {400.0F, 1.0F, 0.0F});
    arena.Run(10);
    EXPECT_TRUE(arena.ada.script.GetVisible(Process::Handle(kCoin)).value);
    EXPECT_TRUE(Near(arena.ada.Position(kCoin), {400.0F, 1.0F, 0.0F}));

    // With a range, a player who owns no character still gets everything.
    Arena ranged(false, 10.0F);
    ASSERT_TRUE(ranged.server.net->SetOwner(Process::Handle(kAda), ranged.ada.net->LocalPlayer()));
    (void)ranged.server.script.SetPosition(Process::Handle(kCoin), {400.0F, 1.0F, 0.0F});
    ranged.Run(10);
    EXPECT_FALSE(ranged.ada.script.GetVisible(Process::Handle(kCoin)).value);
    EXPECT_TRUE(ranged.bora.script.GetVisible(Process::Handle(kCoin)).value);
    EXPECT_TRUE(Near(ranged.bora.Position(kCoin), {400.0F, 1.0F, 0.0F}));
}

TEST(RuntimeNetSession, AFarObjectCostsNothingOnceItHasLeft)
{
    // What Ada is sent while the far coin drifts for two seconds.
    const auto sentToAda = [](float interestRadius) {
        Arena arena(false, interestRadius);
        EXPECT_TRUE(
            arena.server.net->SetOwner(Process::Handle(kAda), arena.ada.net->LocalPlayer()));
        (void)arena.server.script.SetPosition(Process::Handle(kCoin), {40.0F, 1.0F, 0.0F});
        arena.Run(10);
        const auto address = Net::NetworkAddress("10.0.0.11", 50000).ToString();
        const auto before = arena.network.bytesTo[address];
        for (int frame = 0; frame < 120; ++frame)
        {
            (void)arena.server.script.SetPosition(
                Process::Handle(kCoin), {40.0F + 0.01F * static_cast<float>(frame), 1.0F, 0.0F});
            arena.Run(1);
        }
        return arena.network.bytesTo[address] - before;
    };
    const auto everything = sentToAda(0.0F);
    const auto nearOnly = sentToAda(10.0F);
    EXPECT_GT(everything, 0U);
    EXPECT_LT(nearOnly * 3U, everything);
}

TEST(RuntimeNetSession, OtherPlayersGlideInsteadOfJumping)
{
    Arena arena;
    ASSERT_TRUE(arena.server.net->SetOwner(Process::Handle(kAda), arena.ada.net->LocalPlayer()));
    arena.Run(5);
    (void)arena.ada.script.SetPosition(Process::Handle(kAda), {-1.0F, 0.0F, 0.0F});
    // A few frames in, Bora sees Ada between where she was and where she went.
    arena.Run(5);
    const auto midway = arena.bora.Position(kAda)[0];
    EXPECT_GT(midway, -3.0F);
    EXPECT_LT(midway, -1.0F);
    arena.Run(60);
    EXPECT_TRUE(Near(arena.bora.Position(kAda), {-1.0F, 0.0F, 0.0F}, 1e-2F));
}

TEST(RuntimeNetSession, NewOwnerStartsFromTheServerPoseInsteadOfAnInterpolatedFrame)
{
    Arena arena;
    const auto character = Process::Handle(kAda);
    const auto ada = arena.ada.net->LocalPlayer();
    const auto bora = arena.bora.net->LocalPlayer();
    ASSERT_TRUE(arena.server.net->SetOwner(character, ada));
    arena.Run(5);
    (void)arena.ada.script.SetPosition(character, {-2.0F, 0.0F, 0.0F});
    arena.Run(5);
    ASSERT_TRUE(Near(arena.server.Position(kAda), {-2.0F, 0.0F, 0.0F}));
    ASSERT_GT(arena.bora.Position(kAda)[0], -3.0F);
    ASSERT_LT(arena.bora.Position(kAda)[0], -2.0F);

    // Deliver control first. The server's world update is still pending.
    ASSERT_TRUE(arena.server.net->SetOwner(character, bora));
    arena.now += 16;
    arena.server.net->BeginFrame(arena.now);
    arena.bora.net->BeginFrame(arena.now);
    ASSERT_EQ(arena.bora.net->OwnerOf(character), bora);
    arena.bora.net->EndFrame(arena.now, 0.016);
    arena.server.net->EndFrame(arena.now, 0.016);
    arena.Run(5);
    EXPECT_TRUE(Near(arena.server.Position(kAda), {-2.0F, 0.0F, 0.0F}));
    EXPECT_TRUE(Near(arena.bora.Position(kAda), {-2.0F, 0.0F, 0.0F}));

    // The new owner can move again as soon as the pose has arrived.
    (void)arena.bora.script.SetPosition(character, {-1.5F, 0.0F, 0.0F});
    arena.Run(40);
    EXPECT_TRUE(Near(arena.server.Position(kAda), {-1.5F, 0.0F, 0.0F}));
    EXPECT_TRUE(Near(arena.ada.Position(kAda), {-1.5F, 0.0F, 0.0F}));
}

TEST(RuntimeNetSession, RegainingControlDoesNotAdmitAMoveFromThePreviousTurn)
{
    Arena arena;
    const auto character = Process::Handle(kAda);
    const auto ada = arena.ada.net->LocalPlayer();
    ASSERT_TRUE(arena.server.net->SetOwner(character, ada));
    arena.Run(6);

    // Ada sent a perfectly legal move. It reaches the server only after
    // her first turn ended and she was given the same character again.
    arena.now += 64;
    arena.ada.net->BeginFrame(arena.now);
    (void)arena.ada.script.SetPosition(character, {-2.5F, 0.0F, 0.0F});
    arena.ada.net->EndFrame(arena.now, 0.016);
    ASSERT_TRUE(arena.server.net->SetOwner(character, 0));
    ASSERT_TRUE(arena.server.net->SetOwner(character, ada));
    arena.server.net->BeginFrame(arena.now);
    EXPECT_TRUE(Near(arena.server.Position(kAda), {-3.0F, 0.0F, 0.0F}));
    arena.server.net->EndFrame(arena.now, 0.016);
    arena.Run(10);
    EXPECT_TRUE(Near(arena.ada.Position(kAda), {-3.0F, 0.0F, 0.0F}));
    EXPECT_TRUE(Near(arena.server.Position(kAda), {-3.0F, 0.0F, 0.0F}));
}

TEST(RuntimeNetSession, TooFastIsUndone)
{
    Arena arena;
    ASSERT_TRUE(arena.server.net->SetOwner(Process::Handle(kAda), arena.ada.net->LocalPlayer()));
    arena.Run(5);
    // 100 m in one frame is far beyond 25 m/s.
    (void)arena.ada.script.SetPosition(Process::Handle(kAda), {97.0F, 0.0F, 0.0F});
    arena.Run(30);
    EXPECT_TRUE(Near(arena.server.Position(kAda), {-3.0F, 0.0F, 0.0F}));
    EXPECT_TRUE(Near(arena.ada.Position(kAda), {-3.0F, 0.0F, 0.0F}));
    EXPECT_TRUE(Near(arena.bora.Position(kAda), {-3.0F, 0.0F, 0.0F}, 1e-2F));
}

TEST(RuntimeNetSession, ServerRespawnWinsOverTheOwnersOldMoves)
{
    Arena arena;
    ASSERT_TRUE(arena.server.net->SetOwner(Process::Handle(kAda), arena.ada.net->LocalPlayer()));
    arena.Run(5);
    (void)arena.ada.script.SetPosition(Process::Handle(kAda), {-2.0F, 0.0F, 0.0F});
    arena.Run(1);
    // The server respawns her while her move may still be on its way.
    (void)arena.server.script.SetPosition(Process::Handle(kAda), {0.0F, 5.0F, 0.0F});
    arena.Run(30);
    EXPECT_TRUE(Near(arena.server.Position(kAda), {0.0F, 5.0F, 0.0F}));
    EXPECT_TRUE(Near(arena.ada.Position(kAda), {0.0F, 5.0F, 0.0F}));

    // And she can walk on from there.
    (void)arena.ada.script.SetPosition(Process::Handle(kAda), {0.5F, 5.0F, 0.0F});
    arena.Run(30);
    EXPECT_TRUE(Near(arena.server.Position(kAda), {0.5F, 5.0F, 0.0F}));
}

TEST(RuntimeNetSession, PlayerMessagesGoThroughTheServer)
{
    Arena arena;
    const std::vector<std::uint8_t> jump{'j', 'u', 'm', 'p'};
    EXPECT_TRUE(arena.ada.net->SendMessage(0, 7, jump, true));
    // A player cannot address another player directly.
    EXPECT_FALSE(arena.ada.net->SendMessage(arena.bora.net->LocalPlayer(), 7, jump, true));
    arena.Run(3);
    auto messages = arena.server.net->TakeMessages();
    ASSERT_EQ(messages.size(), 1U);
    EXPECT_EQ(messages[0].from, arena.ada.net->LocalPlayer());
    EXPECT_EQ(messages[0].channel, 7);
    EXPECT_EQ(messages[0].bytes, jump);

    const std::vector<std::uint8_t> boom{'b', 'o', 'o', 'm'};
    EXPECT_TRUE(arena.server.net->SendMessage(kNetEveryone, 2, boom, false));
    arena.Run(2);
    for (Process* player : {&arena.ada, &arena.bora})
    {
        messages = player->net->TakeMessages();
        ASSERT_EQ(messages.size(), 1U);
        EXPECT_EQ(messages[0].bytes, boom);
        EXPECT_FALSE(messages[0].reliable);
    }
}

TEST(RuntimeNetSession, EveryoneFollowsTheServerToAnotherScene)
{
    Arena arena;
    ASSERT_TRUE(arena.server.net->SetOwner(Process::Handle(kAda), arena.ada.net->LocalPlayer()));
    ASSERT_TRUE(arena.server.store.SetInt32(arena.server.context, "score", 9).Succeeded());
    arena.Run(5);
    for (Process* process : {&arena.server, &arena.ada, &arena.bora})
        (void)process->net->TakePlayerEvents();
    // Sent in the old scene: nobody may hear it in the new one.
    const std::vector<std::uint8_t> late{'l', 'a', 't', 'e'};
    EXPECT_TRUE(arena.ada.net->SendMessage(0, 7, late, true));

    arena.Enter(arena.server, "level-2.scene");
    (void)arena.server.script.SetPosition(Process::Handle(kCoin), {0.0F, 4.0F, 0.0F});
    EXPECT_EQ(arena.server.net->OwnerOf(Process::Handle(kAda)), 0U);
    const std::vector<std::uint8_t> hello{'h', 'i'};
    EXPECT_TRUE(arena.server.net->SendMessage(kNetEveryone, 2, hello, true));
    arena.Run(3);

    for (Process* player : {&arena.ada, &arena.bora})
    {
        ASSERT_TRUE(player->net->PendingScene());
        EXPECT_EQ(*player->net->PendingScene(), "level-2.scene");
        EXPECT_FALSE(player->net->Ready());
        // The old world stays as it was until this player switches.
        EXPECT_TRUE(Near(player->Position(kCoin), {0.0F, 1.0F, 5.0F}));
        arena.Enter(*player, *player->net->PendingScene());
        EXPECT_FALSE(player->net->PendingScene());
        EXPECT_TRUE(player->net->Ready());
    }
    arena.Run(40);

    EXPECT_TRUE(arena.server.net->TakeMessages().empty());
    for (Process* process : {&arena.server, &arena.ada, &arena.bora})
    {
        EXPECT_TRUE(Near(process->Position(kCoin), {0.0F, 4.0F, 0.0F}));
        // The new scene's behaviors meet both players again.
        const auto events = process->net->TakePlayerEvents();
        ASSERT_EQ(events.size(), 2U);
        EXPECT_TRUE(events[0].joined);
        EXPECT_EQ(events[1].player.name, "Bora");
        EXPECT_EQ(process->net->Players().size(), 2U);
    }
    for (Process* player : {&arena.ada, &arena.bora})
    {
        const auto messages = player->net->TakeMessages();
        ASSERT_EQ(messages.size(), 1U);
        EXPECT_EQ(messages[0].bytes, hello);
        EXPECT_EQ(player->net->OwnerOf(Process::Handle(kAda)), 0U);
    }

    // Play goes on as usual: shared values and the player's own character.
    ASSERT_TRUE(arena.server.store.SetInt32(arena.server.context, "score", 1).Succeeded());
    ASSERT_TRUE(arena.server.net->SetOwner(Process::Handle(kAda), arena.ada.net->LocalPlayer()));
    arena.Run(5);
    (void)arena.ada.script.SetPosition(Process::Handle(kAda), {0.2F, 0.0F, 0.0F});
    arena.Run(40);
    EXPECT_EQ(arena.ada.Score(), 1);
    EXPECT_TRUE(Near(arena.server.Position(kAda), {0.2F, 0.0F, 0.0F}));
    EXPECT_TRUE(Near(arena.bora.Position(kAda), {0.2F, 0.0F, 0.0F}));
}

TEST(RuntimeNetSession, FirstSceneFrameIncludesTheServersStartupChanges)
{
    Arena arena;
    arena.Enter(arena.server, "level-2.scene");
    (void)arena.server.script.SetPosition(Process::Handle(kCoin), {0.0F, 0.75F, 0.0F});
    ASSERT_TRUE(arena.server.store.SetInt32(arena.server.context, "score", 7).Succeeded());
    const auto owner = arena.ada.net->LocalPlayer();
    ASSERT_TRUE(arena.server.net->SetOwner(Process::Handle(kAda), owner));

    // One frame for the server to publish, one for the players to receive.
    arena.Run(2);
    for (Process* player : {&arena.ada, &arena.bora})
    {
        ASSERT_EQ(player->net->PendingScene(), std::optional<std::string>("level-2.scene"));
        EXPECT_FALSE(player->net->Ready());
        arena.Enter(*player, "level-2.scene");
        ASSERT_TRUE(player->net->Ready());
        EXPECT_TRUE(Near(player->Position(kCoin), {0.0F, 0.75F, 0.0F}));
        EXPECT_EQ(player->Score(), 7);
        EXPECT_EQ(player->net->OwnerOf(Process::Handle(kAda)), owner);
    }
}

TEST(RuntimeNetSession, LoadingCatchesUpImmediatelyThenLiveMovementGlides)
{
    Arena arena;
    arena.Enter(arena.server, "level-2.scene");
    arena.Run(2);
    ASSERT_TRUE(arena.ada.net->PendingScene());
    (void)arena.server.script.SetPosition(Process::Handle(kCoin), {1.0F, 0.0F, 0.0F});
    arena.Run(5);
    EXPECT_TRUE(Near(arena.ada.Position(kCoin), {0.0F, 1.0F, 5.0F}));
    arena.Enter(arena.ada, "level-2.scene");
    ASSERT_TRUE(arena.ada.net->Ready());
    EXPECT_TRUE(Near(arena.ada.Position(kCoin), {1.0F, 0.0F, 0.0F}));

    (void)arena.server.script.SetPosition(Process::Handle(kCoin), {2.0F, 0.0F, 0.0F});
    arena.Run(5);
    EXPECT_GT(arena.ada.Position(kCoin)[0], 1.0F);
    EXPECT_LT(arena.ada.Position(kCoin)[0], 2.0F);
}

TEST(RuntimeNetSession, SplitWorldWaitsForItsLastEntity)
{
    Arena arena;
    constexpr std::size_t count = 40;
    arena.Enter(arena.server, "large.scene", count);
    (void)arena.server.script.SetPosition(Process::Handle(kCoin), {0.5F, 0.0F, 0.0F});
    (void)arena.server.script.SetPosition(Process::Handle(count - 1), {1.5F, 0.0F, 0.0F});
    arena.Run(1);

    // Hand Ada one real datagram at a time, including the scene announcement.
    const auto address = Net::NetworkAddress("10.0.0.11", 50000).ToString();
    auto& inbox = arena.network.inboxes[address];
    auto packets = std::exchange(inbox, {});
    bool entered = false;
    bool sawPartialWorld = false;
    for (auto& packet : packets)
    {
        inbox.push_back(std::move(packet));
        arena.ada.net->BeginFrame(arena.now);
        if (arena.ada.net->PendingScene())
        {
            arena.Enter(arena.ada, "large.scene", count);
            entered = true;
        }
        if (!entered) continue;
        if (Near(arena.ada.Position(kCoin), {0.5F, 0.0F, 0.0F}) &&
            Near(arena.ada.Position(count - 1), {0.0F, 0.0F, 0.0F}))
        {
            sawPartialWorld = true;
            EXPECT_FALSE(arena.ada.net->Ready());
        }
    }
    ASSERT_TRUE(sawPartialWorld);
    EXPECT_TRUE(arena.ada.net->Ready());
    EXPECT_TRUE(Near(arena.ada.Position(count - 1), {1.5F, 0.0F, 0.0F}));
}

TEST(RuntimeNetSession, EmptySceneAllowsBothCurrentAndLatePlayersToStart)
{
    Arena arena;
    arena.Enter(arena.server, "empty.scene", 0);
    arena.Run(3);
    ASSERT_TRUE(arena.ada.net->PendingScene());
    arena.Enter(arena.ada, "empty.scene", 0);
    EXPECT_TRUE(arena.ada.net->Ready());

    Process cem(Client("Cem"), arena.network, "10.0.0.13");
    arena.JoinLate(cem);
    ASSERT_EQ(cem.net->PendingScene(), std::optional<std::string>("empty.scene"));
    arena.Enter(cem, "empty.scene", 0);
    EXPECT_TRUE(cem.net->Ready());
}

TEST(RuntimeNetSession, SaturatedReliableQueueRetriesTheInitialWorldAndState)
{
    for (const bool withScore : {false, true})
    {
        Arena arena;
        arena.Enter(arena.server, "busy.scene");
        (void)arena.server.script.SetPosition(Process::Handle(kCoin), {1.0F, 0.0F, 0.0F});
        if (withScore)
        {
            ASSERT_TRUE(arena.server.store.SetInt32(arena.server.context, "score", 11).Succeeded());
        }

        // The scene announcement is queued. Fill the remaining slots before
        // the first frame tries to send either state or the world.
        ASSERT_TRUE(arena.FillReliableQueue());
        arena.Run(60);
        ASSERT_TRUE(arena.ada.net->PendingScene());
        arena.Enter(arena.ada, "busy.scene");
        ASSERT_TRUE(arena.ada.net->Ready());
        EXPECT_TRUE(Near(arena.ada.Position(kCoin), {1.0F, 0.0F, 0.0F}));
        if (withScore)
        {
            EXPECT_EQ(arena.ada.Score(), 11);
        }
    }
}

TEST(RuntimeNetSession, FullOldSceneQueueCannotHideTheNextScene)
{
    Arena arena;
    ASSERT_TRUE(arena.FillReliableQueue());
    arena.Enter(arena.server, "next.scene");
    const auto owner = arena.bora.net->LocalPlayer();
    ASSERT_TRUE(arena.server.net->SetOwner(Process::Handle(kBora), owner));
    (void)arena.server.script.SetPosition(Process::Handle(kCoin), {0.0F, 2.0F, 0.0F});
    arena.Run(60);

    ASSERT_EQ(arena.ada.net->PendingScene(), std::optional<std::string>("next.scene"));
    arena.Enter(arena.ada, "next.scene");
    EXPECT_TRUE(arena.ada.net->Ready());
    EXPECT_TRUE(arena.ada.net->TakeMessages().empty());
    EXPECT_TRUE(Near(arena.ada.Position(kCoin), {0.0F, 2.0F, 0.0F}));
    EXPECT_EQ(arena.ada.net->OwnerOf(Process::Handle(kBora)), owner);
}

TEST(RuntimeNetSession, LatePlayerSeesTheServerStateAfterControlIsRevoked)
{
    Arena arena;
    const auto shared = Process::Handle(kCoin);
    const auto ada = arena.ada.net->LocalPlayer();
    ASSERT_TRUE(arena.server.net->SetOwner(shared, ada));
    arena.Run(5);
    ASSERT_TRUE(arena.server.net->SetOwner(shared, 0));
    (void)arena.server.script.SetPosition(shared, {0.0F, 3.0F, 5.0F});
    arena.Run(40);

    Process cem(Client("Cem"), arena.network, "10.0.0.13");
    arena.JoinLate(cem);
    ASSERT_TRUE(cem.net->Ready());
    EXPECT_FALSE(cem.net->SetOwner(shared, cem.net->LocalPlayer()));
    EXPECT_FALSE(arena.ada.net->SetOwner(shared, ada));
    for (Process* peer : {&arena.ada, &arena.bora, &cem})
    {
        EXPECT_EQ(peer->net->OwnerOf(shared), 0U);
        EXPECT_FALSE(peer->net->RunsBehaviorsOn(shared));
        EXPECT_TRUE(Near(peer->Position(kCoin), {0.0F, 3.0F, 5.0F}));
    }
    EXPECT_TRUE(arena.server.net->RunsBehaviorsOn(shared));
}

TEST(RuntimeNetSession, LatePlayerJoinsTheSceneBeingPlayed)
{
    Arena arena;
    arena.Enter(arena.server, "level-2.scene");
    (void)arena.server.script.SetPosition(Process::Handle(kCoin), {0.0F, 4.0F, 0.0F});
    ASSERT_TRUE(arena.server.store.SetInt32(arena.server.context, "score", 4).Succeeded());
    ASSERT_TRUE(arena.server.net->SetOwner(Process::Handle(kAda), arena.ada.net->LocalPlayer()));
    arena.Run(3);
    // The server may move on before a player followed the first time.
    arena.Enter(arena.server, "level-3.scene");
    (void)arena.server.script.SetPosition(Process::Handle(kCoin), {0.0F, 6.0F, 0.0F});
    ASSERT_TRUE(arena.server.store.SetInt32(arena.server.context, "score", 6).Succeeded());
    const auto owner = arena.bora.net->LocalPlayer();
    ASSERT_TRUE(arena.server.net->SetOwner(Process::Handle(kBora), owner));
    arena.Run(3);
    EXPECT_EQ(arena.ada.net->PendingScene(), std::optional<std::string>("level-2.scene"));
    arena.Enter(arena.ada, "level-2.scene");
    EXPECT_FALSE(arena.ada.net->Ready());
    EXPECT_EQ(arena.ada.Score(), 4);
    EXPECT_TRUE(Near(arena.ada.Position(kCoin), {0.0F, 4.0F, 0.0F}));
    EXPECT_EQ(arena.ada.net->PendingScene(), std::optional<std::string>("level-3.scene"));
    arena.Enter(arena.ada, "level-3.scene");
    EXPECT_TRUE(arena.ada.net->Ready());
    EXPECT_TRUE(Near(arena.ada.Position(kCoin), {0.0F, 6.0F, 0.0F}));
    EXPECT_EQ(arena.ada.Score(), 6);
    EXPECT_EQ(arena.ada.net->OwnerOf(Process::Handle(kAda)), 0U);
    EXPECT_EQ(arena.ada.net->OwnerOf(Process::Handle(kBora)), owner);

    Process cem(Client("Cem"), arena.network, "10.0.0.13");
    arena.JoinLate(cem);
    ASSERT_EQ(cem.net->PendingScene(), std::optional<std::string>("level-3.scene"));
    EXPECT_FALSE(cem.net->Ready());
    arena.Enter(cem, "level-3.scene");
    EXPECT_TRUE(cem.net->Ready());
    EXPECT_TRUE(Near(cem.Position(kCoin), {0.0F, 6.0F, 0.0F}));
    EXPECT_EQ(cem.Score(), 6);
    EXPECT_EQ(cem.net->OwnerOf(Process::Handle(kAda)), 0U);
    EXPECT_EQ(cem.net->OwnerOf(Process::Handle(kBora)), owner);
}

TEST(RuntimeNetSession, LeavingPlayerHandsTheirCharacterBack)
{
    Arena arena;
    const auto boraId = arena.bora.net->LocalPlayer();
    ASSERT_TRUE(arena.server.net->SetOwner(Process::Handle(kBora), boraId));
    arena.Run(5);
    (void)arena.server.net->TakePlayerEvents();

    arena.bora.net->Stop();
    arena.Run(5);

    EXPECT_EQ(arena.server.net->Players().size(), 1U);
    EXPECT_EQ(arena.server.net->OwnerOf(Process::Handle(kBora)), 0U);
    EXPECT_TRUE(arena.server.net->RunsBehaviorsOn(Process::Handle(kBora)));
    const auto events = arena.server.net->TakePlayerEvents();
    ASSERT_EQ(events.size(), 1U);
    EXPECT_FALSE(events[0].joined);
    EXPECT_EQ(events[0].player.name, "Bora");
    EXPECT_EQ(arena.ada.net->Players().size(), 1U);

    // The remaining player keeps receiving state and the server now moves
    // the character that the departing player handed back.
    ASSERT_TRUE(arena.server.store.SetInt32(arena.server.context, "score", 9).Succeeded());
    (void)arena.server.script.SetPosition(Process::Handle(kBora), {2.0F, 0.0F, 0.0F});
    arena.Run(40);
    EXPECT_FALSE(arena.ada.net->Ended().has_value());
    EXPECT_EQ(arena.ada.Score(), 9);
    EXPECT_EQ(arena.ada.net->OwnerOf(Process::Handle(kBora)), 0U);
    EXPECT_TRUE(Near(arena.ada.Position(kBora), {2.0F, 0.0F, 0.0F}));
}

TEST(RuntimeNetSession, ClosingServerEndsThePlayersGame)
{
    Arena arena;
    arena.server.net->Stop();
    arena.Run(3);
    ASSERT_TRUE(arena.ada.net->Ended().has_value());
    EXPECT_FALSE(arena.ada.net->EndedBeforeJoining());
}

TEST(RuntimeNetSession, ScriptsSeePlayersBeforeTheirMessages)
{
    Arena arena;
    const auto ada = arena.ada.net->LocalPlayer();
    ISagaScriptNetPortCheck(*arena.server.net);
    const std::vector<std::uint8_t> hello{'h', 'i'};
    EXPECT_TRUE(arena.ada.net->SendBytes(0, 3, hello, true));
    arena.Run(3);

    Scripting::ScriptNetEvent event;
    ASSERT_TRUE(arena.server.net->NextEvent(event));
    EXPECT_EQ(event.kind, Scripting::ScriptNetEventKind::PlayerJoined);
    EXPECT_EQ(event.player, ada);
    EXPECT_EQ(arena.server.net->PlayerName(event.player), "Ada");
    ASSERT_TRUE(arena.server.net->NextEvent(event));
    EXPECT_EQ(event.kind, Scripting::ScriptNetEventKind::PlayerJoined);
    ASSERT_TRUE(arena.server.net->NextEvent(event));
    EXPECT_EQ(event.kind, Scripting::ScriptNetEventKind::Message);
    EXPECT_EQ(event.player, ada);
    EXPECT_EQ(event.channel, 3);
    EXPECT_EQ(event.bytes, hello);
    EXPECT_FALSE(arena.server.net->NextEvent(event));

    EXPECT_EQ(arena.server.net->NetRole(), Scripting::ScriptNetRole::Server);
    EXPECT_EQ(arena.ada.net->NetRole(), Scripting::ScriptNetRole::Client);
    EXPECT_EQ(arena.server.net->PlayerIds().size(), 2U);
    EXPECT_TRUE(arena.server.net->PlayerName(999).empty());
}

TEST(RuntimeNetSession, OfflineRunsEverythingAndSendsNothing)
{
    SimNetwork network;
    RuntimeNetOptions offline;
    Process single(offline, network, "10.0.0.1");
    EXPECT_TRUE(single.net->Ready());
    EXPECT_TRUE(single.net->RunsBehaviorsOn(Process::Handle(kAda)));
    EXPECT_TRUE(single.net->RunsBehaviorsOn("coin"));
    single.net->BeginFrame(1000);
    single.net->EndFrame(1016, 0.016);
    EXPECT_TRUE(network.inboxes.empty());
}

TEST(RuntimeNetSession, ServerAndClientRecordTheirOwnWorldAndPlayerState)
{
    using namespace SagaEngine::Replay;
    Arena arena(true);
    EXPECT_EQ(arena.bora.net->Recording(), nullptr);
    const auto ada = arena.ada.net->LocalPlayer();
    ASSERT_TRUE(arena.server.net->SetOwner(Process::Handle(kAda), ada));
    ASSERT_TRUE(arena.server.store.SetInt32(arena.server.context, "score", 42).Succeeded());
    arena.Run(10);
    for (auto* process : {&arena.server, &arena.ada})
    {
        ASSERT_EQ(process->net->FinishRecording(process->script), WorldRecordResult::Ok);
        MultiplayerRecording tape;
        ASSERT_EQ(tape.Decode(process->net->Recording()->Encode()), WorldRecordResult::Ok);
        EXPECT_EQ(tape.GameIdentity(), "coin-rush-1");
        const auto last = *tape.Worlds().TickAt(tape.Worlds().FrameCount() - 1);
        const auto* frame = tape.At(last);
        ASSERT_NE(frame, nullptr);
        EXPECT_EQ(frame->localPlayer, process == &arena.server ? 0u : ada);
        EXPECT_EQ(frame->players.size(), 2u);
        ASSERT_EQ(frame->owners.size(), 1u);
        EXPECT_EQ(frame->owners[0].player, ada);
        EXPECT_EQ(frame->owners[0].entity, Process::Handle(kAda).value);
        ASSERT_EQ(frame->state.size(), 1u);
        EXPECT_EQ(std::get<std::int32_t>(frame->state[0].value), 42);
        const auto restored = tape.Worlds().Restore(last);
        ASSERT_TRUE(restored);
        EXPECT_EQ(restored->Serialize(), process->state.Serialize());
    }
    EXPECT_TRUE(arena.server.net->Recording()->At(6)->owners.empty());
    EXPECT_EQ(arena.server.net->Recording()->Worlds().TickAt(4), 19u);
}

TEST(RuntimeNetSession, RecordsMetadataEvenAfterScriptsConsumeMessagesAndPlayerEvents)
{
    using namespace SagaEngine::Replay;
    Arena arena(true);
    const auto ada = arena.ada.net->LocalPlayer();
    const auto bora = arena.bora.net->LocalPlayer();
    EXPECT_EQ(arena.server.net->TakePlayerEvents().size(), 2u);
    const std::string secret = "not-part-of-the-capture";
    const std::vector<std::uint8_t> payload(secret.begin(), secret.end());
    ASSERT_TRUE(arena.ada.net->SendMessage(0, 8, payload, true));
    arena.Run(3);
    auto messages = arena.server.net->TakeMessages();
    ASSERT_EQ(messages.size(), 1u);
    EXPECT_EQ(messages[0].bytes, payload);
    arena.bora.net->Stop();
    arena.Run(5);
    ASSERT_EQ(arena.server.net->FinishRecording(arena.server.script), WorldRecordResult::Ok);
    const auto& tape = *arena.server.net->Recording();
    const auto events = tape.Events(0, 17);
    ASSERT_EQ(events.size(), 4u);
    EXPECT_EQ(events[0].kind, NetEventKind::Joined);
    EXPECT_EQ(events[1].kind, NetEventKind::Joined);
    EXPECT_EQ(events[2].kind, NetEventKind::Received);
    EXPECT_EQ(events[2].peer, ada);
    EXPECT_EQ(events[2].channel, 8u);
    EXPECT_EQ(events[2].bytes, payload.size());
    EXPECT_TRUE(events[2].reliable);
    EXPECT_EQ(events[3].kind, NetEventKind::Left);
    EXPECT_EQ(events[3].peer, bora);
    const auto encoded = tape.Encode();
    EXPECT_EQ(std::search(encoded.begin(), encoded.end(), payload.begin(), payload.end()), encoded.end());
    ASSERT_EQ(arena.ada.net->FinishRecording(arena.ada.script), WorldRecordResult::Ok);
    const auto sent = arena.ada.net->Recording()->Events(0, UINT32_MAX);
    EXPECT_TRUE(std::any_of(sent.begin(), sent.end(), [](const auto& e) {
        return e.kind == NetEventKind::Sent && e.channel == 8 && e.peer == 0;
    }));
}

TEST(RuntimeNetSession, RecordingLimitKeepsTheLastCompleteSnapshot)
{
    using namespace SagaEngine::Replay;
    Arena arena;
    auto& server = arena.server;
    ASSERT_TRUE(server.net->BeginRecording(10));
    for (std::size_t i = 0; i <= WorldRecording::kMaxFrames; ++i)
        server.net->RecordTick(server.script);
    EXPECT_EQ(server.net->FinishRecording(server.script), WorldRecordResult::LimitReached);
    const auto& worlds = server.net->Recording()->Worlds();
    EXPECT_EQ(worlds.FrameCount(), WorldRecording::kMaxFrames);
    ASSERT_TRUE(worlds.RestoreCheckpoint(worlds.FrameCount() - 1));
    EXPECT_TRUE(server.net->Ready());
}

TEST(RuntimeNetSession, RejectsWrongWorldAndOfflineRecording)
{
    using namespace SagaEngine::Replay;
    Arena arena;
    Process single({}, arena.network, "10.0.0.20");
    EXPECT_FALSE(single.net->BeginRecording(60));
    EXPECT_FALSE(arena.ada.net->BeginRecording(0));
    ASSERT_TRUE(arena.ada.net->BeginRecording(60));
    EXPECT_FALSE(arena.ada.net->BeginRecording(60));
    arena.ada.net->RecordTick(arena.server.script);
    EXPECT_EQ(arena.ada.net->FinishRecording(arena.ada.script), WorldRecordResult::InvalidWorld);
    EXPECT_EQ(arena.ada.net->Recording()->Worlds().FrameCount(), 0u);
}

} // namespace

// ─── What it costs ──────────────────────────────────────────────────────────

const RuntimeNetCostLine* FindCost(const RuntimeNetCostReport& report, RuntimeNetCostKind kind,
                                   const std::string& entityId)
{
    for (const auto& line : report.lines)
        if (line.kind == kind && line.entityId == entityId) return &line;
    return nullptr;
}

TEST(RuntimeNetSession, CostNamesTheObjectAndBehaviorThatSend)
{
    Arena arena;
    const std::vector<std::pair<std::string, std::string>> names{
        {"floor", "Floor"}, {"coin", "Coin"}, {"ada", "Ada"}, {"bora", "Bora"}};
    const auto lookup = [&names](std::size_t index) -> std::pair<std::string, std::string>
    { return index < names.size() ? names[index] : std::pair<std::string, std::string>{}; };
    arena.server.net->MeasureCost({}, lookup);
    arena.ada.net->MeasureCost({}, lookup);

    // The coin spins every frame and the rules tell everyone the time left;
    // the floor never changes.
    std::vector<std::uint8_t> timeLeft(12, 7);
    const Scripting::ScriptNetSender rules{Process::Handle(kFloor), kBehavior};
    for (int frame = 0; frame < 140; ++frame)
    {
        const float x = static_cast<float>(frame) * 0.1F;
        (void)arena.server.script.SetPosition(Process::Handle(kCoin), {x, 1.0F, 5.0F});
        EXPECT_TRUE(arena.server.net->SendBytesFrom(rules, Scripting::kScriptEveryPlayer, 0,
                                                    timeLeft, true));
        arena.Run(1);
    }

    const auto& report = arena.server.net->Cost()->Latest();
    EXPECT_EQ(report.role, "server");
    EXPECT_EQ(report.players, 2U);
    EXPECT_GT(report.wireBytesPerSecond, report.partsBytesPerSecond * 0.5);

    // The world goes out at most 30 times a second; with 16 ms frames that
    // is every third frame. Each time the coin costs both players an index,
    // the field bits and a position: 15 bytes.
    const auto* coin = FindCost(report, RuntimeNetCostKind::World, "coin");
    ASSERT_NE(coin, nullptr);
    EXPECT_EQ(coin->entityName, "Coin");
    EXPECT_EQ(coin->detail, "position");
    EXPECT_FALSE(coin->playerOwned); // nobody moves the coin but the server
    EXPECT_EQ(coin->recipients, 2U);
    EXPECT_NEAR(coin->sendsPerSecond, 1000.0 / 48.0, 2.0);
    EXPECT_NEAR(coin->bytesPerSecond, coin->sendsPerSecond * 2 * 15, 1.0);
    EXPECT_EQ(FindCost(report, RuntimeNetCostKind::World, "floor"), nullptr);

    // The rules' RPC goes out every frame (62 a second) to both players.
    const auto* rpc = FindCost(report, RuntimeNetCostKind::Rpc, "floor");
    ASSERT_NE(rpc, nullptr);
    EXPECT_EQ(rpc->behavior, kBehavior);
    EXPECT_EQ(rpc->recipients, 2U);
    EXPECT_NEAR(rpc->sendsPerSecond, 62.5, 3.0);
    EXPECT_NEAR(rpc->bytesPerSecond, rpc->sendsPerSecond * 2 * 12, 1.0);
    // Most expensive first.
    EXPECT_EQ(&report.lines.front(), rpc);

    // A player measures what it sends to the server: its own character.
    EXPECT_EQ(arena.ada.net->Cost()->Latest().role, "player");
}

TEST(RuntimeNetCost, ReportIsJsonBesideTheResult)
{
    EXPECT_EQ(RuntimeNetCostMeter::ReportPathFor("/b/play/result-v1.player-2.json", "player-2"),
              std::filesystem::path("/b/play/net-cost.player-2.json"));
    EXPECT_EQ(RuntimeNetCostMeter::ReportPathFor("/b/play/result-v1.json", ""),
              std::filesystem::path("/b/play/net-cost.json"));

    RuntimeNetCostMeter meter({}, "server", 30);
    meter.SetEntityLookup([](std::size_t) -> std::pair<std::string, std::string>
    { return {"score_board", "Score \"Board\""}; });
    (void)meter.Tick(0, 2, 0);
    meter.Count(RuntimeNetCostKind::Shared, 0, "Game.Rules", "Screen.Text", 40, 1, 0, 1);
    meter.Count(RuntimeNetCostKind::Shared, 0, "Game.Rules", "Screen.Text", 40, 1, 0, 1);
    EXPECT_FALSE(meter.Tick(999, 2, 500));
    EXPECT_TRUE(meter.Tick(1000, 2, 1000));
    const auto& line = meter.Latest().lines.at(0);
    EXPECT_EQ(line.recipients, 2U);       // one pass to two players
    EXPECT_DOUBLE_EQ(line.sendsPerSecond, 1.0);
    EXPECT_DOUBLE_EQ(line.bytesPerSecond, 80.0);
    EXPECT_DOUBLE_EQ(meter.Latest().wireBytesPerSecond, 1000.0);
    const auto json = RuntimeNetCostMeter::ToJson(meter.Latest());
    EXPECT_NE(json.find("\"format\":\"saga.net-cost/1\""), std::string::npos);
    EXPECT_NE(json.find("\"name\":\"Score \\\"Board\\\"\""), std::string::npos);
    EXPECT_NE(json.find("\"kind\":\"shared\""), std::string::npos);
}

namespace
{
/// A process running a whole scene world, as SagaRuntime does.
struct SceneProcess
{
    SceneProcess(const SagaRuntime::Play::RuntimeSceneArtifact& scene, RuntimeNetOptions options,
                 SimNetwork& network, const std::string& address)
        : world(scene, options.role == RuntimeNetRole::Offline)
        , store(RuntimeStateStore::TypedWritePolicy{})
    {
        net = std::make_unique<RuntimeNetSession>(options, world.Script(), world.EntityCount(), store,
                                                  "stored-copies-1");
        const auto port = options.role == RuntimeNetRole::Server ? options.port : std::uint16_t{50000};
        const auto error = net->Start(std::make_unique<SimSocket>(network, Net::NetworkAddress(address, port)));
        EXPECT_FALSE(error.has_value()) << error.value_or("");
    }

    /// What the frame loop does around the scripts.
    void ShareCopies()
    {
        std::vector<std::pair<std::uint32_t, std::vector<Scripting::ScriptEntityHandle>>> owners;
        if (net->IsServer())
            for (const auto& arrival : net->TakeArrivals())
            {
                if (arrival.joined) owners.emplace_back(arrival.player.id, world.AddPlayer(arrival.player.id));
                else world.RemovePlayer(arrival.player.id);
            }
        for (const auto& copy : world.TakeStoredCopies())
            if (net->IsServer()) (void)net->ShareCopy(copy.source, copy.entities);
        for (const auto& [player, tops] : owners)
            for (const auto top : tops) (void)net->SetOwner(top, player);
    }

    std::array<float, 3> Position(std::size_t index) const
    {
        const auto p = world.Script().GetPosition(RuntimeWorld::HandleAt(index)).position;
        return {p.x, p.y, p.z};
    }

    RuntimeWorld world;
    RuntimeStateStore store;
    std::unique_ptr<RuntimeNetSession> net;
};
} // namespace

TEST(RuntimeNetSession, EachPlayerGetsTheirOwnCopyOfThePlayerTemplate)
{
    namespace Play = SagaRuntime::Play;
    using Place = Play::RuntimeScenePlace;
    Play::RuntimeSceneArtifact scene;
    scene.schemaVersion = 3;
    scene.entities.push_back({.entityId = "floor", .name = "Floor", .kind = "Part"});
    Play::RuntimeSceneEntity west{.entityId = "west", .name = "West", .kind = "PlayerStart"};
    west.transform.position = {-4.0, 0.0, 0.0};
    Play::RuntimeSceneEntity east{.entityId = "east", .name = "East", .kind = "PlayerStart"};
    east.transform.position = {4.0, 0.0, 0.0};
    scene.entities.push_back(west);
    scene.entities.push_back(east);
    scene.entities.push_back({.entityId = "hero", .name = "Hero", .kind = "Character",
                              .place = Place::PlayerTemplate});
    scene.entities.push_back({.entityId = "hat", .name = "Hat", .kind = "Part",
                              .place = Place::PlayerTemplate, .parentEntityId = "hero"});
    Play::RuntimeSceneEntity gem{.entityId = "gem", .name = "Gem", .kind = "Part",
                                 .place = Place::ServerStorage};
    gem.transform.position = {0.0, 2.0, 0.0};
    scene.entities.push_back(gem);
    constexpr std::size_t kSceneEntities = 6;

    SimNetwork network;
    SceneProcess server(scene, Server(), network, "10.0.0.1");
    SceneProcess ada(scene, Client("Ada"), network, "10.0.0.11");
    SceneProcess bora(scene, Client("Bora"), network, "10.0.0.12");
    std::uint32_t now = 1000;
    const auto run = [&](int frames)
    {
        for (int frame = 0; frame < frames; ++frame)
        {
            now += 16;
            for (SceneProcess* process : {&ada, &bora, &server})
            {
                process->net->BeginFrame(now);
                process->ShareCopies();
                process->net->EndFrame(now, 0.016);
            }
        }
    };
    run(40); // Others' characters glide to where the server puts them.
    ASSERT_TRUE(ada.net->Ready());
    ASSERT_TRUE(bora.net->Ready());

    // Two heroes with their hats, one for each player, at the two starts.
    const auto adaId = ada.net->LocalPlayer();
    const auto boraId = bora.net->LocalPlayer();
    for (SceneProcess* process : {&server, &ada, &bora})
    {
        ASSERT_EQ(process->world.EntityCount(), kSceneEntities + 4);
        EXPECT_EQ(process->net->SharedEntityCount(), kSceneEntities + 4);
        EXPECT_FALSE(process->world.IsActive(3)); // the template itself stays stored
        for (std::size_t index = kSceneEntities; index < kSceneEntities + 4; ++index)
        {
            EXPECT_TRUE(process->world.IsActive(index));
            EXPECT_TRUE(process->world.IsVisible(index));
        }
        // Hats ride on their heroes.
        EXPECT_EQ(process->world.Script().Parent(RuntimeWorld::HandleAt(kSceneEntities + 1)).value,
                  RuntimeWorld::HandleAt(kSceneEntities).value);
        const auto first = process->net->OwnerOf(RuntimeWorld::HandleAt(kSceneEntities));
        const auto second = process->net->OwnerOf(RuntimeWorld::HandleAt(kSceneEntities + 2));
        EXPECT_TRUE((first == adaId && second == boraId) || (first == boraId && second == adaId));
        EXPECT_TRUE(Near(process->Position(kSceneEntities), {-4.0F, 0.0F, 0.0F}, 0.01F));
        EXPECT_TRUE(Near(process->Position(kSceneEntities + 2), {4.0F, 0.0F, 0.0F}, 0.01F));
    }

    // Ada moves her own hero; the server and Bora see it.
    const auto adaHero = ada.net->OwnerOf(RuntimeWorld::HandleAt(kSceneEntities)) == adaId
        ? kSceneEntities : kSceneEntities + 2;
    const std::array<float, 3> moved = adaHero == kSceneEntities
        ? std::array<float, 3>{-3.0F, 0.0F, 1.0F} : std::array<float, 3>{3.0F, 0.0F, 1.0F};
    (void)ada.world.Script().SetPosition(RuntimeWorld::HandleAt(adaHero), {moved[0], moved[1], moved[2]});
    run(40);
    EXPECT_TRUE(Near(server.Position(adaHero), moved));
    EXPECT_TRUE(Near(bora.Position(adaHero), moved, 0.01F));

    // A copy the server's rules make of a stored object reaches the players.
    const auto copy = server.world.Script().CloneEntity(server.world.Handle("gem"));
    ASSERT_TRUE(copy.Succeeded());
    run(10);
    for (SceneProcess* process : {&ada, &bora})
    {
        ASSERT_EQ(process->world.EntityCount(), kSceneEntities + 5);
        EXPECT_TRUE(process->world.IsActive(kSceneEntities + 4));
        EXPECT_TRUE(Near(process->Position(kSceneEntities + 4), {0.0F, 2.0F, 0.0F}));
        EXPECT_EQ(process->net->OwnerOf(RuntimeWorld::HandleAt(kSceneEntities + 4)), 0U);
        EXPECT_FALSE(process->world.IsActive(5)); // the stored gem stays stored
    }

    // A player joining late gets every copy and a hero of their own.
    SceneProcess cem(scene, Client("Cem"), network, "10.0.0.13");
    for (int frame = 0; frame < 20; ++frame)
    {
        run(1);
        cem.net->BeginFrame(now);
        cem.ShareCopies();
        cem.net->EndFrame(now, 0.016);
    }
    ASSERT_TRUE(cem.net->Ready());
    ASSERT_EQ(cem.world.EntityCount(), kSceneEntities + 7);
    EXPECT_EQ(cem.net->OwnerOf(RuntimeWorld::HandleAt(kSceneEntities + 5)), cem.net->LocalPlayer());
    EXPECT_TRUE(Near(cem.Position(adaHero), moved));
    EXPECT_TRUE(cem.world.IsActive(kSceneEntities + 4));
    // Starts are taken in turn: the third player stands at the first again.
    EXPECT_TRUE(Near(cem.Position(kSceneEntities + 5), {-4.0F, 0.0F, 0.0F}, 0.01F));
    EXPECT_EQ(ada.world.EntityCount(), kSceneEntities + 7);

    // Bora leaves: their hero goes, for everyone.
    const auto boraHero = adaHero == kSceneEntities ? kSceneEntities + 2 : kSceneEntities;
    bora.net->Stop();
    for (int frame = 0; frame < 20; ++frame)
    {
        now += 16;
        for (SceneProcess* process : {&ada, &cem, &server})
        {
            process->net->BeginFrame(now);
            process->ShareCopies();
            process->net->EndFrame(now, 0.016);
        }
    }
    EXPECT_TRUE(server.world.IsDestroyed(boraHero));
    EXPECT_TRUE(ada.world.IsDestroyed(boraHero));
    EXPECT_TRUE(cem.world.IsDestroyed(boraHero));
    EXPECT_FALSE(ada.world.IsDestroyed(adaHero));
}
