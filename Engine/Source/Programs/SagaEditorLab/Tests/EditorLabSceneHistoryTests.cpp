// SPDX-License-Identifier: MPL-2.0
/// @file EditorLabSceneHistoryTests.cpp
/// @brief Exercise scene edits through the same journal used by connected scenarios.

#include "SagaEditorLab/Scenario/DeterministicScenarioRuntimeAdapter.h"
#include "SagaEditorLab/Scenario/EditorHostScenarioRuntimeAdapter.h"
#include "SagaEditorLab/Scenario/ScenarioRunner.h"
#include "SagaEditorLab/UI/ScenarioRunnerPanelViewModel.h"

#include "SagaEditor/Commands/CommandRegistry.h"
#include "SagaEditor/Host/EditorHost.h"
#include "SagaEditor/SceneEditing/SceneDocumentTransaction.h"
#include "SagaEditor/Settings/MemoryEditorSettingsStore.h"

#include <QTemporaryDir>
#include <gtest/gtest.h>

#include <array>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace
{
using namespace SagaEditorLab;

TEST(EditorLabHistoryTests, DeterministicLogAloneDoesNotProveAnEdit)
{
    DeterministicScenarioRuntimeAdapter adapter;
    ScenarioRunnerOptions options;
    options.continueAfterFailure = true;
    const auto result = ScenarioRunner{}.Run(
        {"saga.lab.unsupported", "No editor",
         {ScenarioStep::MakeUndo(), ScenarioStep::MakeRedo(), ScenarioStep::MakeSave()}},
        adapter, options);

    EXPECT_EQ(result.verdict, ScenarioVerdict::Fail);
    EXPECT_EQ(result.ErrorCount(), 3u);
    EXPECT_EQ(adapter.GetOperations(), (std::vector<std::string>{"undo", "redo", "save"}));
    EXPECT_FALSE(adapter.DispatchAction("saga.command.edit.undo", {}).succeeded);
    EXPECT_FALSE(adapter.DispatchAction("saga.command.edit.redo", {}).succeeded);
    EXPECT_FALSE(adapter.DispatchAction("saga.command.file.save", {}).succeeded);
}

class EditorLabSceneHistoryTests : public ::testing::Test
{
protected:
    void SetUp() override
    {
        ASSERT_TRUE(folder.isValid());
        path = std::filesystem::path(folder.path().toStdU16String()) / "main.sagascene";
        std::ofstream file(path, std::ios::binary);
        file << R"({"schemaVersion":2,"sceneId":"main","entities":[]})";
        file.close();
        ASSERT_TRUE(file.good());
        scene = std::make_unique<SagaEditor::SceneDocument>(path);
        ASSERT_TRUE(scene->Load());
        ASSERT_TRUE(host.Init(std::make_unique<SagaEditor::MemoryEditorSettingsStore>()));
    }

    void TearDown() override
    {
        host.Shutdown();
    }

    ScenarioResult RunSteps(std::vector<ScenarioStep> steps)
    {
        EditorHostScenarioRuntimeAdapter adapter(host);
        const ScenarioDefinition scenario{"saga.lab.scene_history", "Scene history",
                                          std::move(steps)};
        return ScenarioRunner{}.Run(scenario, adapter);
    }

    // The journal holds references to the document until the host shuts down.
    QTemporaryDir folder;
    std::filesystem::path path;
    std::unique_ptr<SagaEditor::SceneDocument> scene;
    SagaEditor::EditorHost host;
};

TEST_F(EditorLabSceneHistoryTests, EmptyHistoryFailsBeforeTheNextStep)
{
    for (const auto& step : {ScenarioStep::MakeUndo(), ScenarioStep::MakeRedo()})
    {
        const auto result = RunSteps({step, ScenarioStep::MakeSetSelection("17")});
        EXPECT_EQ(result.verdict, ScenarioVerdict::Fail);
        EXPECT_EQ(result.stepsExecuted, 1u);
        ASSERT_EQ(result.diagnostics.size(), 1u);
        EXPECT_EQ(result.diagnostics.front().stepIndex, 0);
        EXPECT_NE(result.diagnostics.front().message.find(ScenarioStepKindId(step.kind)),
                  std::string::npos);
    }
}

TEST_F(EditorLabSceneHistoryTests, NamedCommandsCannotBypassEmptyHistoryChecks)
{
    for (const auto* id : {"saga.command.edit.undo", "saga.command.edit.redo"})
    {
        host.GetCommandRegistry().Register({id, "Empty", "Tests",
            [] { ADD_FAILURE() << "No history entry should have been dispatched"; }});
        const auto result = RunSteps({ScenarioStep::MakeAction(id)});
        EXPECT_EQ(result.verdict, ScenarioVerdict::Fail);
    }
}

TEST_F(EditorLabSceneHistoryTests, DisabledCommandKeepsTheJournalAndSceneIntact)
{
    SagaEditor::SceneDocumentTransaction edit(*scene, host.GetUndoRedoStack());
    const auto id = edit.CreateEntity("Table", std::nullopt, "[]");
    ASSERT_TRUE(id.has_value());
    host.GetCommandRegistry().Register({"saga.command.edit.undo", "Undo", "Tests",
        [] { ADD_FAILURE() << "Disabled undo ran"; }, false});

    EXPECT_FALSE(RunSteps({ScenarioStep::MakeUndo()}).Ok());
    EXPECT_NE(scene->FindEntity(*id), nullptr);
    EXPECT_TRUE(RunSteps({
        ScenarioStep::MakeAssertion("editor.history.can_undo", "true"),
        ScenarioStep::MakeAssertion("editor.history.can_redo", "false"),
    }).Ok());
}

TEST_F(EditorLabSceneHistoryTests, UnavailableSaveStopsTheScenario)
{
    host.GetCommandRegistry().Unregister("saga.command.file.save");
    const auto result = RunSteps({
        ScenarioStep::MakeAssertion("editor.workspace.dirty_count", "0"),
        ScenarioStep::MakeSave(),
        ScenarioStep::MakeSetSelection("17"),
    });
    EXPECT_EQ(result.verdict, ScenarioVerdict::Fail);
    EXPECT_EQ(result.stepsExecuted, 2u);
    ASSERT_EQ(result.diagnostics.size(), 1u);
    EXPECT_EQ(result.diagnostics.front().stepIndex, 1);
    EXPECT_NE(result.diagnostics.front().message.find("saga.lab.step.save"), std::string::npos);
}

TEST_F(EditorLabSceneHistoryTests, OneUndoRemovesTheTreeAndRedoSurvivesSaveAndReopen)
{
    SagaEditor::SceneDocumentTransaction edit(*scene, host.GetUndoRedoStack());
    const auto table = edit.CreateEntityTree(std::nullopt, R"([
        {"name":"Table","components":[]},
        {"name":"Lamp","parent":0,"components":[
            {"type":"Transform","position":[1,2,3],"rotation":[0,0,0,1],"scale":[1,1,1]}]}
    ])");
    ASSERT_TRUE(table.has_value());
    ASSERT_EQ(scene->Entities().size(), 2u);
    ASSERT_NE(scene->FindEntity("lamp"), nullptr);
    EXPECT_TRUE(scene->Snapshot().dirty);

    const auto undone = RunSteps({
        ScenarioStep::MakeAssertion("editor.history.undo_label", "Create Entity"),
        ScenarioStep::MakeUndo(),
        ScenarioStep::MakeAssertion("editor.history.can_undo", "false"),
        ScenarioStep::MakeAssertion("editor.history.can_redo", "true"),
        ScenarioStep::MakeAssertion("editor.history.redo_label", "Create Entity"),
    });
    ASSERT_TRUE(undone.Ok());
    EXPECT_TRUE(scene->Entities().empty());
    EXPECT_FALSE(scene->Snapshot().dirty);

    // A rejected edit must leave both the document and the shared redo branch intact.
    EXPECT_FALSE(edit.RenameEntity("lamp", "Missing"));
    host.GetCommandRegistry().Register({"saga.command.file.save", "Save", "Tests",
        [this] { EXPECT_EQ(scene->Save(), SagaEditor::DocumentSaveStatus::Saved); }});
    const auto redone = RunSteps({
        ScenarioStep::MakeRedo(),
        ScenarioStep::MakeAssertion("editor.history.can_undo", "true"),
        ScenarioStep::MakeAssertion("editor.history.can_redo", "false"),
        ScenarioStep::MakeSave(),
    });
    ASSERT_TRUE(redone.Ok());
    ASSERT_FALSE(scene->Snapshot().dirty);

    SagaEditor::SceneDocument reopened(path);
    ASSERT_TRUE(reopened.Load());
    EXPECT_FALSE(reopened.Snapshot().dirty);
    ASSERT_EQ(reopened.Entities().size(), 2u);
    ASSERT_NE(reopened.FindEntity(*table), nullptr);
    const auto* lamp = reopened.FindEntity("lamp");
    ASSERT_NE(lamp, nullptr);
    EXPECT_EQ(lamp->parentEntityId, table);
    ASSERT_TRUE(lamp->transform.has_value());
    EXPECT_EQ(lamp->transform->position, (std::array<double, 3>{1, 2, 3}));
}

TEST_F(EditorLabSceneHistoryTests, NewEditAfterUndoCannotReplayTheDiscardedBranch)
{
    SagaEditor::SceneDocumentTransaction edit(*scene, host.GetUndoRedoStack());
    const auto id = edit.CreateEntity("Table", std::nullopt, "[]");
    ASSERT_TRUE(id.has_value());
    ASSERT_TRUE(edit.RenameEntity(*id, "Discarded"));
    ASSERT_TRUE(RunSteps({ScenarioStep::MakeUndo()}).Ok());
    ASSERT_TRUE(edit.RenameEntity(*id, "Kept"));

    const auto result = RunSteps({
        ScenarioStep::MakeAssertion("editor.history.can_redo", "false"),
        ScenarioStep::MakeAssertion("editor.history.redo_label", ""),
        ScenarioStep::MakeRedo(),
    });
    EXPECT_EQ(result.verdict, ScenarioVerdict::Fail);
    ASSERT_EQ(result.diagnostics.size(), 1u);
    EXPECT_EQ(result.diagnostics.front().stepIndex, 2);
    ASSERT_NE(scene->FindEntity(*id), nullptr);
    EXPECT_EQ(scene->FindEntity(*id)->name, "Kept");
}

TEST_F(EditorLabSceneHistoryTests, SavedCopyCheckPreservesDirtyBufferAndUndoHistory)
{
    SagaEditor::SceneDocumentTransaction edit(*scene, host.GetUndoRedoStack());
    const auto id = edit.CreateEntity("Lamp", std::nullopt, "[]");
    ASSERT_TRUE(id.has_value());
    EXPECT_EQ(ReadSavedSceneState(scene.get()).value, "unsaved");
    ASSERT_TRUE(scene->Snapshot().dirty);
    ASSERT_EQ(scene->Save(), SagaEditor::DocumentSaveStatus::Saved);

    const auto revision = scene->Snapshot().inMemoryRevision;
    EXPECT_EQ(ReadSavedSceneState(scene.get()).value, "matches");
    EXPECT_EQ(scene->Snapshot().inMemoryRevision, revision);
    ASSERT_TRUE(RunSteps({ScenarioStep::MakeUndo()}).Ok());
    EXPECT_EQ(scene->FindEntity(*id), nullptr);
    EXPECT_EQ(ReadSavedSceneState(scene.get()).value, "unsaved");
    ASSERT_TRUE(RunSteps({ScenarioStep::MakeRedo()}).Ok());
    EXPECT_EQ(ReadSavedSceneState(scene.get()).value, "matches");
}

TEST(EditorLabSceneComparisonTests, IdentifiesChangedFieldsWithTheSameEntityCount)
{
    std::vector<SagaEditor::SceneEntityReadModel> expected(2);
    expected[0].entityId = "table";
    auto& lamp = expected[1];
    lamp.entityId = "lamp";
    lamp.parentEntityId = "table";
    lamp.name = "Lamp";
    lamp.transform.emplace();
    lamp.components.push_back({"Transform", R"({"type":"Transform"})"});
    ASSERT_TRUE(CompareSceneEntities(expected, expected).succeeded);

    const auto expectChange = [&](auto mutate, const char* field)
    {
        auto actual = expected;
        mutate(actual[1]);
        const auto result = CompareSceneEntities(expected, actual);
        EXPECT_FALSE(result.succeeded);
        EXPECT_NE(result.message.find("entity 'lamp'"), std::string::npos);
        EXPECT_NE(result.message.find(field), std::string::npos) << result.message;
    };
    expectChange([](auto& e) { e.entityId = "other"; }, "id or order");
    expectChange([](auto& e) { e.name = "Other"; }, "name");
    expectChange([](auto& e) { e.parentEntityId.reset(); }, "parent");
    expectChange([](auto& e) { e.transform.reset(); }, "Transform presence");
    expectChange([](auto& e) { e.transform->position[0] = 7; }, "position");
    expectChange([](auto& e) { e.transform->rotation[2] = 1; }, "rotation");
    expectChange([](auto& e) { e.transform->scale[1] = 2; }, "scale");
    expectChange([](auto& e) { e.components.clear(); }, "component count");
    expectChange([](auto& e) { e.components[0].type = "Camera"; }, "Transform to Camera");
}

TEST(EditorLabSceneComparisonTests, PreservesOrderAndDistinguishesRepeatedComponentTypes)
{
    std::vector<SagaEditor::SceneEntityReadModel> expected(2);
    expected[0].entityId = "table";
    expected[1].entityId = "lamp";
    expected[1].components = {
        {"BehaviorAttachment", R"({"attachmentId":"light"})"},
        {"BehaviorAttachment", R"({"attachmentId":"sound"})"},
    };
    auto actual = expected;
    std::swap(actual[0], actual[1]);
    const auto order = CompareSceneEntities(expected, actual);
    EXPECT_FALSE(order.succeeded);
    EXPECT_NE(order.message.find("order"), std::string::npos);

    actual = expected;
    actual[1].components[1].canonicalProperties = R"({"attachmentId":"blink"})";
    const auto properties = CompareSceneEntities(expected, actual);
    EXPECT_FALSE(properties.succeeded);
    EXPECT_NE(properties.message.find("BehaviorAttachment properties changed at component 1"),
              std::string::npos);
    actual.pop_back();
    const auto count = CompareSceneEntities(expected, actual);
    EXPECT_FALSE(count.succeeded);
    EXPECT_NE(count.message.find("from 2 to 1"), std::string::npos);
}

TEST_F(EditorLabSceneHistoryTests, ExternalReparentReportsTheChildAndLeavesTheOpenSceneAlone)
{
    const auto root = scene->CreateEntityTree(std::nullopt, R"([
        {"name":"Table","components":[]},
        {"name":"Lamp","parent":0,"components":[]}
    ])");
    ASSERT_TRUE(root.has_value());
    ASSERT_EQ(scene->Save(), SagaEditor::DocumentSaveStatus::Saved);
    const auto revision = scene->Snapshot().inMemoryRevision;
    SagaEditor::SceneDocument external(path);
    ASSERT_TRUE(external.Load());
    ASSERT_TRUE(external.SetParent("lamp", std::nullopt));
    ASSERT_EQ(external.Save(), SagaEditor::DocumentSaveStatus::Saved);
    ASSERT_EQ(external.Entities().size(), scene->Entities().size());

    const auto state = ReadSavedSceneState(scene.get());
    ASSERT_TRUE(state.succeeded && state.hasValue);
    EXPECT_EQ(state.value, "changed_on_disk");
    EXPECT_NE(state.message.find("entity 'lamp': parent changed"), std::string::npos);
    ASSERT_NE(scene->FindEntity("lamp"), nullptr);
    EXPECT_EQ(scene->FindEntity("lamp")->parentEntityId, root);
    EXPECT_EQ(scene->Snapshot().inMemoryRevision, revision);
    EXPECT_FALSE(scene->Snapshot().dirty);
    EXPECT_TRUE(scene->CanUndo());
}

TEST_F(EditorLabSceneHistoryTests, FormattingChangeRetainsDiskWarningWithoutReportingEntityDamage)
{
    std::ofstream file(path, std::ios::binary | std::ios::app);
    file << "  \n";
    file.close();
    ASSERT_TRUE(file.good());
    const auto state = ReadSavedSceneState(scene.get());
    ASSERT_TRUE(state.succeeded && state.hasValue);
    EXPECT_EQ(state.value, "changed_on_disk");
    EXPECT_EQ(state.message, "file bytes changed, compared scene fields match");
    EXPECT_FALSE(scene->Snapshot().dirty);
}

TEST_F(EditorLabSceneHistoryTests, ExternalEditsAndCorruptFilesNeverReplaceTheOpenScene)
{
    const auto revision = scene->Snapshot().inMemoryRevision;
    std::ofstream(path, std::ios::binary)
        << R"({"schemaVersion":2,"sceneId":"external","entities":[]})";
    EXPECT_EQ(ReadSavedSceneState(scene.get()).value, "changed_on_disk");

    std::ofstream(path, std::ios::binary) << "{";
    EXPECT_FALSE(ReadSavedSceneState(scene.get()).succeeded);
    std::ofstream(path, std::ios::binary) << R"({"schemaVersion":"invalid"})";
    EXPECT_FALSE(ReadSavedSceneState(scene.get()).succeeded);
    ASSERT_TRUE(std::filesystem::remove(path));
    EXPECT_FALSE(ReadSavedSceneState(scene.get()).succeeded);
    EXPECT_FALSE(std::filesystem::exists(path));
    EXPECT_EQ(scene->SceneId(), "main");
    EXPECT_EQ(scene->Snapshot().inMemoryRevision, revision);
    EXPECT_FALSE(scene->Snapshot().dirty);
}

TEST_F(EditorLabSceneHistoryTests, SavedSceneCheckRequiresAConnectionAndAnOpenScene)
{
    EditorHostScenarioRuntimeAdapter adapter(host);
    ScenarioRunnerPanelViewModel model(adapter);
    ASSERT_TRUE(model.SelectScenario("saga.lab.verify_saved_scene"));
    ASSERT_TRUE(model.RunSelectedScenario());
    ASSERT_NE(model.GetLastResult(), nullptr);
    EXPECT_EQ(model.GetLastResult()->verdict, ScenarioVerdict::Skipped);
    EXPECT_EQ(model.GetLastResult()->stepsExecuted, 0u);

    ASSERT_TRUE(model.SelectRuntimeMode("connected"));
    EXPECT_EQ(model.GetLastResult(), nullptr);
    ASSERT_TRUE(model.RunSelectedScenario());
    ASSERT_NE(model.GetLastResult(), nullptr);
    EXPECT_EQ(model.GetLastResult()->verdict, ScenarioVerdict::Fail);
    const auto rows = model.GetDiagnosticRows();
    ASSERT_EQ(rows.size(), 1u);
    EXPECT_NE(rows.front().message.find("open a scene"), std::string::npos);
}

TEST_F(EditorLabSceneHistoryTests, BadSelectionNeverClearsOrPartiallyReplacesExistingIds)
{
    EditorHostScenarioRuntimeAdapter adapter(host);
    ASSERT_TRUE(adapter.SetSelection("17, 23").succeeded);
    for (const auto* input : {"0", ",", " ", "1,,3", "4,", ",7", "1, 0", "-1", "3.5",
                             "1,x", "18446744073709551616"})
    {
        EXPECT_FALSE(adapter.SetSelection(input).succeeded) << input;
        EXPECT_EQ(adapter.ReadState("editor.selection.ids").value, "17,23");
    }
    ASSERT_TRUE(adapter.SetSelection("").succeeded);
    EXPECT_EQ(adapter.ReadState("editor.selection.count").value, "0");
}

TEST_F(EditorLabSceneHistoryTests, LargeSelectionPreservesEveryIdAndItsOrder)
{
    std::string ids;
    for (int id = 512; id > 0; --id)
    {
        if (!ids.empty()) ids += ',';
        ids += std::to_string(id);
    }
    EXPECT_TRUE(RunSteps({
        ScenarioStep::MakeSetSelection(ids),
        ScenarioStep::MakeAssertion("editor.selection.count", "512"),
        ScenarioStep::MakeAssertion("editor.selection.primary", "512"),
        ScenarioStep::MakeAssertion("editor.selection.ids", ids),
    }).Ok());
}
} // namespace
