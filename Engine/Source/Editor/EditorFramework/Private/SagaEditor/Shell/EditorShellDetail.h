// SPDX-License-Identifier: MPL-2.0
/// @file EditorShellDetail.h
/// @brief What the EditorShell*.cpp files share. Private to them.

#pragma once

#include "SagaEditor/Shell/EditorShell.h"
#include "SagaEditor/SceneEditing/SceneSelectionIdentity.h"
#include "SagaEditor/Composition/EditorCompositionSession.h"
#include "SagaEditor/Composition/EditorCompositionShellAdapter.h"
#include "SagaEditor/Host/EditorHost.h"
#include "SagaEditor/Commands/CommandDispatcher.h"
#include "SagaEditor/Commands/CommandRegistry.h"
#include "SagaEditor/Commands/ShortcutManager.h"
#include "SagaEditor/Commands/UndoRedoStack.h"
#include "SagaEditor/Diagnostics/IEditorDiagnosticsService.h"
#include "SagaEditor/Extensions/ExtensionHost.h"
#include "SagaEditor/Notifications/EditorNotificationCenter.h"
#include "SagaEditor/Packages/PackageAuthoring.h"
#include "SagaEditor/Packages/PackageWorkflowController.h"
#include "SagaEditor/SceneEditing/SceneDocumentTransaction.h"
#include "SagaEditor/Settings/IEditorSettingsStore.h"
#include "SagaEditor/Workspace/EditorDocumentWorkspace.h"
#include "SagaEditor/Workspaces/UserWorkspace.h"
#include "SagaEditor/Preferences/EditorPreferences.h"
#include "SagaEditor/Play/PlayCheck.h"
#include "SagaEditor/Play/PlayProblemReport.h"
#include "SagaEditor/Play/NetworkCost.h"
#include "SagaEditor/Play/RuntimeProcessController.h"
#include "SagaEditor/Standalone/GameExport.h"
#include "SagaEditor/Standalone/GameExportPreflight.h"
#include "SagaEngine/Core/Platform/ProcessPaths.h"
#include "SagaEditor/Standalone/ExportedGame.h"
#include "SagaEditor/UI/IUIMainWindow.h"
#include "SagaEditor/Shell/ShellCommands.h"
#include "SagaEditor/Shell/PlayAvailability.h"
#include "SagaEditor/Shell/StudioLayout.h"
#include "SagaEditor/Panels/IPanel.h"
#include "SagaEditor/Documents/SourceDocuments.h"
#include <algorithm>
#include <atomic>
#include <mutex>
#include <cctype>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>
#include "SagaEditor/Panels/HierarchyPanel.h"
#include "SagaEditor/Panels/InspectorPanel.h"
#include "SagaEditor/Panels/AssetBrowserPanel.h"
#include "SagaEditor/Panels/KitPanel.h"
#include "SagaEditor/Panels/ProblemsPanel.h"
#include "SagaEditor/Panels/PackagesPanel.h"
#include "SagaEditor/Panels/PerformanceTransitionPanel.h"
#include "SagaEditor/Panels/CodeBoxPanel.h"
#include "SagaEditor/Panels/ConsolePanel.h"
#include "SagaEditor/Panels/GpuTimingsPanel.h"
#include "SagaEditor/Panels/LocalSessionPanel.h"
#include "SagaEditor/Panels/ReplayTimelinePanel.h"
#include "SagaEditor/Scripting/SagaScriptLanguageServiceSession.h"
#include "SagaEditor/Panels/WorldViewportPanel.h"
#include "SagaEditor/SceneEditing/GameplayPieces.h"
#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <string>

namespace SagaEditor::EditorShellDetail
{
/// Player windows a server Play opens on this computer.
constexpr std::uint32_t kLocalTestPlayers = 2;

/// The ranges a server Play can send its players, in metres; 0 is everything.
struct PlayerRangeChoice
{
    const char* commandId;
    const char* label;
    std::uint32_t metres;
};
constexpr std::array<PlayerRangeChoice, 3> kPlayerRanges{{
    {"saga.command.world.range_all", "Players Get Everything", 0},
    {"saga.command.world.range_50", "Players Get What Is Within 50 m", 50},
    {"saga.command.world.range_150", "Players Get What Is Within 150 m", 150},
}};

} // namespace SagaEditor::EditorShellDetail

namespace SagaEditor
{
using namespace EditorShellDetail;

// ─── Construction ─────────────────────────────────────────────────────────────

// Workers only touch this state. The normal workflow timer owns all UI calls.
struct EditorShell::ExportActivity
{
    std::chrono::steady_clock::time_point started = std::chrono::steady_clock::now();
    std::atomic_bool cancelled{false};
    std::mutex mutex;
    StandaloneBuildProgress progress;
    std::string launcher;
};

} // namespace SagaEditor
