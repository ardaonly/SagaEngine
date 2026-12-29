// SPDX-License-Identifier: MPL-2.0
/// @file EditorShell.cpp
/// @brief Main editor shell implementation.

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
#include "SagaEditor/Standalone/NativeAotCompiler.h"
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

namespace
{

constexpr const char* kCompositionShellDiagnosticSource =
    "editor.composition.shell";
// Bumped when Saga Studio's default placement changes, so every editor
// starts once from it instead of a placement saved for the older one.
constexpr const char* kStudioLayoutVersionKey = "Editor/StudioLayout/version";
constexpr const char* kStudioLayoutVersion = "1";
// Where each behavior's Settings, Blocks or C# choice is kept, by its
// module id written with plain characters only.
constexpr const char* kBehaviorDepthSettingPrefix = "Editor/BehaviorDepth/v1/";

[[nodiscard]] std::string BehaviorDepthKey(const std::string& moduleId)
{
    std::string key = kBehaviorDepthSettingPrefix;
    for (const char c : moduleId)
        key += (std::isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '.') ? c : '_';
    return key;
}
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
std::optional<std::vector<std::uint8_t>> DecodeHex(const std::string& text)
{
    if (text.size() % 2 != 0) return std::nullopt;
    std::vector<std::uint8_t> result;
    result.reserve(text.size() / 2);
    for (std::size_t index = 0; index < text.size(); index += 2)
    {
        unsigned int value = 0;
        const auto parsed = std::from_chars(text.data() + index, text.data() + index + 2,
                                            value, 16);
        if (parsed.ec != std::errc{} || parsed.ptr != text.data() + index + 2)
            return std::nullopt;
        result.push_back(static_cast<std::uint8_t>(value));
    }
    return result;
}

/// The View menu: every panel a game maker opens; the engine's console and
/// GPU timings join it once technical details are on.
std::vector<MenuItemDescriptor> ViewMenuItems(bool technicalDetails)
{
    std::vector<MenuItemDescriptor> items{
        { "Objects",         "saga.command.view.hierarchy",     "",             false },
        { "Properties",      "saga.command.view.inspector",     "",             false },
        { "Kit",             "saga.command.view.kit",           "",             false },
        { "Project",         "saga.command.view.project_sources","",            false },
        { "Code Box",        "saga.command.view.code_box",      "",             false },
        { "Problems",        "saga.command.view.problems",      "",             false },
        { "Packages",        "saga.command.view.packages",      "",             false },
        { "Gameplay Performance", "saga.command.view.performance_transition", "", false },
        { "Console",         "saga.command.view.console",       "",             false },
        { "Local Session",   "saga.command.view.local_session", "",             false },
        { "GPU Timings",     "saga.command.view.gpu_timings",   "",             false },
        { "Replay Timeline", "saga.command.view.replay_timeline", "",           false },
        { "", "", "", true },
        { "Preview Sun",     "saga.command.viewport.preview_sun", "",           false },
        { "", "", "", true },
        { "Customize Editor…", "saga.command.editor.customize", "Ctrl+,",       false },
    };
    std::vector<std::string_view> hidden;
    if (!technicalDetails)
        hidden = {"saga.command.view.console", "saga.command.view.gpu_timings"};
    std::erase_if(items, [&hidden](const MenuItemDescriptor& item)
    { return std::find(hidden.begin(), hidden.end(), item.commandId) != hidden.end(); });
    return items;
}

/// The status bar's first line: how Saga Studio is used.
constexpr const char* kStudioHint =
    "Add parts from the Kit, change them on the right, and choose Blocks under How deep to open a behavior's blocks.";

[[nodiscard]] bool SameDiagnosticIdentity(const EditorDiagnostic& lhs,
                                          const EditorDiagnostic& rhs)
{
    return lhs.severity == rhs.severity &&
           lhs.code == rhs.code &&
           lhs.message == rhs.message &&
           lhs.location.resource == rhs.location.resource &&
           lhs.location.line == rhs.location.line &&
           lhs.location.column == rhs.location.column;
}

} // namespace

// ─── Construction ─────────────────────────────────────────────────────────────

// Workers only touch this state. The normal workflow timer owns all UI calls.
struct EditorShell::ExportActivity
{
    std::atomic_bool cancelled{false};
    std::mutex mutex;
    StandaloneBuildProgress progress;
    std::string launcher;
};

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

// ─── Internals ────────────────────────────────────────────────────────────────

void EditorShell::RegisterDefaultPanels()
{
    auto hierarchy = std::make_unique<HierarchyPanel>();
    auto* hierarchyPanel = hierarchy.get();
    hierarchy->SetDocumentWorkspace(&m_host->GetDocumentWorkspace());
    hierarchy->SetUndoRedoStack(&m_host->GetUndoRedoStack());
    hierarchy->SetSelectionManager(&m_host->GetSelectionManager());
    hierarchy->SetNewSceneAction([this](SceneDimension dimension) { NewScene(dimension); });
    hierarchy->SetStartSceneAction([this](const std::string& sceneId)
    {
        const auto problem = m_host->GetDocumentWorkspace().SetStartScene(sceneId);
        if (!problem.empty())
        {
            m_window->SetStatusMessage(problem);
            return;
        }
        // The scene list in the project file changed, so the lock follows it.
        if (auto* panel = dynamic_cast<PackagesPanel*>(FindPanel("saga.panel.packages")))
            panel->OpenOrRefresh();
        m_window->SetStatusMessage("An exported game now starts in this scene.");
    });
    // During a server Play the game measures what each object sends.
    hierarchy->SetNetworkCostSource([this] { return CurrentPlaySession(); });
    RegisterPanel(std::move(hierarchy), UIDockArea::Left);
    auto kit = std::make_unique<KitPanel>();
    kit->SetCommandRunner([this](const std::string& commandId)
    {
        if (m_host)
            (void)m_host->GetCommandDispatcher().Dispatch(commandId);
    });
    kit->SetDocumentWorkspace(&m_host->GetDocumentWorkspace());
    kit->SetUndoRedoStack(&m_host->GetUndoRedoStack());
    kit->SetSelectionManager(&m_host->GetSelectionManager());
    RegisterPanel(std::move(kit), UIDockArea::Left);
    auto viewport = std::make_unique<WorldViewportPanel>();
    viewport->SetContentListener([this](const std::filesystem::path& root)
    {
        if (auto* panel = dynamic_cast<KitPanel*>(FindPanel("saga.panel.kit")))
            panel->SetPictureContent(root);
    });
    viewport->SetDocumentWorkspace(&m_host->GetDocumentWorkspace());
    viewport->SetSelectionManager(&m_host->GetSelectionManager());
    viewport->SetUndoRedoStack(&m_host->GetUndoRedoStack());
    // The scene bar's 2D/3D choice runs the same command as the menus.
    viewport->SetCommandRunner([this](const std::string& commandId)
    {
        if (m_host)
            (void)m_host->GetCommandDispatcher().Dispatch(commandId);
    });
    auto* viewportPanel = viewport.get();
    RegisterPanel(std::move(viewport), UIDockArea::Center);
    auto inspector = std::make_unique<InspectorPanel>();
    inspector->SetDocumentWorkspace(&m_host->GetDocumentWorkspace());
    inspector->SetSelectionManager(&m_host->GetSelectionManager());
    inspector->SetUndoRedoStack(&m_host->GetUndoRedoStack());
    inspector->SetEditAppearanceHandler([this](const std::string& entityId)
    {
        if (auto* panel = dynamic_cast<KitPanel*>(FindPanel("saga.panel.kit")))
            panel->EditAppearance(entityId);
    }, [this]
    {
        if (auto* panel = dynamic_cast<KitPanel*>(FindPanel("saga.panel.kit")))
            panel->RefreshCanvas();
    });
    auto* inspectorPanel = inspector.get();
    RegisterPanel(std::move(inspector), UIDockArea::Right);
    auto sources = std::make_unique<AssetBrowserPanel>();
    sources->SetDocumentWorkspace(&m_host->GetDocumentWorkspace());
    auto* sourcesPanel = sources.get();
    RegisterPanel(std::move(sources), UIDockArea::Bottom);
    auto codeBox = std::make_unique<CodeBoxPanel>();
    codeBox->SetDocumentWorkspace(&m_host->GetDocumentWorkspace());
    codeBox->SetUndoRedoStack(&m_host->GetUndoRedoStack());
    codeBox->SetCommandDispatcher(&m_host->GetCommandDispatcher());
    codeBox->SetAnalysisCoordinator(&m_host->GetScriptAnalysisCoordinator());
    codeBox->SetProjectionSession(&m_host->GetScriptProjectionSession());
    codeBox->SetLanguageServiceSession(&m_host->GetSagaScriptLanguageServiceSession());
    // High or low blocks are a personal choice.
    codeBox->SetOnBlockDepthChosen([this](const std::string& depth)
    {
        if (m_host)
            (void)m_host->GetEditorPreferences().SetBlockDepth(depth);
    });
    // "Add package" under the blocks' list opens the packages.
    codeBox->SetOpenPackages([this]
    { (void)m_host->GetCommandDispatcher().Dispatch("saga.command.view.packages"); });
    auto* codeBoxPanel = codeBox.get();
    m_codeBoxPanel = codeBoxPanel;
    // "Show range in scene" draws a distance setting as a ring in the scene.
    inspectorPanel->SetShowRangeHandler([this](const std::string& entityId, std::optional<float> meters)
    {
        if (auto* viewport = dynamic_cast<WorldViewportPanel*>(FindPanel("saga.panel.viewport")))
            viewport->ShowRange(entityId, meters);
    });
    inspectorPanel->SetOpenScriptHandler([this, codeBoxPanel](CSharpSourceDocument& script)
    {
        // Blocks offer what fits the scene they move things in.
        const auto* scene = m_host->GetDocumentWorkspace().ActiveScene();
        codeBoxPanel->SetSceneTwoDimensional(scene && scene->Dimension() == SceneDimension::TwoD);
        codeBoxPanel->OpenScript(script);
        if (!m_window) return;
        m_window->SetPanelVisible(codeBoxPanel->GetPanelId(), true);
        m_window->FocusPanel(codeBoxPanel->GetPanelId());
    });
    // Each behavior keeps how deep it is worked on: with its settings in
    // Properties, or as blocks or C# in the Code Box under the scene.
    inspectorPanel->SetBehaviorDepthHandlers(
        [this](const std::string& moduleId)
        {
            return m_host ? m_host->GetSettingsStore().GetString(BehaviorDepthKey(moduleId), "settings")
                          : std::string("settings");
        },
        [this, codeBoxPanel](CSharpSourceDocument* script, const std::string& moduleId,
                             const std::string& depth)
        {
            if (!m_host || !m_window) return;
            auto& settings = m_host->GetSettingsStore();
            settings.SetString(BehaviorDepthKey(moduleId), depth);
            settings.Flush();
            if (depth == "settings" || !script)
            {
                // Its settings are enough: the drawer closes and the scene has the room.
                m_window->SetPanelVisible(codeBoxPanel->GetPanelId(), false);
                return;
            }
            codeBoxPanel->OpenScript(*script);
            codeBoxPanel->ChooseView(depth);
            m_window->SetPanelVisible(codeBoxPanel->GetPanelId(), true);
            m_window->FocusPanel(codeBoxPanel->GetPanelId());
        });
    // The blocks' "+ New script" gives the selected object another C# file.
    codeBoxPanel->SetOnNewScript([inspectorPanel] { return inspectorPanel->AddNewScript(); });
    // The bin beside a listed script takes it off the selected object.
    codeBoxPanel->SetOnRemoveScript([inspectorPanel](CSharpSourceDocument& script)
    { return inspectorPanel->RemoveScriptFromSelected(script); });
    // Delete Script takes the script off every object that runs it, then
    // out of the project; the Code Box asks first, over itself.
    codeBoxPanel->SetOnDeleteScript({}, [this, inspectorPanel](CSharpSourceDocument& script) -> std::string
    {
        if (!m_host) return "Open a project first.";
        if (auto failure = inspectorPanel->RemoveScriptEverywhere(script); !failure.empty()) return failure;
        return m_host->GetDocumentWorkspace().DeleteScript(script);
    });
    // An event's blocks let go on an object in Objects are copied to the
    // script it runs first, or to a new one named after it.
    codeBoxPanel->SetOnStackLetGo([this, hierarchyPanel, inspectorPanel, codeBoxPanel](
        int x, int y, const std::string& event, const std::string& code) -> std::string
    {
        const auto target = hierarchyPanel->ObjectAt(x, y);
        if (!target) return {};
        CSharpSourceDocument* script = nullptr;
        if (auto failure = inspectorPanel->ScriptForObject(*target, script); !failure.empty()) return failure;
        if (auto failure = codeBoxPanel->CopyBlocksInto(*script, event, code); !failure.empty()) return failure;
        std::string name = *target;
        if (const auto* scene = m_host->GetDocumentWorkspace().ActiveScene())
            if (const auto* entity = scene->FindEntity(*target)) name = entity->name;
        return "Copied the blocks to " + name + ".";
    });
    // The selected object's scripts are listed above its blocks.
    inspectorPanel->SetObjectScriptsHandler([this, codeBoxPanel, inspectorPanel](std::vector<CSharpSourceDocument*> scripts)
    {
        m_selectedScripts = scripts;
        codeBoxPanel->SetSelectedObject(inspectorPanel->SelectedObjectId());
        codeBoxPanel->SetObjectScripts(std::move(scripts));
        SyncBehaviorLine();
    });
    codeBoxPanel->SetOnShownChanged([this](bool shown)
    {
        m_codeBoxShown = shown;
        SyncBehaviorLine();
    });
    // The link under a behavior's settings opens its C# at the setting's line.
    inspectorPanel->SetOpenScriptLineHandler([this, codeBoxPanel](CSharpSourceDocument& script, std::uint32_t line)
    {
        codeBoxPanel->OpenScript(script);
        codeBoxPanel->RevealLine(line);
        if (!m_window) return;
        m_window->SetPanelVisible(codeBoxPanel->GetPanelId(), true);
        m_window->FocusPanel(codeBoxPanel->GetPanelId());
    });
    // The Project panel opens a scene, a script in the Code Box, and Packages.
    sourcesPanel->SetOpenSceneHandler([this](const std::string& sceneId)
    {
        if (m_host->GetDocumentWorkspace().SetActiveScene(sceneId))
            m_host->GetSelectionManager().ClearSelection();
    });
    sourcesPanel->SetOpenScriptHandler([this, codeBoxPanel](CSharpSourceDocument& script)
    {
        codeBoxPanel->OpenScript(script);
        if (!m_window) return;
        m_window->SetPanelVisible(codeBoxPanel->GetPanelId(), true);
        m_window->FocusPanel(codeBoxPanel->GetPanelId());
    });
    sourcesPanel->SetOpenPackagesHandler([this]
    {
        if (!m_window) return;
        m_window->SetPanelVisible("saga.panel.packages", true);
        m_window->FocusPanel("saga.panel.packages");
    });
    inspectorPanel->SetFindReferencesHandler([this, codeBoxPanel](CSharpSourceDocument& script, const std::string& symbol)
    {
        codeBoxPanel->OpenScript(script);
        if (m_window)
        {
            m_window->SetPanelVisible(codeBoxPanel->GetPanelId(), true);
            m_window->FocusPanel(codeBoxPanel->GetPanelId());
        }
        (void)codeBoxPanel->FindReferences(symbol);
    });
    m_host->GetCommandRegistry().Register({"saga.command.script.analyze", "Analyze C#", "Script",
        [codeBoxPanel] { codeBoxPanel->Analyze(); }});
    m_host->GetCommandRegistry().Register({"saga.command.script.cancel", "Cancel Analysis", "Script",
        [codeBoxPanel] { codeBoxPanel->CancelAnalysis(); }});
    m_host->GetCommandRegistry().Register({"saga.command.script.definition", "Go to Definition", "Script",
        [codeBoxPanel] { codeBoxPanel->RequestDefinition(); }});
    m_host->GetCommandRegistry().Register({"saga.command.script.references", "Find References", "Script",
        [codeBoxPanel] { codeBoxPanel->RequestReferences(); }});
    m_host->GetCommandRegistry().Register({"saga.command.script.symbols", "Document Symbols", "Script",
        [codeBoxPanel] { codeBoxPanel->RequestSymbols(); }});
    m_host->GetCommandRegistry().Register({"saga.command.script.restart_language_service", "Restart Language Service", "Script",
        [this] { m_host->GetSagaScriptLanguageServiceSession().Restart(); }});
    RegisterPanel(std::move(codeBox), UIDockArea::Bottom);

    auto problems = std::make_unique<ProblemsPanel>();
    problems->SetDiagnosticsService(&m_host->GetEditorDiagnosticsService());
    problems->SetLocationActivated([this](const EditorDiagnosticLocation& location)
    { (void)ShowSourceLocation(location); });
    problems->SetRetry([this] { (void)m_host->GetCommandDispatcher().Dispatch("saga.command.world.play"); });
    RegisterPanel(std::move(problems), UIDockArea::Bottom);
    auto packages = std::make_unique<PackagesPanel>();
    packages->SetCatalog(&m_host->GetPackageStateCatalog());
    packages->SetReadiness(&m_host->GetProjectReadinessSession());
    packages->SetWorkflow(&m_host->GetPackageModuleWorkflow());
    packages->SetController(&m_host->GetPackageWorkflowController());
    packages->SetCommandDispatcher(&m_host->GetCommandDispatcher());
    packages->SetOpenSourceHandler([this](const std::string& path, int line)
    { (void)ShowSourceLocation({path, line, 0}); });
    RegisterPanel(std::move(packages), UIDockArea::Bottom);
    auto performance = std::make_unique<PerformanceTransitionPanel>();
    performance->SetWorkspace(&m_host->GetDocumentWorkspace());
    performance->SetRuntimeExecutable(m_runtimeExecutable);
    RegisterPanel(std::move(performance), UIDockArea::Bottom);
    auto console = std::make_unique<ConsolePanel>();
    auto* consolePanel = console.get();
    RegisterPanel(std::move(console), UIDockArea::Bottom);
    // The viewport outlives the panel: both are owned here and the viewport
    // was registered first.
    auto gpuTimings = GpuTimingsPanel::Create();
    gpuTimings->SetSource([viewportPanel] { return viewportPanel->GpuTimings(); });
    RegisterPanel(std::move(gpuTimings), UIDockArea::Bottom);
    auto localSession = LocalSessionPanel::Create();
    localSession->SetSource([this] { return CurrentPlaySession(); });
    localSession->SetSelectionManager(&m_host->GetSelectionManager());
    localSession->SetDocumentWorkspace(&m_host->GetDocumentWorkspace());
    RegisterPanel(std::move(localSession), UIDockArea::Bottom);
    RegisterPanel(ReplayTimelinePanel::Create(), UIDockArea::Bottom);
    // The console keeps a running record of what the status bar only shows
    // for a moment: every editor notification, oldest first.
    for (const EditorNotification& past : m_host->GetEditorNotificationCenter().Recent())
        if (!past.message.empty())
            consolePanel->Log(past.severity == EditorNotificationSeverity::Error
                ? LogSeverity::Error
                : past.severity == EditorNotificationSeverity::Warning
                    ? LogSeverity::Warning : LogSeverity::Info, past.message);
}

void EditorShell::WireNotificationSink()
{
    m_notificationSubscription =
        m_host->GetEditorNotificationCenter().Subscribe(
            [this](const EditorNotification& notification)
            {
                if (m_window != nullptr && !notification.message.empty())
                {
                    m_window->SetStatusMessage(notification.message);
                }
                if (notification.message.empty())
                    return;
                if (auto* console = dynamic_cast<ConsolePanel*>(
                        FindPanel("saga.panel.console")))
                {
                    const LogSeverity severity =
                        notification.severity == EditorNotificationSeverity::Error
                            ? LogSeverity::Error
                            : notification.severity == EditorNotificationSeverity::Warning
                                ? LogSeverity::Warning : LogSeverity::Info;
                    console->Log(severity, notification.detail.empty()
                        ? notification.message
                        : notification.message + " " + notification.detail);
                }
            });
}

void EditorShell::OfferRecovery()
{
    if (!m_projectWorkflowController)
        return;
    if (m_projectWorkflowController->OfferRecovery() && m_window)
        m_window->SetStatusMessage("Recovered your unsaved changes. Save to keep them.");
    SyncWorkflowCommandState();
}

void EditorShell::SyncBehaviorLine()
{
    auto* viewport = m_host ? dynamic_cast<WorldViewportPanel*>(FindPanel("saga.panel.viewport")) : nullptr;
    if (!viewport || !m_codeBoxPanel) return;
    // An open Code Box shows the behaviors itself.
    if (m_codeBoxShown || m_selectedScripts.empty())
    {
        viewport->SetBehaviorLine({}, {}, {});
        return;
    }
    // Only scripts the open project still holds; a closed project's are gone.
    const auto held = [this](const CSharpSourceDocument* candidate)
    {
        for (const auto& open : m_host->GetDocumentWorkspace().Scripts())
            if (open.get() == candidate) return true;
        return false;
    };
    std::erase_if(m_selectedScripts, [&held](CSharpSourceDocument* candidate) { return !held(candidate); });
    if (m_selectedScripts.empty())
    {
        viewport->SetBehaviorLine({}, {}, {});
        return;
    }
    CSharpSourceDocument* script = m_selectedScripts.front();
    const std::filesystem::path path = script->Snapshot().canonicalSourcePath;
    std::string behavior = path.stem().string();
    if (m_selectedScripts.size() > 1)
        behavior += " and " + std::to_string(m_selectedScripts.size() - 1) +
            (m_selectedScripts.size() == 2 ? " more behavior" : " more behaviors");
    std::string name = SelectedObjectName();
    if (name.empty()) name = "This object";
    viewport->SetBehaviorLine(name + " runs " + behavior, "Open its blocks", [this, path]
    {
        if (!m_window || !m_codeBoxPanel || !m_host) return;
        CSharpSourceDocument* script = nullptr;
        for (const auto& open : m_host->GetDocumentWorkspace().Scripts())
            if (open->Snapshot().canonicalSourcePath == path) script = open.get();
        if (!script) return;
        m_codeBoxPanel->OpenScript(*script);
        m_codeBoxPanel->ChooseView("blocks");
        m_window->SetPanelVisible(m_codeBoxPanel->GetPanelId(), true);
        m_window->FocusPanel(m_codeBoxPanel->GetPanelId());
    });
}

std::string EditorShell::SelectedObjectName() const
{
    const auto* scene = m_host ? m_host->GetDocumentWorkspace().ActiveScene() : nullptr;
    if (!scene) return {};
    const auto& picked = m_host->GetSelectionManager().GetAll();
    if (picked.size() != 1) return {};
    for (const auto& entity : scene->Entities())
        if (SceneSelectionId(scene->SceneId(), entity.entityId) == picked.front())
            return entity.name.empty() ? entity.entityId : entity.name;
    return {};
}

void EditorShell::SyncStatusBar(RuntimePlayState runtimeState, const SceneDocument* scene)
{
    // What the editor is doing.
    switch (runtimeState)
    {
        case RuntimePlayState::Preparing:
        case RuntimePlayState::Starting:
            m_window->SetStatusState(UIStatusState::Working, "Starting the game");
            break;
        case RuntimePlayState::Running:
            m_window->SetStatusState(UIStatusState::Playing, "Playing");
            break;
        case RuntimePlayState::Stopping:
            m_window->SetStatusState(UIStatusState::Working, "Stopping");
            break;
        case RuntimePlayState::Failed:
            m_window->SetStatusState(UIStatusState::Problem, "Run failed");
            break;
        default:
            // A check asked for by hand shows it is working, so it never
            // looks as if nothing happened.
            if (m_gameCheck && !m_gameCheckQuiet)
                m_window->SetStatusState(UIStatusState::Working, "Checking the game");
            else m_window->SetStatusState(UIStatusState::Ready, "Ready");
            break;
    }

    // Where the creator is: the scene, then the selected object.
    std::string context;
    if (scene)
    {
        context = scene->SceneId();
        if (!context.empty())
            context[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(context[0])));
        const auto& selection = m_host->GetSelectionManager();
        const auto& picked = selection.GetAll();
        if (picked.size() > 1)
            context += " / " + std::to_string(picked.size()) + " objects";
        else if (picked.size() == 1)
        {
            const auto& entities = scene->Entities();
            const auto matches = [&](std::size_t index)
            {
                return SceneSelectionId(scene->SceneId(), entities[index].entityId) == picked.front();
            };
            // Keep no entity pointers. A rename reads the latest name and a reorder
            // or scene switch falls back to the normal search.
            if (m_statusEntityIndex >= entities.size() || !matches(m_statusEntityIndex))
            {
                m_statusEntityIndex = 0;
                while (m_statusEntityIndex < entities.size() && !matches(m_statusEntityIndex))
                    ++m_statusEntityIndex;
            }
            if (m_statusEntityIndex < entities.size())
            {
                const auto& entity = entities[m_statusEntityIndex];
                context += " / " + (entity.name.empty() ? entity.entityId : entity.name);
            }
        }
    }
    // The code being worked on: the file, the method and the line of the
    // chosen block or of the cursor.
    if (m_codeBoxPanel)
        if (auto place = m_codeBoxPanel->CodePlace(); !place.empty()) context = std::move(place);
    m_window->SetStatusContext(context);

    // The keys that help next.
    const bool playing = runtimeState == RuntimePlayState::Running ||
        runtimeState == RuntimePlayState::Starting || runtimeState == RuntimePlayState::Preparing;
    // With technical details on, it sums up the code checks instead.
    std::string summary;
    if (scene && !playing && m_technicalDetails)
        if (const auto* problems = dynamic_cast<const ProblemsPanel*>(FindPanel("saga.panel.problems")))
            summary = ProblemSummary(problems->Counts(),
                m_host->GetSagaScriptLanguageServiceSession().State() == LanguageServiceState::Ready);
    m_window->SetStatusHint(!scene ? std::string{} : !summary.empty() ? summary :
        playing ? "F5  Stop" : "F5  Play");

    // While the game runs, the keys that play it, read once per Play from
    // the project's controls.
    if (runtimeState == RuntimePlayState::Running && m_runtimeProcessController)
    {
        const auto session = m_runtimeProcessController->Snapshot().playSessionId;
        if (session != m_controlsSession)
        {
            m_controlsSession = session;
            PlayControlsHint hint;
            const auto& maps = m_host->GetDocumentWorkspace().InputMaps();
            if (!maps.empty()) hint = PlayControlsFromInputMap(maps.front()->Text());
            m_window->SetStatusControls(hint.keys, hint.words);
        }
    }
    else if (!m_controlsSession.empty())
    {
        m_controlsSession.clear();
        m_window->SetStatusControls({}, {});
    }
}

void EditorShell::SyncWorkflowCommandState()
{
    if (!m_host || !m_window)
        return;

    auto& workspace = m_host->GetDocumentWorkspace();
    const bool projectOpen = workspace.IsOpen();
    const bool dirty = projectOpen && workspace.HasDirtyDocuments();
    m_host->GetProjectReadinessSession().SetDirty(dirty);
    if (dirty != m_lastDirty)
    {
        m_lastDirty = dirty;
        if (m_dirtyChanged)
            m_dirtyChanged(dirty);
    }
    const RuntimePlayState runtimeState = m_runtimeProcessController
        ? m_runtimeProcessController->CurrentPlayState()
        : RuntimePlayState::Idle;
    if (runtimeState == RuntimePlayState::Failed) ReportPlayFailure();
    ReportPlayWarnings();
    // A new Play hides the last one's problem strip.
    if (runtimeState == RuntimePlayState::Preparing || runtimeState == RuntimePlayState::Starting ||
        runtimeState == RuntimePlayState::Running)
        if (auto* viewport = dynamic_cast<WorldViewportPanel*>(FindPanel("saga.panel.viewport")))
            if (viewport->PlayProblemShown()) viewport->HidePlayProblem();
    // Restart: once the game has stopped, Play starts it again.
    if (m_restartAfterStop && runtimeState != RuntimePlayState::Preparing &&
        runtimeState != RuntimePlayState::Starting && runtimeState != RuntimePlayState::Running &&
        runtimeState != RuntimePlayState::Stopping)
    {
        m_restartAfterStop = false;
        if (m_host) (void)m_host->GetCommandDispatcher().Dispatch("saga.command.world.play");
        return;
    }
    const bool exporting = m_gameExport.valid();
    if (exporting) FinishGameExport();
    if (m_gameCheck) PollGameCheck();
    if (!m_afterPackagesCommand.empty()) RunAfterPackages();
    const bool playTransition =
        runtimeState == RuntimePlayState::Preparing ||
        runtimeState == RuntimePlayState::Starting ||
        runtimeState == RuntimePlayState::Stopping;
    const bool playActive =
        runtimeState == RuntimePlayState::Preparing ||
        runtimeState == RuntimePlayState::Starting ||
        runtimeState == RuntimePlayState::Running ||
        runtimeState == RuntimePlayState::Stopping;
    if (m_quietCheckDue && std::chrono::steady_clock::now() >= *m_quietCheckDue)
    {
        // An edit since the save waits for the next save; Play or an
        // export in the way only delays the check.
        if (!projectOpen || dirty) m_quietCheckDue.reset();
        else if (!playActive && !m_gameCheck && !m_gameExport.valid() && m_afterPackagesCommand.empty() &&
                 !m_host->GetPackageWorkflowController().RefreshWaitsForSave() &&
                 !m_host->GetPackageWorkflowController().Snapshot().active &&
                 m_host->GetProjectReadinessSession().CanPlayOrBuild())
        {
            m_quietCheckDue.reset();
            StartGameCheck(true);
        }
    }

    const auto setEnabled = [this](const std::string& id, bool enabled)
    {
        m_host->GetCommandRegistry().SetEnabled(id, enabled);
        m_window->SetCommandEnabled(id, enabled);
    };
    setEnabled("saga.command.file.save", dirty);
    setEnabled("saga.command.file.export_game", projectOpen && !m_gameExport.valid());
    setEnabled("saga.command.edit.undo", m_host->GetUndoRedoStack().CanUndo());
    setEnabled("saga.command.edit.redo", m_host->GetUndoRedoStack().CanRedo());
    // Play is also the Stop button while the game runs.
    // Packages that aren't ready don't grey Play out: pressing it gets them
    // ready and starts the game, or says why it can't.
    // The one rule for a grey Play lives in PlayAvailabilityFor; the button
    // shows its reason.
    const auto availability = PlayAvailabilityFor(projectOpen, runtimeState);
    setEnabled("saga.command.world.play", availability.enabled);
    setEnabled("saga.command.world.check", availability.enabled);
    m_window->SetPlayUnavailableReason(availability.reason);
    m_window->SetPlayActive(playActive);
    if (const auto* viewport = dynamic_cast<const WorldViewportPanel*>(
            FindPanel("saga.panel.viewport")))
        m_window->SetCommandChecked("saga.command.viewport.preview_sun",
                                    viewport->PreviewSunEnabled());
    const auto* activeScene = projectOpen ? workspace.ActiveScene() : nullptr;
    SyncStatusBar(runtimeState, activeScene);
    setEnabled("saga.command.file.new_scene_2d", projectOpen && !playActive);
    setEnabled("saga.command.file.new_scene_3d", projectOpen && !playActive);
    // The choice applies to the next Play, so it waits while a game runs.
    setEnabled("saga.command.world.play_single", !playActive);
    setEnabled("saga.command.world.play_server", !playActive);
    for (const PlayerRangeChoice& choice : kPlayerRanges)
        setEnabled(choice.commandId, !playActive);
    SyncPlayChoice();
    setEnabled("saga.command.world.stop",
        runtimeState == RuntimePlayState::Preparing ||
        runtimeState == RuntimePlayState::Starting ||
        runtimeState == RuntimePlayState::Running);
    setEnabled("saga.command.world.restart", !m_restartAfterStop &&
        (runtimeState == RuntimePlayState::Starting || runtimeState == RuntimePlayState::Running));
    setEnabled("saga.command.workspace.reset_layout", !playTransition);
    const auto package = m_host->GetPackageWorkflowController().Snapshot();
    const bool packageReady = projectOpen && !package.active &&
        package.state == PackageWorkflowControllerState::Ready;
    setEnabled("saga.command.package.enable_module", packageReady);
    setEnabled("saga.command.package.disable_module", packageReady);
    setEnabled("saga.command.package.retry_refresh", package.canRetry);
    setEnabled("saga.command.package.recover_transaction",
        package.state == PackageWorkflowControllerState::RecoveryRequired);
    setEnabled("saga.command.package.undo", package.canUndo);
    setEnabled("saga.command.package.redo", package.canRedo);
    if (auto* packagePanel = dynamic_cast<PackagesPanel*>(
            FindPanel("saga.panel.packages")))
        packagePanel->Refresh();
}

LocalPlaySession EditorShell::CurrentPlaySession() const
{
    LocalPlaySession session;
    if (!m_runtimeProcessController) return session;
    const auto snapshot = m_runtimeProcessController->Snapshot();
    session.playing = snapshot.state == RuntimePlayState::Running;
    session.starting = snapshot.state == RuntimePlayState::Preparing ||
                       snapshot.state == RuntimePlayState::Starting;
    session.playSessionId = snapshot.playSessionId;
    session.reports = snapshot.networkCostPaths;
    session.recordings = snapshot.networkRecordingPaths;
    // A server Play listens on a port; its player windows join it.
    if (snapshot.networkPort != 0 || (session.starting && m_playWithPlayers))
        session.players = kLocalTestPlayers;
    session.playersJoined = snapshot.playersJoined;
    return session;
}

void EditorShell::SyncPlayChoice()
{
    if (!m_window) return;
    m_window->SetCommandChecked("saga.command.world.play_single", !m_playWithPlayers);
    m_window->SetCommandChecked("saga.command.world.play_server", m_playWithPlayers);
    for (const PlayerRangeChoice& choice : kPlayerRanges)
        m_window->SetCommandChecked(choice.commandId, m_playerRange == choice.metres);
}

void EditorShell::ReportPlayFailure()
{
    if (!m_runtimeProcessController || !m_window) return;
    const auto snapshot = m_runtimeProcessController->Snapshot();
    if (snapshot.state != RuntimePlayState::Failed ||
        snapshot.playSessionId == m_reportedPlayFailure) return;
    m_reportedPlayFailure = snapshot.playSessionId;
    m_restartAfterStop = false;
    auto diagnostics = snapshot.diagnostics;
    if (diagnostics.empty())
        diagnostics.push_back({snapshot.diagnosticCode, snapshot.message, {}, 0, 0});
    // The strip over the scene says it where the creator is looking, with
    // Try again and the run's log, so the Blocks page gives the scene back.
    const auto log = snapshot.resultPath.empty() ? std::filesystem::path{}
                                                 : snapshot.resultPath.parent_path() / "SagaRuntime.log";
    auto* problems = dynamic_cast<ProblemsPanel*>(FindPanel("saga.panel.problems"));
    if (problems) problems->SetRunLog(log);
    // Said over the scene; with technical details on, Problems' Run tab
    // under the scene holds the log as well.
    auto* viewport = dynamic_cast<WorldViewportPanel*>(FindPanel("saga.panel.viewport"));
    if (viewport)
    {
        std::string message = diagnostics.front().message;
        // The log has its own button; the sentence that names its folder goes.
        if (const auto logPos = message.find(" Its log is SagaRuntime.log"); logPos != std::string::npos)
            message.erase(logPos);
        if (diagnostics.size() > 1)
            message += " (" + std::to_string(diagnostics.size() - 1) +
                (diagnostics.size() == 2 ? " more problem" : " more problems") + " in Problems)";
        viewport->ShowPlayProblem(message, log);
    }
    ShowProblems(kPlayDiagnosticSource, std::move(diagnostics), "Play stopped");
    if (m_technicalDetails && problems) problems->ShowRun();
}

void EditorShell::ReportPlayWarnings()
{
    if (!m_runtimeProcessController || !m_window || !m_host) return;
    const auto snapshot = m_runtimeProcessController->Snapshot();
    if (snapshot.playSessionId != m_warningsSession)
    {
        m_warningsSession = snapshot.playSessionId;
        m_warningsShown = 0;
    }
    if (snapshot.warnings.size() <= m_warningsShown) return;
    const bool first = m_warningsShown == 0;
    m_warningsShown = snapshot.warnings.size();
    auto report = DescribePlayWarnings(snapshot.warnings);
    m_host->GetEditorDiagnosticsService().ReplaceSource(kPlayWarningSource, std::move(report.problems));
    // Said where the creator looks, without taking the keys from the game:
    // Problems opens once, and the game window keeps its focus.
    m_window->SetStatusMessage(report.statusMessage);
    if (first) m_window->SetPanelVisible("saga.panel.problems", true);
}

void EditorShell::ShowProblems(const char* source, std::vector<DocumentDiagnostic> diagnostics,
                               std::string_view headline)
{
    auto report = DescribeProblems(std::move(diagnostics), source, headline);
    m_window->SetStatusMessage(report.statusMessage);
    const auto first = report.problems.empty() ? EditorDiagnosticLocation{} : report.problems.front().location;
    m_host->GetEditorDiagnosticsService().ReplaceSource(source, std::move(report.problems));
    m_window->SetPanelVisible("saga.panel.problems", true);
    // A compile error takes you to its line (or block); the full list stays in Problems.
    if (first.line <= 0 || !ShowSourceLocation(first)) m_window->FocusPanel("saga.panel.problems");
}

void EditorShell::NewScene(SceneDimension dimension)
{
    if (!m_host || !m_window) return;
    auto& workspace = m_host->GetDocumentWorkspace();
    if (!workspace.IsOpen())
    {
        m_window->SetStatusMessage("Open a project first.");
        return;
    }
    const bool flat = dimension == SceneDimension::TwoD;
    const auto name = m_window->AskText(flat ? "New 2D Scene" : "New 3D Scene",
        "Name the scene:", "Level " + std::to_string(workspace.Scenes().size() + 1));
    if (!name) return;
    const auto created = workspace.CreateScene(*name, dimension);
    if (!created.scene)
    {
        m_window->SetStatusMessage(created.problem);
        return;
    }
    // The project file now lists one more scene, so its package lock is
    // written again; the dependencies stay as they were.
    if (auto* panel = dynamic_cast<PackagesPanel*>(FindPanel("saga.panel.packages")))
        panel->OpenOrRefresh();
    m_window->SetStatusMessage("Added " + *name + ". Play starts the scene you have open.");
}

void EditorShell::StartGameCheck(const bool quiet)
{
    if (!m_host || !m_window) return;
    if (m_gameCheck)
    {
        // Check Game while a quiet check runs: that check is the one asked for.
        if (!quiet && m_gameCheckQuiet)
        {
            m_gameCheckQuiet = false;
            m_window->ShowToast("Saga Check is building your game and playing it for a moment. "
                                "This can take a little while.");
        }
        else if (!quiet) m_window->ShowToast("Saga Check is already checking your game.");
        return;
    }
    if (!quiet) m_quietCheckDue.reset();
    auto& workspace = m_host->GetDocumentWorkspace();
    if (quiet && (!workspace.IsOpen() || !workspace.DirtyDocumentIds().empty() || m_runtimeExecutable.empty() ||
                  !std::filesystem::exists(m_runtimeExecutable)))
        return;
    if (!workspace.IsOpen())
    {
        m_window->ShowToast("Open a project before checking a game.");
        return;
    }
    if (m_runtimeProcessController && m_runtimeProcessController->CurrentPlayState() != RuntimePlayState::Idle &&
        m_runtimeProcessController->CurrentPlayState() != RuntimePlayState::Completed &&
        m_runtimeProcessController->CurrentPlayState() != RuntimePlayState::Failed)
    {
        m_window->ShowToast("Stop the game first, then check it.");
        return;
    }
    // The check plays what is on screen, like Play: unsaved edits are saved first.
    if (!workspace.DirtyDocumentIds().empty() && !workspace.SaveAll())
    {
        m_window->ShowToast("Could not save before checking. Open Problems to see why.");
        return;
    }
    if (!quiet && !PackagesReadyFor("saga.command.world.check", "Saga Check")) return;
    // A quiet check keeps the last list until it has a new one.
    if (!quiet) m_host->GetEditorDiagnosticsService().ClearSource(kCheckDiagnosticSource);
    RuntimeProcessLaunchRequest request;
    request.playSessionId = "editor-check-" +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    request.runtimeExecutable = m_runtimeExecutable;
    request.headless = true;
    request.startupTimeout = std::chrono::seconds(180);
    request.runtimeTimeout = std::chrono::seconds(60);
    m_gameCheck = std::make_unique<RuntimeProcessController>();
    m_gameCheckRunningSince.reset();
    m_gameCheckQuiet = quiet;
    m_playAfterCheck = false;
    if (!m_gameCheck->Start(workspace, request))
    {
        m_gameCheck.reset();
        if (!quiet) m_window->ShowToast("Saga Check could not start the game.");
        return;
    }
    if (!quiet)
    {
        m_window->SetStatusMessage("Checking your game: building it and playing it without a window...");
        m_window->ShowToast("Saga Check is building your game and playing it for a moment. "
                            "This can take a little while.");
    }
    SyncWorkflowCommandState();
}

void EditorShell::RefreshPackagesAfterSave()
{
    if (!m_host || !m_host->GetPackageWorkflowController().RefreshWaitsForSave()) return;
    if (!m_host->GetDocumentWorkspace().DirtyDocumentIds().empty()) return;
    if (auto* panel = dynamic_cast<PackagesPanel*>(FindPanel("saga.panel.packages")))
        if (!panel->Busy()) panel->OpenOrRefresh();
}

bool EditorShell::PackagesReadyFor(const std::string& commandId, const std::string& action)
{
    if (!m_host || !m_window) return false;
    auto& controller = m_host->GetPackageWorkflowController();
    auto* panel = dynamic_cast<PackagesPanel*>(FindPanel("saga.panel.packages"));
    // A press by the creator starts over; one made for them after a refresh counts on.
    if (!m_runningAfterPackages) m_afterPackagesTries = 0;
    const bool busy = (panel && panel->Busy()) || controller.Snapshot().active;
    if (!busy && !controller.RefreshWaitsForSave() && m_host->GetProjectReadinessSession().CanPlayOrBuild())
    {
        m_afterPackagesCommand.clear();
        m_afterPackagesTries = 0;
        return true;
    }
    // Tried twice and still not ready: say what is wrong instead of waiting.
    if (!panel || (!busy && m_afterPackagesTries >= 2))
    {
        const auto reason = controller.Snapshot().message;
        m_afterPackagesCommand.clear();
        m_afterPackagesTries = 0;
        m_window->ShowToast(action + " can't start: the project's packages aren't ready. " +
            (reason.empty() ? std::string("Open View > Packages to see what is missing.") : reason));
        m_window->SetPanelVisible("saga.panel.problems", true);
        return false;
    }
    if (!busy)
    {
        panel->OpenOrRefresh();
        ++m_afterPackagesTries;
    }
    if (!m_runningAfterPackages && m_afterPackagesCommand != commandId)
        m_window->ShowToast("Getting the project's packages ready. " + action + " starts by itself when they are.");
    m_window->SetStatusMessage("Getting the project's packages ready for " + action + "...");
    m_afterPackagesCommand = commandId;
    return false;
}

void EditorShell::RunAfterPackages()
{
    if (!m_host || m_afterPackagesCommand.empty()) return;
    auto* panel = dynamic_cast<PackagesPanel*>(FindPanel("saga.panel.packages"));
    if ((panel && panel->Busy()) || m_host->GetPackageWorkflowController().Snapshot().active) return;
    // The packages finished: press the button again for the creator. If the
    // press stops early for another reason, it isn't pressed again.
    const auto command = m_afterPackagesCommand;
    m_afterPackagesCommand.clear();
    m_runningAfterPackages = true;
    (void)m_host->GetCommandDispatcher().Dispatch(command);
    m_runningAfterPackages = false;
}

void EditorShell::PollGameCheck()
{
    if (!m_gameCheck || !m_window || !m_host) return;
    const auto state = m_gameCheck->CurrentPlayState();
    if (state == RuntimePlayState::Running)
    {
        // Played long enough to start every behavior and run its first frames.
        const auto now = std::chrono::steady_clock::now();
        if (!m_gameCheckRunningSince) m_gameCheckRunningSince = now;
        else if (now - *m_gameCheckRunningSince >= std::chrono::milliseconds(1500)) m_gameCheck->Stop();
        return;
    }
    if (state != RuntimePlayState::Completed && state != RuntimePlayState::Failed) return;
    m_gameCheck->Shutdown();
    auto report = DescribePlayCheck(m_gameCheck->Snapshot());
    m_gameCheck.reset();
    m_gameCheckRunningSince.reset();
    const bool quiet = m_gameCheckQuiet;
    m_gameCheckQuiet = false;
    if (m_playAfterCheck)
    {
        // Cut short for Play: what it saw so far says nothing, and Play
        // shows its own problems.
        m_playAfterCheck = false;
        (void)m_host->GetCommandDispatcher().Dispatch("saga.command.world.play");
        return;
    }
    for (auto& problem : report.problems) problem.source = kCheckDiagnosticSource;
    const auto clean = report.Clean();
    const auto count = report.problems.size();
    const bool foundBefore = m_checkFoundSomething;
    m_checkFoundSomething = !clean;
    m_host->GetEditorDiagnosticsService().ReplaceSource(kCheckDiagnosticSource, std::move(report.problems));
    if (clean)
    {
        if (!quiet)
        {
            m_window->SetStatusMessage("Saga Check: your game plays with nothing left out.");
            m_window->ShowToast("Saga Check: your game plays with nothing left out.");
        }
        else if (foundBefore) m_window->SetStatusMessage("Saga Check: what it found before is fixed.");
        return;
    }
    const auto found = "Saga Check found " + std::to_string(count) +
        (count == 1 ? " thing" : " things") + " to look at. See Problems.";
    m_window->SetStatusMessage(found);
    if (!quiet) m_window->ShowToast(found);
    // After a save the list fills in without taking the keyboard away.
    m_window->SetPanelVisible("saga.panel.problems", true);
    if (!quiet) m_window->FocusPanel("saga.panel.problems");
}

void EditorShell::StartGameExport()
{
    if (!m_host || !m_window || m_gameExport.valid()) return;
    const auto* project = m_host->GetDocumentWorkspace().Project();
    if (!project || project->rootPath.empty())
    {
        m_window->SetStatusMessage("Open a project before exporting a game.");
        return;
    }
    GameExportSettings settings;
    const auto root = project->rootPath;
    const auto problem = ReadGameExportSettings(SagaEngine::Core::PathFromUtf8(root),
                                                 project->name, settings);
    if (!problem.empty())
    {
        // Let the same checks page explain a malformed profile. A sentinel
        // revision prevents saving these display defaults over a repaired file.
        settings.options.gameName = SagaEngine::Core::PathToUtf8(GameExportDirectory({}, project->name));
        settings.exportsRoot = DefaultGameExportsRoot();
        if (settings.exportsRoot.empty()) settings.exportsRoot = SagaEngine::Core::PathFromUtf8(root) / "Build/Export";
        settings.profileRevision = "unreadable";
    }
    const auto key = "Editor/Export/Folder/" + HashDocumentBytes(root);
    settings.exportsRoot = SagaEngine::Core::PathFromUtf8(m_host->GetSettingsStore().GetString(
        key, SagaEngine::Core::PathToUtf8(settings.exportsRoot)));
    const GameExportContext context{SagaEngine::Core::PathFromUtf8(root), project->manifestPath,
                                    m_runtimeExecutable, DiscoverScriptAnalysisToolchain()};
    m_window->ShowGameExport(settings, [this, root, key](GameExportSettings& options) -> std::string
    {
        const auto* current = m_host->GetDocumentWorkspace().Project();
        if (!current || current->rootPath != root) return "The open project changed. Reopen Export Game.";
        try
        {
            auto error = BeginGameExport(options);
            if (error.empty())
            {
                auto& store = m_host->GetSettingsStore();
                store.SetString(key, SagaEngine::Core::PathToUtf8(options.exportsRoot));
                store.Flush();
            }
            return error;
        }
        catch (const std::exception& error) { return error.what(); }
    }, [this] { if (m_exportActivity) m_exportActivity->cancelled = true; },
    [context](const GameExportSettings& draft) { return InspectGameExport(context, draft); });
}

std::string EditorShell::BeginGameExport(GameExportSettings& settings)
{
    if (m_gameExport.valid()) return "Another export is in progress.";
    auto& workspace = m_host->GetDocumentWorkspace();
    const auto root = SagaEngine::Core::PathFromUtf8(workspace.Project()->rootPath);
    if (auto problem = CheckGameExportSettings(settings); !problem.empty()) return problem;
    if (!workspace.DirtyDocumentIds().empty() && !workspace.SaveAll())
        return "Could not save before exporting. Open Problems to see why.";
    if (auto problem = SaveGameExportSettings(root, settings); !problem.empty()) return problem;
    m_host->GetEditorDiagnosticsService().ClearSource(kExportDiagnosticSource);
    auto plan = PlanGameExport(workspace, m_runtimeExecutable,
                               DiscoverScriptAnalysisToolchain(), settings.exportsRoot);
    if (!plan.request)
    {
        const auto reason = plan.diagnostics.empty() ? std::string("Could not prepare the export.")
                                                     : plan.diagnostics.front().message;
        ShowProblems(kExportDiagnosticSource, std::move(plan.diagnostics), "Export stopped");
        return reason;
    }
    if (plan.request->profileHash != settings.profileRevision)
        return "Build profiles changed. Reopen Export Game to load the latest settings.";
    auto activity = std::make_shared<ExportActivity>();
    activity->launcher = SagaEngine::Core::PathToUtf8(GameLauncherFile(plan.request->launcherName));
    plan.request->cancellationRequested = [activity] { return activity->cancelled.load(); };
    plan.request->publicationAllowed = [activity] { return !activity->cancelled.load(); };
    plan.request->progress = [activity](const StandaloneBuildProgress& progress)
    {
        std::lock_guard lock(activity->mutex);
        activity->progress = progress;
    };
    m_gameExport = std::async(std::launch::async,
        [request = std::move(*plan.request), zipEnabled = plan.createZip, activity]
    {
        auto build = StandaloneBuildCoordinator{}.Build(request);
        GameZipResult zip;
        if (build.Succeeded() && zipEnabled)
        {
            request.progress({StandaloneBuildState::Publishing, 0, 0, "Creating ZIP archive..."});
            try
            {
                std::string instructions;
#ifndef _WIN32
                instructions = "Extract the whole folder. Run ./" + activity->launcher;
                if (request.distribution == GameDistribution::DedicatedServer)
                    instructions += " to host the game. Run ./Data/Server/stop-server.sh to stop it.\n";
                else if (request.distribution == GameDistribution::Client)
                    instructions += " with a join code or address and an optional player name.\n";
                else
                {
                    instructions += " to play.\n";
                    if (request.distribution == GameDistribution::GameAndServer)
                        instructions += "Run ./Data/Server/start-server.sh to host or ./Data/join to connect.\n";
                }
#endif
                zip = ZipExportedGame(build.outputDirectory, instructions, request.cancellationRequested);
            }
            catch (const std::exception& error) { zip.problem = error.what(); }
        }
        return std::pair{std::move(build), std::move(zip)};
    });
    m_exportActivity = std::move(activity);
    m_window->SetStatusMessage("Exporting your game...");
    return {};
}

void EditorShell::FinishGameExport()
{
    using namespace std::chrono_literals;
    if (!m_gameExport.valid()) return;
    if (m_gameExport.wait_for(0s) != std::future_status::ready)
    {
        StandaloneBuildProgress progress;
        {
            std::lock_guard lock(m_exportActivity->mutex);
            progress = m_exportActivity->progress;
        }
        if (!progress.message.empty()) m_window->UpdateGameExport(progress);
        return;
    }
    const auto activity = std::move(m_exportActivity);
    std::pair<StandaloneBuildResult, GameZipResult> completed;
    try { completed = m_gameExport.get(); }
    catch (const std::exception& error)
    {
        m_window->EndGameExport(error.what());
        m_window->SetStatusMessage("Export stopped.");
        return;
    }
    const auto& [result, zip] = completed;
    if (result.state == StandaloneBuildState::Cancelled)
    {
        m_window->EndGameExport("Export cancelled.");
        m_window->SetStatusMessage("Export cancelled.");
        return;
    }
    if (!result.Succeeded())
    {
        m_window->EndGameExport(result.diagnostics.empty() ? "Export stopped. Check Problems."
                                                          : result.diagnostics.front().message);
        ShowProblems(kExportDiagnosticSource, result.diagnostics, "Export stopped");
        return;
    }
    m_window->EndGameExport(zip.Succeeded() ? "" : zip.problem + " The game folder is complete.");
    if (!zip.Succeeded())
    {
        m_window->SetStatusMessage(zip.problem + " The game folder is complete at " +
            SagaEngine::Core::PathToUtf8(result.outputDirectory));
        return;
    }
    const bool opened = m_window->RevealFolder(result.outputDirectory.parent_path());
    const auto sizeLabel = [](std::uint64_t bytes)
    {
        if (bytes < 1024) return std::to_string(bytes) + " B";
        if (bytes < 1024 * 1024) return std::to_string(bytes / 1024) + " KiB";
        const auto tenths = bytes * 10 / (1024 * 1024);
        return std::to_string(tenths / 10) + "." + std::to_string(tenths % 10) + " MiB";
    };
    std::string launch = ". " + sizeLabel(result.totalBytes) + " across " +
        std::to_string(result.totalFiles) + " files. " +
        (result.snapshot.packContent ? "Content.pak " + sizeLabel(result.packBytes)
                                     : "Loose content " + sizeLabel(result.contentBytes)) +
        ". Open " + activity->launcher;
    switch (result.snapshot.distribution)
    {
    case GameDistribution::GameOnly: launch += " to play."; break;
    case GameDistribution::Client: launch += " to join a server."; break;
    case GameDistribution::DedicatedServer: launch += " to run the headless server."; break;
    case GameDistribution::GameAndServer:
        launch += " to play or " + StandaloneServerLauncherPath().make_preferred().string() + " to host.";
        break;
    }
    if (result.snapshot.exportMode == GameExportMode::Development)
    {
        auto diagnostics = StandaloneDataDirectory({}) / "Project/Diagnostics";
        m_window->SetStatusMessage("Development build ready in " +
            SagaEngine::Core::PathToUtf8(opened ? result.outputDirectory.filename() : result.outputDirectory) +
            launch + " Run reports are in " +
            SagaEngine::Core::PathToUtf8(diagnostics.make_preferred()) +
            ". This build contains debug symbols.");
        return;
    }
    m_window->SetStatusMessage("Export complete" +
        (opened ? std::string{} : " to " + SagaEngine::Core::PathToUtf8(result.outputDirectory)) +
        (zip.zip.empty() ? std::string{} : ". Share " + SagaEngine::Core::PathToUtf8(zip.zip.filename())) +
        launch +
        (result.nativeGameCode ? std::string{} :
            " Its code is not compiled to machine code, so it is easier to read: " +
            result.nativeGameCodeNotice));
    // Microsoft's C++ Build Tools cannot ship with Saga, so offer to install
    // them; the next export then protects the code.
    if (result.nativeGameCodeNeedsCppTools &&
        m_window->AskYesNo("Protect your game's code",
            "Your game was exported, but its code was not compiled to machine code, "
            "so others can read it more easily.\n\n"
            "Saga needs Microsoft's free C++ Build Tools for that (about 3 GB, "
            "installed once from Microsoft). Install them now? Export your game "
            "again when the installer finishes."))
    {
        std::string error;
        m_window->SetStatusMessage(StartCppBuildToolsInstall(error)
            ? "Microsoft's C++ Build Tools installer has started. Export your game again "
              "when it finishes."
            : error);
    }
}

bool EditorShell::ShowSourceLocation(const EditorDiagnosticLocation& location)
{
    if (!m_codeBoxPanel || !m_host || location.resource.empty()) return false;
    auto resource = location.resource;
    std::replace(resource.begin(), resource.end(), '\\', '/');
    for (const auto& script : m_host->GetDocumentWorkspace().Scripts())
    {
        const auto path = script->Snapshot().canonicalSourcePath.generic_string();
        if (path != resource && !path.ends_with("/" + resource)) continue;
        m_codeBoxPanel->OpenScript(*script);
        if (m_window)
        {
            m_window->SetPanelVisible(m_codeBoxPanel->GetPanelId(), true);
            m_window->FocusPanel(m_codeBoxPanel->GetPanelId());
        }
        if (location.line > 0) m_codeBoxPanel->RevealLine(static_cast<std::uint32_t>(location.line));
        return true;
    }
    return false;
}

void EditorShell::RegisterLayoutCommands()
{
    m_host->GetCommandRegistry().Register({
        "saga.command.workspace.apply", "Apply Current Workspace", "Workspace",
        [this] { ApplyUserWorkspace(true); }});
    m_host->GetCommandRegistry().Register({
        "saga.command.workspace.capture", "Capture Current Workspace", "Workspace",
        [this]
        { (void)m_host->GetUserWorkspaceService().CaptureUserOverlay(
            m_window->SaveState()); }});
    m_host->GetCommandRegistry().Register({
        "saga.command.workspace.save", "Save Current Workspace", "Workspace",
        [this]
        {
            (void)m_host->GetUserWorkspaceService().CaptureUserOverlay(
                m_window->SaveState());
            (void)m_host->GetUserWorkspaceService().SaveCurrent();
        }});
    m_host->GetCommandRegistry().Register({
        "saga.command.workspace.reset_current", "Reset Current Workspace", "Workspace",
        [this]
        {
            (void)m_host->GetUserWorkspaceService().ResetCurrentWorkspace();
            ApplyUserWorkspace(false);
        }});
    m_host->GetCommandRegistry().Register({
        "saga.command.workspace.reset_layout", "Reset Saga Studio Layout", "Workspace",
        [this]
        {
            (void)m_host->GetUserWorkspaceService().ResetLayoutDefaults();
            ApplyUserWorkspace(false);
        }});
}

void EditorShell::SaveLayout()
{
    if (!m_host || !m_window)
        return;
    (void)m_host->GetUserWorkspaceService().CaptureUserOverlay(
        m_window->SaveState());
    (void)m_host->GetUserWorkspaceService().SaveCurrent();
}

void EditorShell::ApplyStudioLayout(bool restoreLayout)
{
    if (auto* kit = dynamic_cast<KitPanel*>(FindPanel("saga.panel.kit")))
    {
        // One click on a part places it by pointing in the scene.
        kit->SetPointPlacer(
                [this](const std::string& name, float footprint, KitPanel::PlaceAtPoint place,
                       std::function<void()> ended)
                {
                    auto* viewport = dynamic_cast<WorldViewportPanel*>(FindPanel("saga.panel.viewport"));
                    if (!viewport) { if (ended) ended(); return; }
                    if (m_window)
                        m_window->SetStatusMessage("Placing " + name +
                                                   ":  Click to place   R Rotate   Alt+click Give to object   Esc Cancel");
                    viewport->BeginPlacing(std::move(place), [this, ended = std::move(ended)]
                    {
                        if (m_window) m_window->SetStatusMessage({});
                        if (ended) ended();
                    }, footprint, [this](const std::string& entityId)
                    {
                        auto* placingKit = dynamic_cast<KitPanel*>(FindPanel("saga.panel.kit"));
                        return placingKit && placingKit->GiveToObject(entityId);
                    });
                },
                [this]
                {
                    if (auto* viewport = dynamic_cast<WorldViewportPanel*>(FindPanel("saga.panel.viewport")))
                        viewport->CancelPlacing();
                });
        // A double-clicked part goes where the scene view looks.
        kit->SetViewCentre([this]() -> std::optional<std::array<float, 3>>
        {
            auto* viewport = dynamic_cast<WorldViewportPanel*>(FindPanel("saga.panel.viewport"));
            return viewport ? viewport->CentrePoint() : std::nullopt;
        });
        // "/" opens the Kit's quick insert over the scene view.
        if (auto* viewport = dynamic_cast<WorldViewportPanel*>(FindPanel("saga.panel.viewport")))
            kit->SetQuickInsertHost(viewport->Widget());
        // In a 2D scene a click on a Tiles card paints with it in the scene.
        kit->SetTilePainter([this](const std::string& tileId, const std::string& name)
        {
            auto* viewport = dynamic_cast<WorldViewportPanel*>(FindPanel("saga.panel.viewport"));
            if (!viewport) return;
            viewport->PaintTiles(tileId, name);
        });
    }
    ApplyUserWorkspace(restoreLayout);
    ApplyPresentation();
    m_window->SetStatusMessage(kStudioHint);
}

void EditorShell::ApplyPresentation()
{
    if (!m_host || !m_window)
        return;
    const EffectivePresentation presentation =
        m_host->GetEditorPreferences().Effective(SagaStudioLayout());
    m_technicalDetails = presentation.technicalDetails;
    for (const auto& panel : m_panels)
        if (auto* inspector = dynamic_cast<InspectorPanel*>(panel.get()))
            inspector->SetDetail(presentation.technicalDetails ? InspectorDetail::Complete
                                                               : InspectorDetail::Standard);
    if (auto* hierarchy = dynamic_cast<HierarchyPanel*>(FindPanel("saga.panel.hierarchy")))
    {
        hierarchy->SetNetworkCostVisibility(ParseNetworkCostVisibility(presentation.networkCost)
            .value_or(NetworkCostVisibility::Expensive));
        // The scene's objects sit under World, Light & Camera and Players.
        hierarchy->SetKindGroups(true);
    }
    if (auto* codeBox = dynamic_cast<CodeBoxPanel*>(FindPanel("saga.panel.code_box")))
    {
        codeBox->SetPresentation(presentation.codeBoxView,
                                 presentation.blockDepth,
                                 presentation.technicalDetails);
        codeBox->SetBlockLook(presentation.blockLook);
        codeBox->SetBlockValuePanel(presentation.blockValuePanel);
    }
    if (auto* problems = dynamic_cast<ProblemsPanel*>(FindPanel("saga.panel.problems")))
        problems->SetTechnicalDetails(presentation.technicalDetails);
    if (auto* packages = dynamic_cast<PackagesPanel*>(FindPanel("saga.panel.packages")))
        packages->SetTechnicalDetails(presentation.technicalDetails);
    if (m_compositionOwnsToolbar)
        return;
    bool menusChanged = false;
    for (MenuDescriptor& menu : m_layout.menus)
    {
        if (menu.title != "View") continue;
        auto items = ViewMenuItems(presentation.technicalDetails);
        const bool same = items.size() == menu.items.size() &&
            std::equal(items.begin(), items.end(), menu.items.begin(),
                [](const MenuItemDescriptor& lhs, const MenuItemDescriptor& rhs)
                { return lhs.commandId == rhs.commandId && lhs.separator == rhs.separator; });
        if (!same) { menu.items = std::move(items); menusChanged = true; }
    }
    std::vector<MenuItemDescriptor> toolbar;
    for (const std::string& command : presentation.toolbarCommands)
        toolbar.push_back({EditorPreferencesService::ToolbarCommandLabel(command),
                           command, "", false});
    toolbar.push_back({"Customize Editor", "saga.command.editor.customize", "", false});
    const auto sameToolbar = [&toolbar](const std::vector<MenuItemDescriptor>& current)
    {
        if (current.size() != toolbar.size()) return false;
        for (std::size_t index = 0; index < current.size(); ++index)
            if (current[index].commandId != toolbar[index].commandId ||
                current[index].separator != toolbar[index].separator)
                return false;
        return true;
    };
    if (sameToolbar(m_layout.mainToolbarItems) && !menusChanged)
        return;
    m_layout.mainToolbarItems = std::move(toolbar);
    m_activeToolbarCommands = presentation.toolbarCommands;
    m_window->ApplyShellLayout(m_layout);
    SyncWorkflowCommandState();
}

void EditorShell::ApplyUserWorkspace(bool restoreLayout)
{
    const auto presentation = m_host->GetUserWorkspaceService().Effective();
    const StudioLayout& studio = SagaStudioLayout();
    std::unordered_set<std::string> visible;
    for (const auto& dock : presentation.docks)
        if (dock.visible) visible.insert(dock.panelId);
    // A placement saved for an older default layout starts once from Saga
    // Studio's current one; named personal layouts are left exactly as saved.
    if (presentation.identity.rfind("layout:", 0) == 0)
    {
        auto& settings = m_host->GetSettingsStore();
        if (settings.GetString(kStudioLayoutVersionKey, {}) != kStudioLayoutVersion)
        {
            restoreLayout = false;
            settings.SetString(kStudioLayoutVersionKey, kStudioLayoutVersion);
            settings.Flush();
        }
    }
    if (!restoreLayout || presentation.machinePlacementState.empty())
        m_window->ApplyStudioLayout(studio.docks);
    if (restoreLayout && !presentation.machinePlacementState.empty())
    {
        const auto decoded = DecodeHex(presentation.machinePlacementState);
        if (!decoded || !m_window->RestoreState(*decoded))
        {
            m_window->ApplyStudioLayout(studio.docks);
            m_window->SetStatusMessage(
                "Workspace placement was unsupported; logical docking was restored.");
        }
    }
    // Restore panel sizes and positions, then apply Saga Studio's visibility settings.
    for (const auto& panel : m_panels)
        m_window->SetPanelVisible(panel->GetPanelId(),
            visible.contains(panel->GetPanelId()));
}

bool EditorShell::BuildCompositionLayout()
{
    const ResolvedEditorCompositionSnapshot* snapshot =
        GetUsableCompositionSnapshot();
    if (snapshot == nullptr)
    {
        return false;
    }

    EditorCompositionShellAdapter adapter;
    EditorCompositionShellLayoutResult result =
        adapter.BuildShellLayout(*snapshot,
                                 m_host->GetCommandRegistry(),
                                 m_layout);
    if (result.usedComposition)
    {
        m_layout = std::move(result.layout);
        m_activeToolbarCommands.clear();
        for (const MenuItemDescriptor& item : m_layout.mainToolbarItems)
        {
            if (!item.commandId.empty())
            {
                m_activeToolbarCommands.push_back(item.commandId);
            }
        }
    }
    MergeCompositionShellDiagnostics(std::move(result.diagnostics));
    return result.usedComposition;
}

bool EditorShell::ApplyCompositionShortcuts()
{
    const ResolvedEditorCompositionSnapshot* snapshot =
        GetUsableCompositionSnapshot();
    if (snapshot == nullptr)
    {
        return false;
    }

    EditorCompositionShellAdapter adapter;
    MergeCompositionShellDiagnostics(
        adapter.ApplyShortcuts(*snapshot,
                               m_host->GetCommandRegistry(),
                               m_host->GetShortcutManager()));
    return true;
}

bool EditorShell::ApplyCompositionPanelVisibility()
{
    const ResolvedEditorCompositionSnapshot* snapshot =
        GetUsableCompositionSnapshot();
    if (snapshot == nullptr)
    {
        return false;
    }

    m_compositionShellDiagnostics.erase(
        std::remove_if(m_compositionShellDiagnostics.begin(),
                       m_compositionShellDiagnostics.end(),
                       [](const EditorDiagnostic& diagnostic)
                       {
                           return diagnostic.code ==
                                  "CompositionShell.MissingPanelImplementation";
                       }),
        m_compositionShellDiagnostics.end());

    EditorCompositionShellAdapter adapter;
    MergeCompositionShellDiagnostics(
        adapter.ValidateRegisteredPanels(*snapshot, GetRegisteredPanelIds()));

    for (const auto& panel : m_panels)
    {
        const std::optional<bool> visible =
            GetCompositionPanelVisibility(panel->GetPanelId());
        m_window->SetPanelVisible(panel->GetPanelId(),
                                  visible.value_or(false));
    }
    return true;
}

void EditorShell::MergeCompositionShellDiagnostics(
    std::vector<EditorDiagnostic> diagnostics)
{
    for (EditorDiagnostic& diagnostic : diagnostics)
    {
        auto it = std::find_if(m_compositionShellDiagnostics.begin(),
                               m_compositionShellDiagnostics.end(),
                               [&diagnostic](const EditorDiagnostic& existing)
                               {
                                   return SameDiagnosticIdentity(existing,
                                                                 diagnostic);
                               });
        if (it == m_compositionShellDiagnostics.end())
        {
            m_compositionShellDiagnostics.push_back(std::move(diagnostic));
        }
    }

    m_host->GetEditorDiagnosticsService().ReplaceSource(
        kCompositionShellDiagnosticSource,
        m_compositionShellDiagnostics);
}

const ResolvedEditorCompositionSnapshot*
EditorShell::GetUsableCompositionSnapshot() const
{
    if (m_host == nullptr ||
        !m_host->GetCompositionSession().IsUsable() ||
        !m_host->GetCompositionSession().Snapshot().has_value())
    {
        return nullptr;
    }

    return &*m_host->GetCompositionSession().Snapshot();
}

std::vector<std::string> EditorShell::GetRegisteredPanelIds() const
{
    std::vector<std::string> ids;
    ids.reserve(m_panels.size());
    for (const auto& panel : m_panels)
    {
        ids.push_back(panel->GetPanelId());
    }
    return ids;
}

std::optional<bool> EditorShell::GetCompositionPanelVisibility(
    const std::string& panelId) const
{
    const ResolvedEditorCompositionSnapshot* snapshot =
        GetUsableCompositionSnapshot();
    if (snapshot == nullptr)
    {
        return std::nullopt;
    }

    auto it = std::find_if(snapshot->panels.begin(),
                           snapshot->panels.end(),
                           [&panelId](const ResolvedPanelDefinition& panel)
                           {
                               return panel.definition.id == panelId;
                           });
    if (it == snapshot->panels.end())
    {
        return false;
    }

    return it->visible;
}

UIDockArea EditorShell::ResolveCompositionDockArea(const std::string& panelId,
                                                   UIDockArea fallback) const
{
    const ResolvedEditorCompositionSnapshot* snapshot =
        GetUsableCompositionSnapshot();
    if (snapshot == nullptr)
    {
        return fallback;
    }

    auto it = std::find_if(snapshot->panels.begin(),
                           snapshot->panels.end(),
                           [&panelId](const ResolvedPanelDefinition& panel)
                           {
                               return panel.definition.id == panelId;
                           });
    if (it == snapshot->panels.end())
    {
        return fallback;
    }

    if (it->placement == "left")
        return UIDockArea::Left;
    if (it->placement == "right")
        return UIDockArea::Right;
    if (it->placement == "top")
        return UIDockArea::Top;
    if (it->placement == "bottom")
        return UIDockArea::Bottom;
    if (it->placement == "center")
        return UIDockArea::Center;
    if (it->placement == "floating")
        return UIDockArea::Floating;
    return fallback;
}

void EditorShell::BuildDefaultLayout()
{
    // `MenuDescriptor`/`MenuItemDescriptor` both come from `Shell/ShellLayout.h`.
    // Positional initialisers below match the struct layouts:
    //   MenuDescriptor      { title,    items }
    //   MenuItemDescriptor  { label, commandId, shortcut, separator }
    // A separator entry sets `separator = true` and leaves label/cmd/shortcut empty.

    // ── File menu ─────────────────────────────────────────────────────────────
    MenuDescriptor file;
    file.title = "File";
    file.items = {
        { "New Project…",    "saga.command.file.new_project",   "Ctrl+N",       false },
        { "Open Project…",   "saga.command.file.open_project",  "Ctrl+O",       false },
        { "Save All",        "saga.command.file.save",          "Ctrl+S",       false },
        { "",                "",                                "",             true  },
        { "New 2D Scene…",   "saga.command.file.new_scene_2d",  "",             false },
        { "New 3D Scene…",   "saga.command.file.new_scene_3d",  "",             false },
        { "",                "",                                "",             true  },
        { "Export Game…",    "saga.command.file.export_game",   "",             false },
    };
    if (m_canReturnHome)
        file.items.push_back(
            { "Close Project", "saga.command.file.close_project", "", false });
    file.items.push_back({ "", "", "", true });
    file.items.push_back(
        { "Exit", "saga.command.file.exit", "", false });

    // ── Edit menu ─────────────────────────────────────────────────────────────
    MenuDescriptor edit;
    edit.title = "Edit";
    edit.items = {
        { "Undo",            "saga.command.edit.undo",          "Ctrl+Z",       false },
        { "Redo",            "saga.command.edit.redo",          "Ctrl+Shift+Z", false },
    };

    // ── View menu ─────────────────────────────────────────────────────────────
    MenuDescriptor view;
    view.title = "View";
    view.items = ViewMenuItems(true);
    // ── Play menu ─────────────────────────────────────────────────────────────
    MenuDescriptor play;
    play.title = "Play";
    play.items = {
        { "Play",               "saga.command.world.play",        "F5",         false },
        { "Check Game",         "saga.command.world.check",       "",           false },
        { "", "", "", true },
        { "Single Player",      "saga.command.world.play_single", "",           false },
        { "Server + 2 Players", "saga.command.world.play_server", "",           false },
        { "", "", "", true },
    };
    for (const PlayerRangeChoice& choice : kPlayerRanges)
        play.items.push_back({choice.label, choice.commandId, "", false});
    MenuDescriptor authoring;
    authoring.title = "Layout";
    authoring.items = {
        { "Save Current Workspace", "saga.command.workspace.save", "", false },
        { "Reset Current Workspace", "saga.command.workspace.reset_current", "", false },
        { "Reset Saga Studio Layout", "saga.command.workspace.reset_layout", "", false },
    };
    m_layout.menus = { file, edit, view, play, authoring };
    m_layout.mainToolbarItems = {
        { "Play", "saga.command.world.play", "", false },
    };
}

} // namespace SagaEditor
