// SPDX-License-Identifier: MPL-2.0

#include "SagaEditor/Play/PlayCheck.h"

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

using namespace SagaEditor;

namespace
{
RuntimeProcessSnapshot PlayedFor(std::uint64_t frames)
{
    RuntimeProcessSnapshot snapshot;
    snapshot.state = RuntimePlayState::Completed;
    snapshot.diagnosticCode = "Play.Runtime.GracefulStop";
    SagaRuntime::Play::RuntimeResultV1 result;
    result.status = "Succeeded";
    result.exitCode = 0;
    result.framesExecuted = frames;
    snapshot.runtimeResult = result;
    return snapshot;
}
} // namespace

TEST(PlayCheckTests, AGameThatPlaysWithNothingLeftOutIsClean)
{
    const auto report = DescribePlayCheck(PlayedFor(120));
    EXPECT_TRUE(report.played);
    EXPECT_TRUE(report.Clean());
    EXPECT_EQ(report.frames, 120u);
    EXPECT_EQ(report.ToText("Coin Rush"),
        "Saga Check: Coin Rush\n"
        "  The game started and played for 120 frames.\n"
        "Nothing to fix: the game plays with nothing left out.\n");
}

TEST(PlayCheckTests, WhatTheGameLeftOutIsListedAsWarnings)
{
    auto snapshot = PlayedFor(90);
    snapshot.warnings = {{"Runtime.Input.ReadUnavailable",
        "Player reads the input action \"Jump\", which the project's controls file does not have. "
        "It reads as not pressed.", {}, 0, 0}};
    const auto report = DescribePlayCheck(snapshot);
    EXPECT_TRUE(report.played);
    EXPECT_FALSE(report.Clean());
    EXPECT_EQ(report.Errors(), 0u);
    EXPECT_EQ(report.Warnings(), 1u);
    EXPECT_NE(report.ToText("Kit").find("! Player reads the input action \"Jump\""), std::string::npos);
    EXPECT_NE(report.ToText("Kit").find("The game plays, but 1 thing does not work."), std::string::npos);
    const auto json = nlohmann::json::parse(report.ToJson());
    EXPECT_EQ(json["warnings"], 1);
    EXPECT_EQ(json["problems"][0]["severity"], "warning");
    EXPECT_EQ(json["problems"][0]["code"], "Runtime.Input.ReadUnavailable");
}

TEST(PlayCheckTests, WhatStopsPlayComesFirstWithItsFileAndLine)
{
    RuntimeProcessSnapshot snapshot;
    snapshot.state = RuntimePlayState::Failed;
    snapshot.diagnostics = {{"Script.Compile.Roslyn", "; expected (CS1002)", "Scripts/Door.cs", 6, 41}};
    snapshot.warnings = {{"Runtime.Render.PrimaryCameraMissing", "The scene has no camera.", {}, 0, 0}};
    const auto report = DescribePlayCheck(snapshot);
    EXPECT_FALSE(report.played);
    ASSERT_EQ(report.problems.size(), 2u);
    EXPECT_EQ(report.problems[0].severity, EditorDiagnosticSeverity::Error);
    EXPECT_EQ(report.problems[1].severity, EditorDiagnosticSeverity::Warning);
    const auto text = report.ToText("Retro Raid");
    EXPECT_NE(text.find("  Play stops before the game can play.\n"), std::string::npos);
    EXPECT_NE(text.find("x ; expected (CS1002) (Door.cs line 6)"), std::string::npos);
    EXPECT_NE(text.find("1 problem stops Play."), std::string::npos);
}

TEST(PlayCheckTests, AGameThatDidNotStopTheNormalWayIsNotAPass)
{
    RuntimeProcessSnapshot snapshot;
    snapshot.state = RuntimePlayState::Completed;
    snapshot.diagnosticCode = "Play.Runtime.ForcedStop";
    snapshot.message = "SagaRuntime exceeded graceful Stop and was force-terminated.";
    const auto report = DescribePlayCheck(snapshot);
    EXPECT_FALSE(report.played);
    ASSERT_EQ(report.Errors(), 1u);
    EXPECT_EQ(report.problems[0].code, "Play.Runtime.ForcedStop");
}
