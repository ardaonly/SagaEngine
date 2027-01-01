// SPDX-License-Identifier: MPL-2.0
/// @file WorkspaceCustomizationSessionTests.cpp
/// @brief Workspace customization session tests.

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

TEST(WorkspaceCustomizationSessionTests, SaveAndResetOperateOnSafeOverlayStore)
{
    const fs::path root =
        fs::temp_directory_path() / "saga_workspace_customization_session";
    fs::remove_all(root);
    const ResolvedEditorCompositionSnapshot snapshot = MakeSnapshot();

    EditorDiagnosticsService diagnostics;
    WorkspaceCustomizationSessionConfig config;
    config.workspaceRoot = root;
    config.snapshot = &snapshot;
    config.availability = MakeAvailability();
    config.availability.registeredPanelIds.push_back("saga.panel.missing");
    config.diagnosticsService = &diagnostics;

    WorkspaceCustomizationSession session;
    ASSERT_TRUE(session.Init(std::move(config)));
    ASSERT_NE(session.GetController(), nullptr);
    ASSERT_TRUE(session.GetController()->TogglePanelVisibility(
        "saga.panel.hierarchy",
        false));

    WorkspaceCustomizationSessionResult saveResult = session.SaveOverlay();
    ASSERT_TRUE(saveResult.succeeded);
    EXPECT_TRUE(fs::exists(session.OverlayPath()));

    EditorCustomizationOverlayLoader loader;
    EditorCustomizationOverlayLoadResult loadResult =
        loader.LoadFile(session.OverlayPath());
    ASSERT_TRUE(loadResult.overlay.has_value());
    ASSERT_EQ(loadResult.overlay->visibilityOverrides.size(), 1u);
    EXPECT_EQ(loadResult.overlay->visibilityOverrides[0].panelId,
              "saga.panel.hierarchy");

    WorkspaceCustomizationSessionResult resetResult = session.ResetOverlay();
    EXPECT_TRUE(resetResult.succeeded);
    EXPECT_FALSE(fs::exists(session.OverlayPath()));
    EXPECT_FALSE(session.GetModel().dirty);
    EXPECT_TRUE(diagnostics.GetAll().empty());
}

TEST(WorkspaceCustomizationSessionTests, ExportWritesLoadableOverlay)
{
    const fs::path root =
        fs::temp_directory_path() / "saga_workspace_customization_export";
    fs::remove_all(root);
    const fs::path exportPath = root / "exported.overlay.json";
    const ResolvedEditorCompositionSnapshot snapshot = MakeSnapshot();

    WorkspaceCustomizationSession session;
    WorkspaceCustomizationSessionConfig config;
    config.workspaceRoot = root;
    config.snapshot = &snapshot;
    config.availability = MakeAvailability();
    ASSERT_TRUE(session.Init(std::move(config)));
    ASSERT_NE(session.GetController(), nullptr);
    ASSERT_TRUE(session.GetController()->TogglePanelVisibility(
        "saga.panel.hierarchy",
        false));

    WorkspaceCustomizationSessionResult exportResult =
        session.ExportOverlay(exportPath);
    ASSERT_TRUE(exportResult.succeeded);

    EditorCustomizationOverlayLoader loader;
    EditorCustomizationOverlayLoadResult loadResult =
        loader.LoadFile(exportPath);
    ASSERT_TRUE(loadResult.overlay.has_value());
    EXPECT_FALSE(HasErrorCompositionDiagnostic(loadResult.diagnostics));
    EXPECT_EQ(loadResult.overlay->baseCompositionId, "saga.editor.default");
    ASSERT_EQ(loadResult.overlay->visibilityOverrides.size(), 1u);
    EXPECT_EQ(loadResult.overlay->visibilityOverrides[0].panelId,
              "saga.panel.hierarchy");
    EXPECT_FALSE(loadResult.overlay->visibilityOverrides[0].visible);
}

TEST(WorkspaceCustomizationSessionTests, ImportValidOverlayReplacesDefaultOverlay)
{
    const fs::path root =
        fs::temp_directory_path() / "saga_workspace_customization_import";
    fs::remove_all(root);
    const fs::path importPath = root / "incoming.overlay.json";
    const ResolvedEditorCompositionSnapshot snapshot = MakeSnapshot();

    EditorCustomizationOverlay incoming;
    incoming.schemaVersion = kCurrentEditorCustomizationOverlayVersion;
    incoming.baseCompositionId = "saga.editor.default";
    incoming.baseArtifactHash = "artifact-hash";
    incoming.overlayId = "imported.workspace";
    incoming.visibilityOverrides.push_back({ "saga.panel.console", true });

    WorkspaceCustomizationOverlayStore store;
    ASSERT_TRUE(store.Save(importPath, incoming).succeeded);

    WorkspaceCustomizationSession session;
    WorkspaceCustomizationSessionConfig config;
    config.workspaceRoot = root;
    config.snapshot = &snapshot;
    config.availability = MakeAvailability();
    ASSERT_TRUE(session.Init(std::move(config)));

    WorkspaceCustomizationSessionResult importResult =
        session.ImportOverlay(importPath);
    ASSERT_TRUE(importResult.succeeded);
    EXPECT_TRUE(fs::exists(session.OverlayPath()));

    const WorkspaceCustomizationPanelState* console =
        FindPanel(session.GetModel(), "saga.panel.console");
    ASSERT_NE(console, nullptr);
    ASSERT_TRUE(console->pendingVisible.has_value());
    EXPECT_TRUE(*console->pendingVisible);
    EXPECT_TRUE(session.GetModel().restartRequired);

    EditorCustomizationOverlayLoadResult loadResult =
        EditorCustomizationOverlayLoader().LoadFile(session.OverlayPath());
    ASSERT_TRUE(loadResult.overlay.has_value());
    ASSERT_EQ(loadResult.overlay->visibilityOverrides.size(), 1u);
    EXPECT_EQ(loadResult.overlay->visibilityOverrides[0].panelId,
              "saga.panel.console");
}

TEST(WorkspaceCustomizationSessionTests, ImportInvalidJsonPreservesCurrentOverlay)
{
    const fs::path root =
        fs::temp_directory_path() /
        "saga_workspace_customization_import_invalid";
    fs::remove_all(root);
    const fs::path importPath = root / "invalid.overlay.json";
    const ResolvedEditorCompositionSnapshot snapshot = MakeSnapshot();

    WorkspaceCustomizationSession session;
    WorkspaceCustomizationSessionConfig config;
    config.workspaceRoot = root;
    config.snapshot = &snapshot;
    config.availability = MakeAvailability();
    ASSERT_TRUE(session.Init(std::move(config)));
    ASSERT_NE(session.GetController(), nullptr);
    ASSERT_TRUE(session.GetController()->TogglePanelVisibility(
        "saga.panel.hierarchy",
        false));
    ASSERT_TRUE(session.SaveOverlay().succeeded);

    WriteFile(importPath, "{ invalid json");
    WorkspaceCustomizationSessionResult importResult =
        session.ImportOverlay(importPath);
    EXPECT_FALSE(importResult.succeeded);
    EXPECT_TRUE(HasErrorCustomizationDiagnostic(importResult.diagnostics));

    EditorCustomizationOverlayLoadResult loadResult =
        EditorCustomizationOverlayLoader().LoadFile(session.OverlayPath());
    ASSERT_TRUE(loadResult.overlay.has_value());
    ASSERT_EQ(loadResult.overlay->visibilityOverrides.size(), 1u);
    EXPECT_EQ(loadResult.overlay->visibilityOverrides[0].panelId,
              "saga.panel.hierarchy");
}

TEST(WorkspaceCustomizationSessionTests, ImportUnsafeOverlayIsRejected)
{
    const fs::path root =
        fs::temp_directory_path() /
        "saga_workspace_customization_import_unsafe";
    fs::remove_all(root);
    const fs::path importPath = root / "unsafe.overlay.json";
    const ResolvedEditorCompositionSnapshot snapshot = MakeSnapshot();

    EditorCustomizationOverlay incoming;
    incoming.schemaVersion = kCurrentEditorCustomizationOverlayVersion;
    incoming.baseCompositionId = "saga.editor.default";
    incoming.baseArtifactHash = "artifact-hash";
    incoming.overlayId = "imported.workspace";
    incoming.visibilityOverrides.push_back(
        { "saga.panel.internal.serviceGraph", true });

    WorkspaceCustomizationOverlayStore store;
    ASSERT_TRUE(store.Save(importPath, incoming).succeeded);

    WorkspaceCustomizationSession session;
    WorkspaceCustomizationSessionConfig config;
    config.workspaceRoot = root;
    config.snapshot = &snapshot;
    config.availability = MakeAvailability();
    ASSERT_TRUE(session.Init(std::move(config)));

    WorkspaceCustomizationSessionResult importResult =
        session.ImportOverlay(importPath);
    EXPECT_FALSE(importResult.succeeded);
    EXPECT_TRUE(HasCode(importResult.diagnostics,
                        "Customization.InternalOnlyPanel"));
    EXPECT_FALSE(fs::exists(session.OverlayPath()));
}

TEST(WorkspaceCustomizationSessionTests, ImportRejectsNonWorkspaceOverrides)
{
    const fs::path root =
        fs::temp_directory_path() /
        "saga_workspace_customization_import_shortcuts";
    fs::remove_all(root);
    const fs::path importPath = root / "shortcut.overlay.json";
    const ResolvedEditorCompositionSnapshot snapshot = MakeSnapshot();

    EditorCustomizationOverlay incoming;
    incoming.schemaVersion = kCurrentEditorCustomizationOverlayVersion;
    incoming.baseCompositionId = "saga.editor.default";
    incoming.baseArtifactHash = "artifact-hash";
    incoming.overlayId = "imported.workspace";
    incoming.shortcutOverrides.push_back(
        { "saga.action.workspace.reset", "Ctrl+R" });

    WorkspaceCustomizationOverlayStore store;
    ASSERT_TRUE(store.Save(importPath, incoming).succeeded);

    WorkspaceCustomizationSession session;
    WorkspaceCustomizationSessionConfig config;
    config.workspaceRoot = root;
    config.snapshot = &snapshot;
    config.availability = MakeAvailability();
    ASSERT_TRUE(session.Init(std::move(config)));

    WorkspaceCustomizationSessionResult importResult =
        session.ImportOverlay(importPath);
    EXPECT_FALSE(importResult.succeeded);
    EXPECT_TRUE(HasCode(importResult.diagnostics,
                        "Customization.InvalidOverlay"));
    EXPECT_FALSE(fs::exists(session.OverlayPath()));
}

TEST(WorkspaceCustomizationSessionTests, InvalidOverlayPublishesDiagnostics)
{
    const fs::path root =
        fs::temp_directory_path() / "saga_workspace_customization_session_invalid";
    fs::remove_all(root);
    const ResolvedEditorCompositionSnapshot snapshot = MakeSnapshot();
    const fs::path overlayPath =
        WorkspaceCustomizationOverlayPolicy().GetDefaultOverlayPath(root);
    WriteFile(overlayPath, "{ invalid json");

    EditorDiagnosticsService diagnostics;
    WorkspaceCustomizationSessionConfig config;
    config.workspaceRoot = root;
    config.snapshot = &snapshot;
    config.availability = MakeAvailability();
    config.diagnosticsService = &diagnostics;

    WorkspaceCustomizationSession session;
    ASSERT_TRUE(session.Init(std::move(config)));

    const auto hasParseDiagnostic =
        std::any_of(diagnostics.GetAll().begin(),
                    diagnostics.GetAll().end(),
                    [](const EditorDiagnostic& diagnostic)
                    {
                        return diagnostic.source ==
                                   "editor.customization.workspace" &&
                               diagnostic.code ==
                                   "CompositionOverlay.JsonParseFailed";
                    });
    EXPECT_TRUE(hasParseDiagnostic);
}

} // namespace

TEST(WorkspaceCustomizationSessionTests, BuiltInLayoutWithoutCompositionShowsNoProblem)
{
    const fs::path root =
        fs::temp_directory_path() / "saga_customization_without_composition";
    fs::remove_all(root);
    EditorDiagnosticsService diagnostics;

    WorkspaceCustomizationSessionConfig workspaceConfig;
    workspaceConfig.workspaceRoot = root;
    workspaceConfig.diagnosticsService = &diagnostics;
    WorkspaceCustomizationSession workspace;
    ASSERT_TRUE(workspace.Init(std::move(workspaceConfig)));
    workspace.RefreshAvailability(MakeAvailability());

    ShortcutCustomizationSessionConfig shortcutConfig;
    shortcutConfig.workspaceRoot = root;
    shortcutConfig.diagnosticsService = &diagnostics;
    ShortcutCustomizationSession shortcuts;
    ASSERT_TRUE(shortcuts.Init(std::move(shortcutConfig)));
    shortcuts.RefreshAvailability(MakeAvailability());

    // The panels still know why they are locked; Problems stays clear.
    EXPECT_FALSE(workspace.Diagnostics().empty());
    EXPECT_TRUE(diagnostics.GetAll().empty());
    fs::remove_all(root);
}
