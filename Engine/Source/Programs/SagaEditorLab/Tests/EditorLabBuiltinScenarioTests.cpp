// SPDX-License-Identifier: MPL-2.0
/// @file EditorLabBuiltinScenarioTests.cpp
/// @brief Owner-local contracts for the built-in EditorLab scenarios.

#include "SagaEditorLab/Scenario/StudioLayoutScenario.h"
#include "SagaEditorLab/Scenario/CustomizationScenario.h"
#include "SagaEditorLab/Scenario/DeterministicScenarioRuntimeAdapter.h"
#include "SagaEditorLab/Scenario/ScenarioRunner.h"
#include "SagaEditorLab/UI/ScenarioRunnerPanelViewModel.h"

#include <gtest/gtest.h>

namespace
{

using SagaEditorLab::MakeStudioLayoutValidationScenario;
using SagaEditorLab::MakeCustomizationPrecedenceScenario;
using SagaEditorLab::DeterministicScenarioRuntimeAdapter;
using SagaEditorLab::ScenarioDefinition;
using SagaEditorLab::ScenarioRunner;
using SagaEditorLab::ScenarioRunnerPanelViewModel;
using SagaEditorLab::ScenarioStep;
using SagaEditorLab::ScenarioStepKind;

TEST(EditorLabStudioLayoutScenarioTest, BuiltinScenarioChecksSagaStudio)
{
    const auto steps = MakeStudioLayoutValidationScenario();
    ASSERT_EQ(steps.size(), 7u);

    EXPECT_EQ(steps[0].panel.panelId, "saga.panel.viewport");
    EXPECT_EQ(steps[1].assertion.statePath, "editor.engine_bridge.state");
    EXPECT_EQ(steps[3].assertion.statePath, "editor.studio.layout");
    EXPECT_EQ(steps[3].assertion.expectedValue, "studio");
    EXPECT_EQ(steps[steps.size() - 2].assertion.statePath, "editor.core.identity.stable");
    EXPECT_EQ(steps.back().assertion.statePath, "editor.engine_bridge.identity.stable");
}

TEST(EditorLabCustomizationScenarioTest, CapturesProjectAndUserPrecedence)
{
    const auto steps = MakeCustomizationPrecedenceScenario();
    ASSERT_EQ(steps.size(), 7u);

    EXPECT_EQ(steps[0].assertion.statePath, "editor.studio.layout");
    EXPECT_EQ(steps[1].assertion.expectedValue, "builtin");
    EXPECT_EQ(steps[2].assertion.expectedValue, "~/.config/Saga");
    EXPECT_EQ(steps[4].assertion.statePath,
              "editor.customization.user.override.applied");
    EXPECT_EQ(steps.back().assertion.statePath,
              "editor.core.identity.stable");
}

TEST(EditorLabValidationTests, RejectsEmptyOrUnidentifiedScenarios)
{
    DeterministicScenarioRuntimeAdapter adapter;
    const ScenarioDefinition empty{"saga.lab.empty", "Empty", {}};
    const ScenarioDefinition anonymous{"  ", "Unnamed", {ScenarioStep::MakeWait(1)}};
    for (const auto* scenario : {&empty, &anonymous})
    {
        const auto result = ScenarioRunner{}.Run(*scenario, adapter);
        EXPECT_FALSE(result.Ok());
        EXPECT_EQ(result.stepsExecuted, 0u);
        ASSERT_EQ(result.diagnostics.size(), 1u);
        EXPECT_EQ(result.diagnostics.front().stepIndex, -1);
    }
    EXPECT_TRUE(adapter.GetOperations().empty());
}

TEST(EditorLabValidationTests, UnknownStepCannotBecomeACommand)
{
    using SagaEditorLab::ScenarioStepKindFromId;
    using SagaEditorLab::ScenarioStepKindId;
    EXPECT_EQ(ScenarioStepKindFromId("saga.lab.step.undoo"), ScenarioStepKind::Unknown);
    EXPECT_EQ(ScenarioStepKindFromId("saga.lab.step.action"), ScenarioStepKind::Action);
    EXPECT_STREQ(ScenarioStepKindId(ScenarioStepKind::Unknown), "saga.lab.step.unknown");

    DeterministicScenarioRuntimeAdapter adapter;
    for (const auto kind : {ScenarioStepKind::Unknown, static_cast<ScenarioStepKind>(255)})
    {
        auto bad = ScenarioStep::MakeAction("saga.command.file.save");
        bad.kind = kind;
        bad.label = "bad instruction";
        const auto result = ScenarioRunner{}.Run(
            {"saga.lab.unknown", "Unknown", {ScenarioStep::MakeSetSelection("19"), bad}},
            adapter);
        EXPECT_FALSE(result.Ok());
        EXPECT_EQ(result.stepsExecuted, 0u);
        EXPECT_EQ(result.stepsTotal, 2u);
        ASSERT_EQ(result.diagnostics.size(), 1u);
        EXPECT_EQ(result.diagnostics.front().stepIndex, 1);
        EXPECT_EQ(result.diagnostics.front().stepLabel, "bad instruction");
    }
    EXPECT_TRUE(adapter.GetOperations().empty());
}

TEST(EditorLabValidationTests, AllMalformedStepsAreReportedBeforeAnyActionRuns)
{
    DeterministicScenarioRuntimeAdapter adapter;
    const ScenarioDefinition scenario{"saga.lab.invalid", "Invalid", {
        ScenarioStep::MakeSetSelection("5"),
        ScenarioStep::MakeAction(" "),
        ScenarioStep::MakeAssertion("", ""),
        ScenarioStep::MakeLoadProject("\t"),
        ScenarioStep::MakeSnapshot(""),
        ScenarioStep::MakeOpenPanel(""),
        ScenarioStep::MakeClosePanel(" "),
        ScenarioStep::MakeRegisterMockExtension("", "{}"),
        ScenarioStep::MakeRegisterMockExtension("ext", ""),
        ScenarioStep::MakeSetSelection("1,,7"),
    }};
    const auto first = ScenarioRunner{}.Run(scenario, adapter);
    EXPECT_EQ(first.ErrorCount(), 1u);
    EXPECT_EQ(first.stepsExecuted, 0u);

    SagaEditorLab::ScenarioRunnerOptions options;
    options.continueAfterFailure = true;
    const auto all = ScenarioRunner{}.Run(scenario, adapter, options);
    ASSERT_EQ(all.diagnostics.size(), scenario.steps.size() - 1);
    EXPECT_EQ(all.stepsExecuted, 0u);
    EXPECT_EQ(all.diagnostics.front().stepIndex, 1);
    EXPECT_EQ(all.diagnostics.back().stepIndex, 9);
    EXPECT_TRUE(adapter.GetOperations().empty());
}

TEST(EditorLabValidationTests, SwitchingScenarioOrModeDiscardsOnlyThePreviousResult)
{
    DeterministicScenarioRuntimeAdapter connected;
    ScenarioRunnerPanelViewModel model(connected);
    ASSERT_TRUE(model.SelectScenario("saga.lab.studio_layout"));
    ASSERT_TRUE(model.RunSelectedScenario());
    ASSERT_NE(model.GetLastResult(), nullptr);
    EXPECT_TRUE(model.GetLastResult()->Ok());
    EXPECT_FALSE(model.GetSnapshotRows().empty());

    EXPECT_FALSE(model.SelectScenario("missing"));
    EXPECT_FALSE(model.SelectRuntimeMode("missing"));
    ASSERT_TRUE(model.SelectScenario("saga.lab.studio_layout"));
    ASSERT_TRUE(model.SelectRuntimeMode("deterministic"));
    ASSERT_NE(model.GetLastResult(), nullptr);

    ASSERT_TRUE(model.SelectScenario("saga.lab.customization_precedence"));
    EXPECT_FALSE(model.GetResultSummary().hasResult);
    EXPECT_TRUE(model.GetSnapshotRows().empty());
    ASSERT_TRUE(model.RunSelectedScenario());
    ASSERT_TRUE(model.SelectRuntimeMode("connected"));
    EXPECT_EQ(model.GetLastResult(), nullptr);
    EXPECT_TRUE(model.GetSnapshotRows().empty());
    EXPECT_TRUE(model.GetDiagnosticRows().empty());
}

} // namespace
