// SPDX-License-Identifier: MPL-2.0
/// @file NetworkCostTests.cpp
/// @brief The editor reads what the game measured and flags what is expensive.

#include "SagaEditor/Play/NetworkCost.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>

namespace
{
using namespace SagaEditor;

// What SagaRuntime --net-cost writes on a server with two players: a coin
// that spins every frame, the rules telling everyone the time with an RPC,
// a score shown once a second and the two characters.
constexpr const char* kServerReport = R"({"format":"saga.net-cost/1","role":"server",
"playerName":"","players":2,"sendRateHz":30,"seconds":1.0,
"wireBytesPerSecond":4096.0,"partsBytesPerSecond":3500.0,"lines":[
{"kind":"rpc","entity":"rules","name":"Rules","behavior":"Game.Rules","detail":"channel 0",
 "bytesPerSecond":1500.0,"sendsPerSecond":62.5,"recipients":2},
{"kind":"world","entity":"coin","name":"Coin","behavior":"","detail":"rotation",
 "bytesPerSecond":1250.0,"sendsPerSecond":20.8,"recipients":2},
{"kind":"world","entity":"ada","name":"Ada","behavior":"","detail":"position, rotation",
 "bytesPerSecond":1800.0,"sendsPerSecond":30.0,"recipients":2,"playerOwned":true},
{"kind":"shared","entity":"score","name":"Score","behavior":"Game.Score","detail":"Screen.Text",
 "bytesPerSecond":80.0,"sendsPerSecond":1.0,"recipients":2},
{"kind":"players","entity":"","name":"","behavior":"","detail":"",
 "bytesPerSecond":0.0,"sendsPerSecond":0.0,"recipients":2}]})";

constexpr const char* kPlayerReport = R"({"format":"saga.net-cost/1","role":"player",
"playerName":"Player 1","players":2,"sendRateHz":30,"seconds":1.0,
"wireBytesPerSecond":900.0,"partsBytesPerSecond":600.0,"lines":[
{"kind":"moves","entity":"ada","name":"Ada","behavior":"","detail":"your character",
 "bytesPerSecond":600.0,"sendsPerSecond":30.0,"recipients":1}]})";

const NetworkCostItem* Find(const NetworkCostView& view, const std::string& entity,
                            const std::string& sender = "Server")
{
    for (const auto& item : view.items)
        if (item.entityId == entity && item.sender == sender) return &item;
    return nullptr;
}
} // namespace

TEST(NetworkCost, ReadsWhatTheGameMeasured)
{
    const auto report = ParseNetworkCostReport(kServerReport);
    ASSERT_TRUE(report.has_value());
    EXPECT_EQ(report->role, "server");
    EXPECT_EQ(report->players, 2U);
    EXPECT_EQ(report->sendRateHz, 30U);
    ASSERT_EQ(report->lines.size(), 5U);
    EXPECT_EQ(report->lines[1].name, "Coin");
    EXPECT_TRUE(report->lines[2].playerOwned);
    EXPECT_FALSE(report->lines[1].playerOwned);

    EXPECT_FALSE(ParseNetworkCostReport("{}").has_value());
    EXPECT_FALSE(ParseNetworkCostReport("not json").has_value());
    EXPECT_FALSE(ParseNetworkCostReport(R"({"format":"saga.net-cost/9"})").has_value());
}

TEST(NetworkCost, FlagsWhatSendsEveryFrameToEveryone)
{
    const auto view = DescribeNetworkCost({*ParseNetworkCostReport(kServerReport),
                                           *ParseNetworkCostReport(kPlayerReport)});
    ASSERT_TRUE(view.measured);
    EXPECT_DOUBLE_EQ(view.totalBytesPerSecond, 4096.0 + 900.0);
    EXPECT_EQ(view.warnings, 2U);

    // The rules' RPC every frame to both players is the first thing to fix.
    ASSERT_FALSE(view.items.empty());
    const auto& rules = view.items.front();
    EXPECT_EQ(rules.entityId, "rules");
    EXPECT_EQ(rules.what, "RPC calls");
    EXPECT_TRUE(rules.expensive);
    EXPECT_EQ(rules.summary, "1.5 KB/s to 2 players");
    EXPECT_NE(rules.warning.find("63 times a second to every player"), std::string::npos)
        << rules.warning;
    ASSERT_EQ(rules.suggestions.size(), 2U);
    EXPECT_NE(rules.suggestions[0].find("less often"), std::string::npos);
    EXPECT_NE(rules.suggestions[1].find("ScriptNet.Send"), std::string::npos);

    // A spinning coin is flagged too; it only has to look right.
    const auto* coin = Find(view, "coin");
    ASSERT_NE(coin, nullptr);
    EXPECT_TRUE(coin->expensive);
    EXPECT_EQ(coin->what, "Keeping it in step (rotation)");

    // A character has to move for everyone, so it is shown, not flagged.
    const auto* ada = Find(view, "ada");
    ASSERT_NE(ada, nullptr);
    EXPECT_FALSE(ada->expensive);
    EXPECT_EQ(ada->what, "Character movement (position, rotation)");
    const auto* moves = Find(view, "ada", "Player 1");
    ASSERT_NE(moves, nullptr);
    EXPECT_EQ(moves->summary, "600 B/s to the server");
    EXPECT_FALSE(moves->expensive);

    // A score once a second is cheap.
    const auto* score = Find(view, "score");
    ASSERT_NE(score, nullptr);
    EXPECT_FALSE(score->expensive);
    EXPECT_EQ(score->what, "Shared value Screen.Text");

    // Nothing that sent no bytes is listed.
    for (const auto& item : view.items) EXPECT_GT(item.bytesPerSecond, 0.0);

    // Each object adds up everything it sends.
    ASSERT_TRUE(view.byEntity.contains("ada"));
    EXPECT_DOUBLE_EQ(view.byEntity.at("ada").bytesPerSecond, 2400.0);
    EXPECT_EQ(view.byEntity.at("ada").summary, "2.3 KB/s");
    EXPECT_FALSE(view.byEntity.at("ada").expensive);
    EXPECT_TRUE(view.byEntity.at("coin").expensive);
    EXPECT_FALSE(view.byEntity.at("coin").warning.empty());
}

TEST(NetworkCost, HeavySourcesAreExpensiveAtAnyRate)
{
    NetworkCostReport report;
    report.role = "server";
    report.players = 4;
    report.sendRateHz = 30;
    NetworkCostLine map;
    map.kind = "message";
    map.entityId = "map";
    map.name = "Map";
    map.behavior = "Game.MapSender";
    map.detail = "channel 3";
    map.bytesPerSecond = 20000.0;
    map.sendsPerSecond = 2.0;
    map.recipients = 1;
    report.lines.push_back(map);
    const auto view = DescribeNetworkCost({report});
    ASSERT_EQ(view.items.size(), 1U);
    EXPECT_TRUE(view.items[0].expensive);
    EXPECT_EQ(view.items[0].what, "Own channel 3");
    EXPECT_NE(view.items[0].warning.find("19.5 KB/s to 1 player"), std::string::npos)
        << view.items[0].warning;
    // Already low level, so the advice is about how often and to whom.
    EXPECT_NE(view.items[0].suggestions[1].find("players who need it"), std::string::npos);
}

TEST(NetworkCost, ReadsTheFilesThatExist)
{
    const auto root = std::filesystem::temp_directory_path() / "saga-network-cost-test";
    std::filesystem::create_directories(root);
    {
        std::ofstream(root / "net-cost.json") << kServerReport;
    }
    std::filesystem::remove(root / "net-cost.player-1.json");
    const auto view = ReadNetworkCost({root / "net-cost.json", root / "net-cost.player-1.json"});
    EXPECT_TRUE(view.measured);
    EXPECT_EQ(view.players, 2U);
    EXPECT_FALSE(ReadNetworkCost({root / "net-cost.player-1.json"}).measured);
    std::filesystem::remove_all(root);
}

TEST(NetworkCost, SaysRatesPlainly)
{
    EXPECT_EQ(FormatBytesPerSecond(640.0), "640 B/s");
    EXPECT_EQ(FormatBytesPerSecond(3174.4), "3.1 KB/s");
    EXPECT_EQ(FormatBytesPerSecond(1.5 * 1024 * 1024), "1.5 MB/s");
    EXPECT_EQ(FormatBytesPerSecond(-1.0), "0 B/s");
    EXPECT_EQ(ParseNetworkCostVisibility("always"), NetworkCostVisibility::Always);
    EXPECT_FALSE(ParseNetworkCostVisibility("sometimes").has_value());
    EXPECT_EQ(NetworkCostVisibilityName(NetworkCostVisibility::Off), "off");
}
