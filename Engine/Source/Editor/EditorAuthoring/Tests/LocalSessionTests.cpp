// SPDX-License-Identifier: MPL-2.0

#include "SagaEditor/Play/LocalSession.h"

#include <gtest/gtest.h>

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
