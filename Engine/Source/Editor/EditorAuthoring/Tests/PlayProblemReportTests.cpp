// SPDX-License-Identifier: MPL-2.0

#include "SagaEditor/Play/PlayProblemReport.h"

#include <gtest/gtest.h>

using namespace SagaEditor;

TEST(PlayProblemReportTests, NothingToReportUnlessPlayFailed)
{
    RuntimeProcessSnapshot snapshot;
    snapshot.state = RuntimePlayState::Running;
    const auto report = DescribePlayFailure(snapshot);
    EXPECT_TRUE(report.statusMessage.empty());
    EXPECT_TRUE(report.problems.empty());
}

TEST(PlayProblemReportTests, CompileErrorsNameTheFileAndLine)
{
    RuntimeProcessSnapshot snapshot;
    snapshot.state = RuntimePlayState::Failed;
    snapshot.diagnosticCode = "Script.Worker.Failed";
    snapshot.diagnostics = {
        {"Script.Analysis.Summary", "SagaScript reported errors.", {}, 0, 0},
        {"Script.Compile.Roslyn", "The name 'Foo' does not exist in the current context (CS0103)",
         "Scripts/DoorOpener.cs", 7, 9},
        {"Script.Compile.Roslyn", "; expected (CS1002)", "Scripts/DoorOpener.cs", 6, 41},
    };
    const auto report = DescribePlayFailure(snapshot);
    EXPECT_EQ(report.statusMessage,
        "Play stopped: DoorOpener.cs line 7: The name 'Foo' does not exist in the current context (CS0103)"
        " (2 more in Problems)");
    ASSERT_EQ(report.problems.size(), 3u);
    EXPECT_EQ(report.problems[0].source, kPlayDiagnosticSource);
    EXPECT_EQ(report.problems[0].severity, EditorDiagnosticSeverity::Error);
    EXPECT_EQ(report.problems[0].location.resource, "Scripts/DoorOpener.cs");
    EXPECT_EQ(report.problems[0].location.line, 7);
    EXPECT_EQ(report.problems[0].location.column, 9);
    EXPECT_EQ(report.problems[2].code, "Script.Analysis.Summary") << "placed problems come first";
}

TEST(PlayProblemReportTests, RuntimeFailuresUsePlainWords)
{
    RuntimeProcessSnapshot snapshot;
    snapshot.state = RuntimePlayState::Failed;
    snapshot.diagnosticCode = "Play.Runtime.Crash";
    snapshot.message = "exit code -1073741819";
    const auto report = DescribePlayFailure(snapshot);
    EXPECT_EQ(report.statusMessage, "Play stopped: The game closed unexpectedly.");
    ASSERT_EQ(report.problems.size(), 1u);
    EXPECT_TRUE(report.problems[0].location.resource.empty());
}
