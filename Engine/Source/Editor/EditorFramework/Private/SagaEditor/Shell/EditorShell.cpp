// SPDX-License-Identifier: MPL-2.0
/// @file EditorShell.cpp
/// @brief Main editor shell implementation.

#include "SagaEditor/Shell/EditorShell.h"
#include "SagaEditor/Shell/EditorShellDetail.h"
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

// Default Qt panels (concrete types live in the Qt backend)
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
namespace SagaEditor
{
using namespace EditorShellDetail;

EditorShell::EditorShell()  = default;
EditorShell::~EditorShell() = default;

// ─── Lifecycle ────────────────────────────────────────────────────────────────

bool EditorShell::Init(EditorHost&                    host,
                       std::unique_ptr<IUIMainWindow> window,
                       const EditorShellConfig&       cfg)
{
    m_host = &host;
    m_canReturnHome = static_cast<bool>(cfg.returnHome);
    m_workspaceChanged = cfg.workspaceChanged;
    m_dirtyChanged = cfg.dirtyChanged;
    m_lastDirty = false;
    m_window = std::move(window);
    if (!m_window)
        return false;

    m_window->SetTitle(cfg.windowTitle);
    m_window->SetSize(cfg.windowWidth, cfg.windowHeight);

    m_projectWorkflowController =
        std::make_unique<EditorProjectWorkflowController>(
            host.GetDocumentWorkspace(), cfg.projectWorkflowPrompts);
    m_window->SetOnClose([this]
    {
        return m_projectWorkflowController->CanClose() ==
            ProjectWorkflowOutcome::Completed;
    });
    m_window->SetOnCommand(
        [&host](const std::string& commandId)
        {
            (void)host.GetCommandDispatcher().Dispatch(commandId);
        });
    m_window->SetOnWorkflowStatePoll([this]
    {
        // A burst of edits can end before the journal's write interval elapses.
        // Drain it on the UI thread even if no more commands arrive.
        const auto now = std::chrono::steady_clock::now();
        if (m_host && now >= m_nextRecoveryFlush)
        {
            m_nextRecoveryFlush = now + TextDocument::RecoveryWriteInterval;
            const bool ok = m_host->GetDocumentWorkspace().FlushRecoveryCopies();
            if (!ok && !m_recoveryWarningShown)
                m_window->ShowToast("Some recovery copies are unavailable. Save your work "
                    "and check free space and project folder permissions.");
            m_recoveryWarningShown = !ok;
        }
        SyncWorkflowCommandState();
    });

    // RegisterShellCommands takes (registry, undoStack); the older one-arg
    // overload that took the whole host doesn't exist. Pull both services
    // off the host directly.
    RegisterShellCommands(host.GetCommandRegistry(),
                          host.GetUndoRedoStack());
    m_runtimeProcessController = std::make_unique<RuntimeProcessController>();
    m_runtimeExecutable = cfg.runtimeExecutable;
#if defined(_WIN32)
    // Callers name the runtime without a platform suffix; on Windows the file is SagaRuntime.exe.
    if (!m_runtimeExecutable.empty() && m_runtimeExecutable.extension().empty() &&
        !std::filesystem::exists(m_runtimeExecutable))
        m_runtimeExecutable += ".exe";
#endif
    host.GetCommandRegistry().Register({"saga.command.world.play", "Play", "World",
        [this, &host, runtimeExecutable = m_runtimeExecutable]
        {
            // One button: while the game runs, Play stops it.
            const auto state = m_runtimeProcessController->Snapshot().state;
            if (state == RuntimePlayState::Preparing || state == RuntimePlayState::Starting ||
                state == RuntimePlayState::Running)
            {
                m_runtimeProcessController->Stop();
                m_window->SetStatusMessage("Stopping the game...");
                return;
            }
            if (state == RuntimePlayState::Stopping) return;
            // Play is greyed out only without a project. Everything else that
            // stands in its way is cleared here or said in a note, never left
            // as a grey button with no reason.
            if (!host.GetDocumentWorkspace().IsOpen())
            {
                m_window->ShowToast("Open or create a project to play it.");
                return;
            }
            // A running check gives way to Play.
            if (m_gameCheck)
            {
                m_playAfterCheck = true;
                m_gameCheck->Stop();
                m_window->SetStatusMessage("Starting Play...");
                return;
            }
            m_quietCheckDue.reset();
            if (runtimeExecutable.empty() || !std::filesystem::exists(runtimeExecutable))
            {
                m_window->ShowToast("Play can't start: the game player (SagaRuntime) is missing from this engine build. Build Saga again.");
                return;
            }
            // Play runs what is on screen: like saving on run in other
            // engines, unsaved edits are saved first.
            auto& workspace = host.GetDocumentWorkspace();
            if (!workspace.DirtyDocumentIds().empty() && !workspace.SaveAll())
            {
                m_window->ShowToast("Could not save before Play. Open Problems to see why.");
                m_window->SetPanelVisible("saga.panel.problems", true);
                return;
            }
            if (!PackagesReadyFor("saga.command.world.play", "Play")) return;
            host.GetEditorDiagnosticsService().ClearSource(kPlayDiagnosticSource);
            host.GetEditorDiagnosticsService().ClearSource(kPlayWarningSource);
            const auto ticks = std::chrono::steady_clock::now().time_since_epoch().count();
            RuntimeProcessLaunchRequest request;
            request.playSessionId = "editor-play-" + std::to_string(ticks);
            request.runtimeExecutable = runtimeExecutable;
            if (m_playWithPlayers)
            {
                request.networkPlayers = kLocalTestPlayers;
                request.playerRange = m_playerRange;
                // Local Session's choice: record what each process keeps in step.
                if (const auto* local = dynamic_cast<const LocalSessionPanel*>(FindPanel("saga.panel.local_session")))
                    request.recordNetwork = local->RecordNextPlay();
            }
            const bool started = m_runtimeProcessController->Start(
                host.GetDocumentWorkspace(), std::move(request));
            if (!started) m_window->ShowToast("Play could not start. Open Problems to see why.");
            m_window->SetStatusMessage(!started ? "Play is already running." :
                m_playWithPlayers
                    ? "Compiling the game, then starting a server and 2 player windows..."
                    : "Compiling and starting the game...");
            if (!started) ReportPlayFailure();
            // Testing with players: Local Session opens under the scene, so the
            // server, both players and their events are in view while the
            // players run in their own windows.
            if (started && m_playWithPlayers)
            {
                m_window->SetPanelVisible("saga.panel.local_session", true);
                m_window->FocusPanel("saga.panel.local_session");
            }
        }});
    // A multiplayer game is tested the way players get it: the server runs
    // the rules and each window is one player who joined it.
    host.GetCommandRegistry().Register({"saga.command.world.play_single",
        "Single Player", "World", [this]
        {
            m_playWithPlayers = false;
            SyncPlayChoice();
            m_window->SetStatusMessage("Play opens one game window.");
        }});
    host.GetCommandRegistry().Register({"saga.command.world.play_server",
        "Server + 2 Players", "World", [this]
        {
            m_playWithPlayers = true;
            SyncPlayChoice();
            m_window->SetStatusMessage(
                "Play starts a server on this computer and opens 2 player windows that join it.");
        }});
    // How much of the world the server sends each player, as a game with
    // many players would set it.
    for (const PlayerRangeChoice& choice : kPlayerRanges)
        host.GetCommandRegistry().Register({choice.commandId, choice.label, "World",
            [this, choice]
            {
                m_playerRange = choice.metres;
                SyncPlayChoice();
                m_window->SetStatusMessage(choice.metres == 0
                    ? "A server Play sends each player every object."
                    : "A server Play sends each player only the objects within " +
                          std::to_string(choice.metres) + " m of their character.");
            }});
    // Restart beside Stop: stop the game, then start it again once it has stopped.
    host.GetCommandRegistry().Register({"saga.command.world.restart", "Restart", "World",
        [this]
        {
            const auto state = m_runtimeProcessController->Snapshot().state;
            if (state != RuntimePlayState::Preparing && state != RuntimePlayState::Starting &&
                state != RuntimePlayState::Running)
                return;
            m_restartAfterStop = true;
            m_runtimeProcessController->Stop();
            m_window->SetStatusMessage("Restarting the game...");
        }});
    host.GetCommandRegistry().Register({"saga.command.world.stop", "Stop", "World",
        [this]
        {
            m_runtimeProcessController->Stop();
            m_window->SetStatusMessage("Stopping the game...");
        }});
    host.GetCommandRegistry().Register({"saga.command.file.save", "Save All", "File",
        [this, &host]
        {
            const bool saved = host.GetDocumentWorkspace().SaveAll();
            m_window->SetStatusMessage(saved ? "All changes saved." :
                "Could not save. Open Problems to see why.");
            // A moment later Saga Check plays what was saved, without a
            // window, so a problem shows before Play is pressed.
            if (saved)
            {
                RefreshPackagesAfterSave();
                m_quietCheckDue = std::chrono::steady_clock::now() + std::chrono::seconds(2);
            }
            SyncWorkflowCommandState();
        }});
    host.GetCommandRegistry().Register({"saga.command.file.export_game", "Export Game", "File",
        [this] { StartGameExport(); }});
    // The Qt composition root replaces this with the Project Settings window.
    host.GetCommandRegistry().Register({"saga.command.file.project_settings",
        "Project Settings…", "File", [this]
        { m_window->SetStatusMessage("Project Settings is not available here."); }});
    host.GetCommandRegistry().Register({"saga.command.world.check", "Check Game", "World",
        [this] { StartGameCheck(); }});
    host.GetCommandRegistry().Register({"saga.command.file.open_project", "Open Project", "File",
        [this]
        {
            const auto outcome =
                m_projectWorkflowController->OpenProjectPrompted();
            if (outcome == ProjectWorkflowOutcome::Completed)
            {
                m_window->SetStatusMessage("Project opened.");
                if (auto* panel = dynamic_cast<PackagesPanel*>(
                        FindPanel("saga.panel.packages")))
                    panel->OpenOrRefresh();
                if (m_workspaceChanged)
                    m_workspaceChanged();
                OfferRecovery();
            }
            else if (outcome == ProjectWorkflowOutcome::Failed)
            {
                m_window->SetStatusMessage(
                    "Couldn't open that project, so the one you had is still open.");
                const auto& diagnostics = m_host->GetDocumentWorkspace().LastOpenDiagnostics();
                if (!diagnostics.empty())
                    m_window->ShowToast(diagnostics.front().message);
            }
        }});
    host.GetCommandRegistry().Register({"saga.command.file.new_project", "New Project", "File",
        [this]
        {
            const auto outcome =
                m_projectWorkflowController->CreateProjectPrompted();
            if (outcome == ProjectWorkflowOutcome::Completed)
            {
                m_window->SetStatusMessage(
                    "Created and opened your new project.");
                if (auto* panel = dynamic_cast<PackagesPanel*>(
                        FindPanel("saga.panel.packages")))
                    panel->OpenOrRefresh();
                if (m_workspaceChanged)
                    m_workspaceChanged();
            }
            else if (outcome == ProjectWorkflowOutcome::Failed)
                m_window->SetStatusMessage(
                    "Couldn't create the project, so nothing was made.");
        }});
    host.GetCommandRegistry().Register({"saga.command.file.exit", "Exit", "File",
        [this] { m_window->Close(); }});
    host.GetCommandRegistry().Register({"saga.command.file.new_scene_2d", "New 2D Scene", "File",
        [this] { NewScene(SceneDimension::TwoD); }});
    host.GetCommandRegistry().Register({"saga.command.file.new_scene_3d", "New 3D Scene", "File",
        [this] { NewScene(SceneDimension::ThreeD); }});
    host.GetCommandRegistry().Register({"saga.command.viewport.preview_sun",
        "Preview Sun", "View", [this]
        {
            auto* viewport = dynamic_cast<WorldViewportPanel*>(FindPanel("saga.panel.viewport"));
            if (viewport == nullptr)
            {
                m_window->SetStatusMessage("Open the scene first.");
                return;
            }
            viewport->SetPreviewSunEnabled(!viewport->PreviewSunEnabled());
            m_window->SetCommandChecked("saga.command.viewport.preview_sun",
                                        viewport->PreviewSunEnabled());
            m_window->SetStatusMessage(viewport->PreviewSunEnabled() ?
                "Preview sun on: scenes without a sun are lit by a stand-in." :
                "Preview sun off: scenes without a sun show only the sky.");
        }});
    // The Qt composition root replaces this with the Customize Editor window;
    // without one, the workspace panel is the place to customize.
    host.GetCommandRegistry().Register({"saga.command.editor.customize",
        "Customize Editor…", "View", [this]
        {
            if (FindPanel("saga.panel.customize_workspace") == nullptr)
            {
                m_window->SetStatusMessage("Customize Editor is not available here.");
                return;
            }
            m_window->SetPanelVisible("saga.panel.customize_workspace", true);
            m_window->FocusPanel("saga.panel.customize_workspace");
        }});
    // The Qt composition root replaces this with the AI Connection window.
    host.GetCommandRegistry().Register({"saga.command.editor.agent_link",
        "AI Connection…", "View", [this]
        {
            m_window->SetStatusMessage("AI Connection is not available here.");
        }});
    if (cfg.returnHome)
    {
        host.GetCommandRegistry().Register({"saga.command.file.close_project",
            "Close Project", "File", [this, returnHome = cfg.returnHome]
            {
                if (m_projectWorkflowController->CanClose() !=
                    ProjectWorkflowOutcome::Completed)
                    return;
                if (m_runtimeProcessController)
                    m_runtimeProcessController->Shutdown();
                if (m_gameCheck)
                {
                    m_gameCheck->Shutdown();
                    m_gameCheck.reset();
                }
                m_gameCheckQuiet = m_playAfterCheck = m_checkFoundSomething = false;
                m_afterPackagesCommand.clear();
                m_afterPackagesTries = 0;
                m_quietCheckDue.reset();
                returnHome();
            }});
    }
    WireNotificationSink();
    host.GetCommandRegistry().Register({
        "saga.command.package.enable_module", "Enable Package Module…",
        "Packages", [this]
        {
            (void)m_host->GetCommandDispatcher().Dispatch(
                "saga.command.view.packages");
            if (auto* panel = dynamic_cast<PackagesPanel*>(
                    FindPanel("saga.panel.packages")))
                panel->EnableSelected();
        }});
    host.GetCommandRegistry().Register({
        "saga.command.package.disable_module", "Disable Package Module…",
        "Packages", [this]
        {
            (void)m_host->GetCommandDispatcher().Dispatch(
                "saga.command.view.packages");
            if (auto* panel = dynamic_cast<PackagesPanel*>(
                    FindPanel("saga.panel.packages")))
                panel->DisableSelected();
        }});
    // Anything that writes the project file (a model from the Kit, say)
    // runs this so the package lock follows without a visit to Packages.
    host.GetCommandRegistry().Register({
        "saga.command.package.refresh", "Refresh Packages",
        "Packages", [this]
        {
            if (auto* panel = dynamic_cast<PackagesPanel*>(
                    FindPanel("saga.panel.packages")))
                panel->OpenOrRefresh();
        }});
    host.GetCommandRegistry().Register({
        "saga.command.package.retry_refresh", "Retry Package Refresh",
        "Packages", [this]
        {
            (void)m_host->GetCommandDispatcher().Dispatch(
                "saga.command.view.packages");
            if (auto* panel = dynamic_cast<PackagesPanel*>(
                    FindPanel("saga.panel.packages")))
                panel->RetryRefresh();
        }});
    host.GetCommandRegistry().Register({
        "saga.command.package.recover_transaction", "Recover Package Transaction…",
        "Packages", [this]
        {
            (void)m_host->GetCommandDispatcher().Dispatch(
                "saga.command.view.packages");
            if (auto* panel = dynamic_cast<PackagesPanel*>(
                    FindPanel("saga.panel.packages")))
                panel->InspectRecovery();
        }});
    host.GetCommandRegistry().Register({
        "saga.command.package.undo", "Package Undo…", "Packages", [this]
        {
            (void)m_host->GetCommandDispatcher().Dispatch(
                "saga.command.view.packages");
            if (auto* panel = dynamic_cast<PackagesPanel*>(
                    FindPanel("saga.panel.packages"))) panel->Undo();
        }});
    host.GetCommandRegistry().Register({
        "saga.command.package.redo", "Package Redo…", "Packages", [this]
        {
            (void)m_host->GetCommandDispatcher().Dispatch(
                "saga.command.view.packages");
            if (auto* panel = dynamic_cast<PackagesPanel*>(
                    FindPanel("saga.panel.packages"))) panel->Redo();
        }});
    RegisterLayoutCommands();

    BuildDefaultLayout();
    m_compositionOwnsToolbar = BuildCompositionLayout();
    m_window->ApplyShellLayout(m_layout);
    (void)ApplyCompositionShortcuts();

    if (cfg.registerDefaultPanels)
    {
        RegisterDefaultPanels();
        if (host.GetDocumentWorkspace().IsOpen())
            if (auto* panel = dynamic_cast<PackagesPanel*>(
                    FindPanel("saga.panel.packages")))
                panel->OpenOrRefresh();
    }
    SyncWorkflowCommandState();
    (void)ApplyCompositionPanelVisibility();
    // Saga Studio is one editor: how deep a behavior goes is chosen per
    // behavior in Properties, not by a project-wide mode.
    host.GetEditorPreferences().SetOnChanged([this]
    {
        if (m_host)
            ApplyPresentation();
    });
    ApplyStudioLayout(true);
    if (cfg.showOnInit)
    {
        if (cfg.maximized)
            m_window->ShowMaximized();
        else
            m_window->Show();
    }

    host.GetExtensionHost().SetShell(*this);
    return true;
}

void EditorShell::Shutdown()
{
    if (m_exportActivity) m_exportActivity->cancelled = true;
    if (m_gameExport.valid())
    {
        m_gameExport.wait();
        m_gameExport = {};
    }
    m_exportActivity.reset();
    if (m_host && m_window)
        m_host->GetExtensionHost().ShutdownAll();
    if (m_window)
        m_window->SetOnWorkflowStatePoll({});

    m_projectWorkflowController.reset();
    if (m_runtimeProcessController)
    {
        m_runtimeProcessController->Shutdown();
        m_runtimeProcessController.reset();
    }
    if (m_gameCheck)
    {
        m_gameCheck->Shutdown();
        m_gameCheck.reset();
    }
    if (m_host && m_window)
    {
        SaveLayout();
        m_host->GetSettingsStore().Flush();
    }
    if (m_host)
        m_host->GetEditorPreferences().SetOnChanged({});
    if (m_host && m_notificationSubscription !=
                      kInvalidEditorNotificationSubscription)
    {
        m_host->GetEditorNotificationCenter().Unsubscribe(
            m_notificationSubscription);
        m_notificationSubscription = kInvalidEditorNotificationSubscription;
    }

    for (auto& panel : m_panels)
        panel->OnShutdown();

    m_panels.clear();
    m_window.reset();
}

// ─── Panel Management ─────────────────────────────────────────────────────────

void EditorShell::RegisterPanel(std::unique_ptr<IPanel> panel, UIDockArea area)
{
    panel->OnInit();
    const std::string panelId = panel->GetPanelId();
    const std::string panelTitle = panel->GetTitle();
    m_window->DockPanel(panel->DockWidget(),
                        panelId,
                        panelTitle,
                        ResolveCompositionDockArea(panelId, area));
    m_panels.push_back(std::move(panel));

    const auto viewCommandForPanel = [](const std::string& id) -> std::string
    {
        if (id == "saga.panel.hierarchy") return "saga.command.view.hierarchy";
        if (id == "saga.panel.inspector") return "saga.command.view.inspector";
        if (id == "saga.panel.kit") return "saga.command.view.kit";
        if (id == "saga.panel.assetbrowser") return "saga.command.view.project_sources";
        if (id == "saga.panel.code_box") return "saga.command.view.code_box";
        if (id == "saga.panel.problems") return "saga.command.view.problems";
        if (id == "saga.panel.packages") return "saga.command.view.packages";
        if (id == "saga.panel.performance_transition")
            return "saga.command.view.performance_transition";
        if (id == "saga.panel.console") return "saga.command.view.console";
        if (id == "saga.panel.gpu_timings") return "saga.command.view.gpu_timings";
        if (id == "saga.panel.local_session") return "saga.command.view.local_session";
        if (id == "saga.panel.replay_timeline") return "saga.command.view.replay_timeline";
        if (id == "saga.panel.customize_workspace")
            return "saga.command.view.customize_workspace";
        return {};
    };
    const std::string viewCommand = viewCommandForPanel(panelId);
    if (!viewCommand.empty())
    {
        m_host->GetCommandRegistry().Register({
            viewCommand,
            panelTitle,
            "View",
            [this, panelId]()
            {
                m_window->SetPanelVisible(panelId, true);
                m_window->FocusPanel(panelId);
            },
            true
        });
    }

    if (const std::optional<bool> compositionVisible =
            GetCompositionPanelVisibility(panelId))
    {
        m_window->SetPanelVisible(panelId, *compositionVisible);
    }
    (void)ApplyCompositionPanelVisibility();
    m_host->RefreshWorkspaceCustomizationAvailability(GetRegisteredPanelIds());
}

IPanel* EditorShell::FindPanel(const std::string& panelId) const
{
    for (const auto& p : m_panels)
    {
        if (p->GetPanelId() == panelId)
            return p.get();
    }
    return nullptr;
}

std::vector<std::string> EditorShell::GetRegisteredPanelTitles() const
{
    std::vector<std::string> titles;
    titles.reserve(m_panels.size());
    for (const auto& panel : m_panels)
    {
        titles.push_back(panel->GetTitle());
    }
    return titles;
}

// ─── Shell Chrome ─────────────────────────────────────────────────────────────

void EditorShell::SetShellLayout(ShellLayout layout)
{
    m_layout = std::move(layout);
    m_window->ApplyShellLayout(m_layout);
}

const ShellLayout& EditorShell::GetShellLayout() const noexcept
{
    return m_layout;
}

const std::string& EditorShell::GetActiveLayoutPresetId() const noexcept
{
    return m_activeLayoutPresetId;
}

const std::vector<std::string>& EditorShell::GetActiveToolbarCommands() const noexcept
{
    return m_activeToolbarCommands;
}

const std::vector<std::string>& EditorShell::GetActiveToolCommands() const noexcept
{
    return m_activeToolCommands;
}

// ─── Accessors ────────────────────────────────────────────────────────────────

IUIMainWindow& EditorShell::GetMainWindow() noexcept { return *m_window; }
EditorHost&    EditorShell::GetHost()       noexcept { return *m_host; }

bool EditorShell::CanCloseWorkspace()
{
    return !m_projectWorkflowController ||
        m_projectWorkflowController->CanClose() == ProjectWorkflowOutcome::Completed;
}

} // namespace SagaEditor
