// SPDX-License-Identifier: MPL-2.0
/// @file RuntimeNetSessionTests.cpp
/// @brief A server and two players keeping one arena in step.
///
/// Three worlds, as three SagaRuntime processes would have them, talk over
/// a simulated network. The arena has a floor, a coin and two characters.

#include "RuntimeNetSession.h"
#include "RuntimeNetSessionTestsSupport.h"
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
using namespace RuntimeNetSessionTestsSupport;

namespace
{
using namespace SagaRuntimeApp;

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

} // namespace
