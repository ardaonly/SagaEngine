// SPDX-License-Identifier: MPL-2.0
/// @file WorkspaceCustomizationTestsSupport.h
/// @brief The fixtures and helpers the tests split out of WorkspaceCustomizationTests.cpp share.

#pragma once

#include "SagaEditor/Composition/ResolvedEditorCompositionSnapshot.h"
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

namespace WorkspaceCustomizationTestsSupport
{

using namespace SagaEditor;
namespace fs = std::filesystem;

[[nodiscard]] inline ResolvedEditorCompositionSnapshot MakeSnapshot()
{
    ResolvedEditorCompositionSnapshot snapshot;
    snapshot.compositionId = "saga.editor.default";
    snapshot.artifactHash = "artifact-hash";
    snapshot.isUsable = true;
    snapshot.panels.push_back({ { "saga.panel.hierarchy",
                                  "Hierarchy",
                                  "builtin",
                                  true,
                                  false,
                                  {} },
                                true,
                                "left" });
    snapshot.panels.push_back({ { "saga.panel.console",
                                  "Console",
                                  "builtin",
                                  false,
                                  false,
                                  {} },
                                false,
                                "bottom" });
    snapshot.panels.push_back({ { "saga.panel.internal.serviceGraph",
                                  "Service Graph",
                                  "builtin",
                                  false,
                                  true,
                                  {} },
                                false,
                                "right" });
    snapshot.panels.push_back({ { "saga.panel.missing",
                                  "Missing Implementation",
                                  "builtin",
                                  true,
                                  false,
                                  {} },
                                true,
                                "right" });
    snapshot.actions.push_back({ "saga.action.workspace.reset",
                                 "Reset Workspace",
                                 "Workspace",
                                 true,
                                 false });
    snapshot.actions.push_back({ "saga.command.file.save",
                                 "Save Scene",
                                 "File",
                                 true,
                                 false });
    snapshot.actions.push_back({ "saga.command.edit.undo",
                                 "Undo",
                                 "Edit",
                                 true,
                                 false });
    snapshot.actions.push_back({ "saga.action.internal.mutate",
                                 "Mutate Service Graph",
                                 "Internal",
                                 false,
                                 true });
    snapshot.shortcuts.push_back({ "saga.shortcut.file.save",
                                   "saga.command.file.save",
                                   "Ctrl+S" });
    snapshot.shortcuts.push_back({ "saga.shortcut.edit.undo",
                                   "saga.command.edit.undo",
                                   "Ctrl+Z" });
    snapshot.workspaces.push_back({ "saga.workspace.default",
                                    "Default",
                                    "saga.layout.default",
                                    { "saga.panel.hierarchy" } });
    return snapshot;
}

[[nodiscard]] inline EditorCustomizationAvailability MakeAvailability()
{
    EditorCustomizationAvailability availability;
    availability.registeredPanelIds = {
        "saga.panel.hierarchy",
        "saga.panel.console",
        "saga.panel.internal.serviceGraph",
    };
    availability.availableActionIds = {
        "saga.action.workspace.reset",
        "saga.command.file.save",
        "saga.command.edit.undo",
    };
    availability.shortcutAssignableActionIds = {
        "saga.action.workspace.reset",
        "saga.command.file.save",
        "saga.command.edit.undo",
    };
    availability.activeWorkspaceId = "saga.workspace.default";
    return availability;
}

[[nodiscard]] inline const WorkspaceCustomizationPanelState* FindPanel(
    const WorkspaceCustomizationModel& model,
    const std::string& id)
{
    for (const WorkspaceCustomizationPanelState& panel : model.panels)
    {
        if (panel.id == id)
        {
            return &panel;
        }
    }
    return nullptr;
}

[[nodiscard]] inline bool HasCode(
    const std::vector<EditorCustomizationDiagnostic>& diagnostics,
    const std::string& code)
{
    for (const EditorCustomizationDiagnostic& diagnostic : diagnostics)
    {
        if (diagnostic.code == code)
        {
            return true;
        }
    }
    return false;
}

inline void WriteFile(const fs::path& path, const std::string& text)
{
    fs::create_directories(path.parent_path());
    std::ofstream output(path, std::ios::trunc);
    output << text;
}

} // namespace WorkspaceCustomizationTestsSupport
