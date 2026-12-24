// SPDX-License-Identifier: MPL-2.0

#include "SagaEditor/Play/LocalSession.h"

#include "SagaEngine/ECS/StandardComponents.h"
#include "SagaEngine/Replay/MultiplayerRecording.h"

#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>

namespace
{
using namespace SagaEditor;

LocalPlaySession ServerPlay(bool playing, std::uint32_t joined)
{
    LocalPlaySession session;
    session.playSessionId = "editor-play-1";
    session.playing = playing;
    session.starting = !playing;
    session.players = 2;
    session.playersJoined = joined;
    return session;
}
} // namespace

TEST(LocalSessionTests, AServerPlayIsTheServerAndEachPlayerWindow)
{
    EXPECT_TRUE(LocalSessionProcesses({}).empty()) << "nothing while the game is not playing";
    const auto starting = LocalSessionProcesses(ServerPlay(false, 0));
    ASSERT_EQ(starting.size(), 3U);
    EXPECT_EQ(starting[0].name, "Server");
    EXPECT_EQ(starting[0].state, "Starting");
    EXPECT_TRUE(starting[0].server);
    EXPECT_FALSE(starting[0].ready);
    EXPECT_EQ(starting[2].name, "Player 2");
    EXPECT_EQ(starting[2].state, "Joining");

    const auto running = LocalSessionProcesses(ServerPlay(true, 1));
    EXPECT_EQ(running[0].state, "Running");
    EXPECT_TRUE(running[0].ready);
    EXPECT_EQ(running[1].state, "Connected");
    EXPECT_EQ(running[2].state, "Joining");

    LocalPlaySession alone;
    alone.playing = true;
    const auto game = LocalSessionProcesses(alone);
    ASSERT_EQ(game.size(), 1U);
    EXPECT_EQ(game[0].name, "Game") << "a single-player Play is one process";
}

TEST(LocalSessionTests, TheLogKeepsWhatHappenedToEachProcessAndWhen)
{
    LocalSessionLog log;
    EXPECT_FALSE(log.Observe({}, 1.0)) << "nothing happens before Play";
    EXPECT_TRUE(log.Observe(ServerPlay(false, 0), 10.0));
    EXPECT_FALSE(log.Observe(ServerPlay(false, 0), 10.5)) << "the same state adds nothing";
    EXPECT_TRUE(log.Observe(ServerPlay(true, 0), 12.0));
    EXPECT_TRUE(log.Observe(ServerPlay(true, 2), 13.4)) << "both players joined between two looks";
    LocalPlaySession stopped;
    stopped.playSessionId = "editor-play-1";
    EXPECT_TRUE(log.Observe(stopped, 20.0));

    const auto& events = log.Events();
    ASSERT_EQ(events.size(), 5U);
    EXPECT_EQ(events[0].process, "Server");
    EXPECT_EQ(events[0].event, "Starting");
    EXPECT_DOUBLE_EQ(events[0].seconds, 0.0) << "times count from the start of the Play";
    EXPECT_EQ(events[1].event, "Running");
    EXPECT_DOUBLE_EQ(events[1].seconds, 2.0);
    EXPECT_EQ(events[2].process, "Player 1");
    EXPECT_EQ(events[2].event, "Joined");
    EXPECT_EQ(events[2].value, "1 of 2");
    EXPECT_EQ(events[3].process, "Player 2");
    EXPECT_EQ(events[4].process, "Server");
    EXPECT_EQ(events[4].event, "Stopped");
    EXPECT_EQ(LocalSessionTime(events[4].seconds), "0:10");

    // The list stays after the Play, and a new Play starts it again.
    EXPECT_FALSE(log.Observe(stopped, 30.0));
    EXPECT_EQ(log.Events().size(), 5U);
    auto next = ServerPlay(true, 0);
    next.playSessionId = "editor-play-2";
    EXPECT_TRUE(log.Observe(next, 40.0));
    ASSERT_EQ(log.Events().size(), 2U);
    EXPECT_EQ(log.PlaySessionId(), "editor-play-2");
}

TEST(LocalSessionTests, TheNetworkTableFollowsOneObjectWhenOneIsChosen)
{
    NetworkCostView cost;
    cost.items.push_back({"door", "OpeningDoor", "DoorController", "Movement", "Server", 3100, 20, 2});
    cost.items.push_back({"coin", "Coin", "", "Shared value", "Server", 64, 1, 2});
    EXPECT_EQ(LocalSessionNetworkRows(cost, "").size(), 2U);
    const auto door = LocalSessionNetworkRows(cost, "door");
    ASSERT_EQ(door.size(), 1U);
    EXPECT_EQ(door[0].name, "OpeningDoor");
    EXPECT_TRUE(LocalSessionNetworkRows(cost, "lamp").empty());
    EXPECT_EQ(LocalSessionTime(3725), "1:02:05");
}

TEST(LocalSessionTests, TheRecordingsOfAPlaySayWhatEachProcessKeptInStepByTick)
{
    using namespace SagaEngine;
    namespace fs = std::filesystem;
    ECS::EnsureStandardComponentsRegistered();
    ECS::WorldState world;
    (void)world.CreateEntity();
    const auto folder = fs::temp_directory_path() / ("saga-local-session-" +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directories(folder);
    const auto server = folder / "net-record.saganet";
    const auto player = folder / "net-record.player-1.saganet";
    EXPECT_EQ(LocalSessionRecordingProcess(server), "Server");
    EXPECT_EQ(LocalSessionRecordingProcess(player), "Player 1");

    // The server publishes that the door is closed, then open; the player
    // joins between the two and receives it.
    Replay::MultiplayerRecording host("game", 60);
    Replay::NetCheckpoint frame;
    frame.state = {{4, "OpeningDoor", "open", false}, {1, "Game.Score", "text", std::string("Ready")}};
    ASSERT_EQ(host.Capture(410, world, frame), Replay::WorldRecordResult::Ok);
    const Replay::NetEvent joined[]{{411, Replay::NetEventKind::Joined, 2},
                                    {411, Replay::NetEventKind::Sent, 2, 0, 1, 40}};
    ASSERT_EQ(host.Capture(412, world, frame, joined), Replay::WorldRecordResult::Ok);
    frame.state[0].value = true;
    ASSERT_EQ(host.Capture(418, world, frame), Replay::WorldRecordResult::Ok);
    ASSERT_EQ(host.Save(server), Replay::WorldRecordResult::Ok);
    Replay::MultiplayerRecording client("game", 60);
    Replay::NetCheckpoint seen;
    seen.localPlayer = 2;
    seen.state = {{4, "OpeningDoor", "open", true}};
    ASSERT_EQ(client.Capture(420, world, seen), Replay::WorldRecordResult::Ok);
    ASSERT_EQ(client.Save(player), Replay::WorldRecordResult::Ok);

    const auto read = ReadLocalSessionRecordings({server, player, folder / "net-record.player-2.saganet"});
    ASSERT_EQ(read.events.size(), 5U);
    EXPECT_EQ(read.events[0].tick, 410U);
    EXPECT_EQ(read.events[0].process, "Server");
    EXPECT_EQ(read.events[0].object, "OpeningDoor");
    EXPECT_EQ(read.events[0].event, "State published");
    EXPECT_EQ(read.events[0].value, "open = false");
    EXPECT_EQ(read.events[1].object, "Game.Score");
    EXPECT_EQ(read.events[1].value, "text = Ready");
    EXPECT_EQ(read.events[2].tick, 411U);
    EXPECT_EQ(read.events[2].event, "Player joined") << "messages stay on the Network tab";
    EXPECT_EQ(read.events[3].tick, 418U) << "an unchanged value is not repeated";
    EXPECT_EQ(read.events[3].value, "open = true");
    EXPECT_EQ(read.events[4].process, "Player 1");
    EXPECT_EQ(read.events[4].event, "State received");
    ASSERT_EQ(read.problems.size(), 1U);
    EXPECT_EQ(read.problems[0], "Player 2 saved no recording.");
    EXPECT_FALSE(read.cut);
    fs::remove_all(folder);
}
