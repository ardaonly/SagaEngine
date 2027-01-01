// SPDX-License-Identifier: MPL-2.0
/// @file RuntimeNetSessionSceneTests.cpp
/// @brief Networked Play tests for messages, scenes, late players, recording and
///        costs.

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

using namespace SagaRuntimeApp;

/// Scripts reach the session only through its script port.
void ISagaScriptNetPortCheck(Scripting::ISagaScriptNetPort& port) { (void)port; }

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
