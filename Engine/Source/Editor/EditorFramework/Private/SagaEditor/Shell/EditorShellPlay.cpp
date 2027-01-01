// SPDX-License-Identifier: MPL-2.0
/// @file EditorShellPlay.cpp
/// @brief The editor shell: Play, new scenes, the game check and exporting the
///        game.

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
    auto game = ExportedGame::From(result, zip);
    game.elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - activity->started);
    game.cancelled = activity->cancelled.load();
    m_window->CompleteGameExport(game);
    m_window->SetStatusMessage(zip.Succeeded()
        ? "Export complete. " + SagaEngine::Core::PathToUtf8(result.outputDirectory)
        : zip.problem + " The game folder is complete.");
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

} // namespace SagaEditor
