// SPDX-License-Identifier: MPL-2.0
/// @file ShortcutCustomizationTests.cpp
/// @brief Shortcut customization tests: the controller, session, panel and
///        feedback.

#include "SagaEditor/Composition/ResolvedEditorCompositionSnapshot.h"
#include "WorkspaceCustomizationTestsSupport.h"
#include "SagaEditor/Composition/EditorCompositionDiagnostics.h"
#include "SagaEditor/Customization/EditorCustomizationCapability.h"
#include "SagaEditor/Customization/EditorCustomizationOverlayLoader.h"
#include "SagaEditor/Customization/ShortcutCustomizationController.h"
#include "SagaEditor/Customization/ShortcutCustomizationFeedback.h"
#include "SagaEditor/Customization/ShortcutCustomizationPanelViewModel.h"
#include "SagaEditor/Customization/ShortcutCustomizationSession.h"
#include "SagaEditor/Customization/WorkspaceCustomizationController.h"
#include "SagaEditor/Customization/WorkspaceCustomizationFeedback.h"
#include "SagaEditor/Customization/WorkspaceCustomizationPanelViewModel.h"
#include "SagaEditor/Customization/WorkspaceCustomizationOverlayPolicy.h"
#include "SagaEditor/Customization/WorkspaceCustomizationOverlayStore.h"
#include "SagaEditor/Customization/WorkspaceCustomizationSession.h"
#include "SagaEditor/Diagnostics/EditorDiagnosticsService.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>
using namespace WorkspaceCustomizationTestsSupport;

namespace
{

using namespace SagaEditor;

[[nodiscard]] const ShortcutCustomizationActionState* FindShortcutAction(
    const ShortcutCustomizationModel& model,
    const std::string& id)
{
    for (const ShortcutCustomizationActionState& action : model.actions)
    {
        if (action.actionId == id)
        {
            return &action;
        }
    }
    return nullptr;
}

[[nodiscard]] const ShortcutCustomizationActionRow* FindShortcutViewRow(
    const ShortcutCustomizationPanelViewState& state,
    const std::string& id)
{
    for (const ShortcutCustomizationActionRow& row : state.actions)
    {
        if (row.actionId == id)
        {
            return &row;
        }
    }
    return nullptr;
}

TEST(ShortcutCustomizationControllerTests, NoSnapshotProducesUnconfiguredState)
{
    ShortcutCustomizationControllerConfig config;
    config.availability = MakeAvailability();

    ShortcutCustomizationController controller(config);

    EXPECT_EQ(controller.GetModel().status,
              ShortcutCustomizationStatus::Unconfigured);
    EXPECT_TRUE(controller.GetModel().actions.empty());
    EXPECT_TRUE(HasCode(controller.GetModel().diagnostics,
                        "Customization.NoCompositionSnapshot"));
}

TEST(ShortcutCustomizationControllerTests, SafeActionCanBeRebound)
{
    const ResolvedEditorCompositionSnapshot snapshot = MakeSnapshot();
    ShortcutCustomizationControllerConfig config;
    config.snapshot = &snapshot;
    config.availability = MakeAvailability();
    ShortcutCustomizationController controller(config);

    ASSERT_TRUE(controller.SetShortcut("saga.command.file.save", "Ctrl+Alt+S"));

    const ShortcutCustomizationModel& model = controller.GetModel();
    EXPECT_TRUE(model.dirty);
    EXPECT_TRUE(model.restartRequired);
    const ShortcutCustomizationActionState* save =
        FindShortcutAction(model, "saga.command.file.save");
    ASSERT_NE(save, nullptr);
    ASSERT_TRUE(save->pendingChord.has_value());
    EXPECT_EQ(*save->pendingChord, "Ctrl+Alt+S");

    EditorCustomizationOverlay overlay = controller.BuildOverlayDelta();
    ASSERT_EQ(overlay.shortcutOverrides.size(), 1u);
    EXPECT_EQ(overlay.shortcutOverrides[0].actionId, "saga.command.file.save");
    EXPECT_EQ(overlay.shortcutOverrides[0].chord, "Ctrl+Alt+S");
    EXPECT_EQ(overlay.baseCompositionId, "saga.editor.default");
}

TEST(ShortcutCustomizationControllerTests, RejectsInvalidAndCollidingChords)
{
    const ResolvedEditorCompositionSnapshot snapshot = MakeSnapshot();
    ShortcutCustomizationControllerConfig config;
    config.snapshot = &snapshot;
    config.availability = MakeAvailability();
    ShortcutCustomizationController controller(config);

    EXPECT_FALSE(controller.SetShortcut("saga.command.file.save", "Ctrl+"));
    EXPECT_TRUE(HasCode(controller.GetModel().diagnostics,
                        "Customization.InvalidShortcutChord"));

    EXPECT_FALSE(controller.SetShortcut("saga.command.file.save", "Ctrl+Z"));
    EXPECT_TRUE(HasCode(controller.GetModel().diagnostics,
                        "Customization.ShortcutCollision"));
}

TEST(ShortcutCustomizationControllerTests, LockedActionCannotBeRebound)
{
    const ResolvedEditorCompositionSnapshot snapshot = MakeSnapshot();
    ShortcutCustomizationControllerConfig config;
    config.snapshot = &snapshot;
    config.availability = MakeAvailability();
    ShortcutCustomizationController controller(config);

    EXPECT_FALSE(controller.SetShortcut("saga.action.internal.mutate",
                                        "Ctrl+M"));
    EXPECT_TRUE(HasCode(controller.GetModel().diagnostics,
                        "Customization.InternalOnlyAction"));
}

TEST(ShortcutCustomizationSessionTests, SaveAndResetPreserveWorkspaceOverrides)
{
    const fs::path root =
        fs::temp_directory_path() / "saga_shortcut_customization_session";
    fs::remove_all(root);
    const ResolvedEditorCompositionSnapshot snapshot = MakeSnapshot();

    ShortcutCustomizationSession session;
    ShortcutCustomizationSessionConfig config;
    config.workspaceRoot = root;
    config.snapshot = &snapshot;
    config.availability = MakeAvailability();
    ASSERT_TRUE(session.Init(std::move(config)));

    EditorCustomizationOverlay existing;
    existing.schemaVersion = kCurrentEditorCustomizationOverlayVersion;
    existing.baseCompositionId = "saga.editor.default";
    existing.baseArtifactHash = "artifact-hash";
    existing.overlayId = "user.workspace.default";
    existing.visibilityOverrides.push_back({ "saga.panel.console", true });
    ASSERT_TRUE(WorkspaceCustomizationOverlayStore()
                    .Save(session.OverlayPath(), existing)
                    .succeeded);
    ASSERT_TRUE(session.ReloadOverlay().succeeded);

    ASSERT_TRUE(session.GetController()->SetShortcut(
        "saga.command.file.save",
        "Ctrl+Alt+S"));
    ASSERT_TRUE(session.SaveOverlay().succeeded);

    WorkspaceCustomizationOverlayLoadResult loadResult =
        WorkspaceCustomizationOverlayStore().Load(session.OverlayPath());
    ASSERT_TRUE(loadResult.overlay.has_value());
    ASSERT_EQ(loadResult.overlay->visibilityOverrides.size(), 1u);
    ASSERT_EQ(loadResult.overlay->shortcutOverrides.size(), 1u);

    ASSERT_TRUE(session.ResetShortcuts().succeeded);
    loadResult = WorkspaceCustomizationOverlayStore().Load(session.OverlayPath());
    ASSERT_TRUE(loadResult.overlay.has_value());
    EXPECT_EQ(loadResult.overlay->visibilityOverrides.size(), 1u);
    EXPECT_TRUE(loadResult.overlay->shortcutOverrides.empty());
}

TEST(ShortcutCustomizationPanelViewModelTests, ListsRowsAndUpdatesPendingState)
{
    const ResolvedEditorCompositionSnapshot snapshot = MakeSnapshot();
    ShortcutCustomizationSession session;
    ShortcutCustomizationSessionConfig config;
    config.snapshot = &snapshot;
    config.availability = MakeAvailability();
    ASSERT_TRUE(session.Init(std::move(config)));

    ShortcutCustomizationPanelViewModel viewModel(session);
    ShortcutCustomizationPanelViewState state = viewModel.GetState();
    const ShortcutCustomizationActionRow* save =
        FindShortcutViewRow(state, "saga.command.file.save");
    ASSERT_NE(save, nullptr);
    EXPECT_TRUE(save->editable);
    EXPECT_EQ(save->currentChord, "Ctrl+S");

    ASSERT_TRUE(viewModel.SetShortcut("saga.command.file.save",
                                      "Ctrl+Alt+S"));
    state = viewModel.GetState();
    save = FindShortcutViewRow(state, "saga.command.file.save");
    ASSERT_NE(save, nullptr);
    EXPECT_TRUE(save->pending);
    EXPECT_EQ(save->effectiveChord, "Ctrl+Alt+S");
    EXPECT_TRUE(state.restartRequired);
}

TEST(ShortcutCustomizationFeedbackTests, SuccessMessageIncludesRestartPolicy)
{
    ShortcutCustomizationSessionResult result;
    result.succeeded = true;

    const EditorNotification notification =
        MakeShortcutCustomizationNotification(
            ShortcutCustomizationFeedbackOperation::Save,
            result,
            true);

    EXPECT_EQ(notification.source, kShortcutCustomizationNotificationSource);
    EXPECT_EQ(notification.severity, EditorNotificationSeverity::Success);
    EXPECT_EQ(notification.message,
              "Shortcut preferences saved. Restart editor to apply shortcut changes.");
}

TEST(ShortcutCustomizationFeedbackTests, FailureMessageCarriesFirstDiagnosticDetail)
{
    ShortcutCustomizationSessionResult result;
    result.succeeded = false;
    result.diagnostics.push_back({
        EditorCustomizationDiagnosticSeverity::Error,
        "Customization.ShortcutCollision",
        "Shortcut chord is already assigned.",
        {},
        {},
    });

    const EditorNotification notification =
        MakeShortcutCustomizationNotification(
            ShortcutCustomizationFeedbackOperation::Import,
            result,
            false);

    EXPECT_EQ(notification.severity, EditorNotificationSeverity::Error);
    EXPECT_EQ(notification.message, "Shortcut preferences imported failed.");
    EXPECT_EQ(notification.detail,
              "Customization.ShortcutCollision: Shortcut chord is already assigned.");
}

} // namespace
