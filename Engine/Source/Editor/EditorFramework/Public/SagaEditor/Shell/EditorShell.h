// SPDX-License-Identifier: MPL-2.0
/// @file EditorShell.h
/// @brief Main editor shell — owns the main window, docking, menus, and panels.

#pragma once

#include "SagaEditor/Diagnostics/EditorDiagnostic.h"
#include "SagaEditor/Notifications/EditorNotificationCenter.h"
#include "SagaEditor/Play/LocalSession.h"
#include "SagaEditor/Project/EditorProjectWorkflowController.h"
#include "SagaEditor/Shell/ShellLayout.h"
#include "SagaEditor/Standalone/GameExport.h"
#include "SagaEditor/Standalone/StandaloneBuildCoordinator.h"
#include "SagaEditor/UI/IUIMainWindow.h"
#include <chrono>
#include <memory>
#include <filesystem>
#include <future>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace SagaEditor
{

struct ResolvedEditorCompositionSnapshot;
class CodeBoxPanel;
class CSharpSourceDocument;
class EditorHost;
class IPanel;
class ProductionDashboardPanel;
class RuntimeProcessController;
enum class SceneDimension;
enum class RuntimePlayState;
class SceneDocument;

// ─── Shell Configuration ──────────────────────────────────────────────────────

struct EditorShellConfig
{
    std::string windowTitle   = "Saga";
    int         windowWidth   = 1600;
    int         windowHeight  = 900;
    bool        maximized     = false;
    std::string workspacePath = "";
    std::string layoutPreset  = "Default";
    bool        registerDefaultPanels = true;
    bool        showOnInit = true;
    std::filesystem::path runtimeExecutable;
    std::function<void()> returnHome;
    std::function<void()> workspaceChanged;
    /// Called when the project gains or loses unsaved changes.
    std::function<void(bool dirty)> dirtyChanged;
    ProjectWorkflowPrompts projectWorkflowPrompts;
};

// ─── Editor Shell ─────────────────────────────────────────────────────────────

/// Owns the IUIMainWindow and all docked panels. Framework-free header — the
/// concrete window is supplied by the composition root and spoken to through
/// IUIMainWindow.
/// Extensions contribute panels and menu entries before the window is shown.
class EditorShell
{
public:
    EditorShell();
    ~EditorShell();

    /// Build the shell around a pre-existing backend window owned by a product
    /// host. Used when Saga mounts editor mode inside its own process/window.
    [[nodiscard]] bool Init(EditorHost&                    host,
                            std::unique_ptr<IUIMainWindow> window,
                            const EditorShellConfig&       cfg);

    /// Tear down panels and subsystems (called before the event loop exits).
    void Shutdown();

    /// Asks whether to bring back unsaved edits that the last session left
    /// behind (see EditorProjectWorkflowController::OfferRecovery).
    void OfferRecovery();

    // ─── Panel Management ─────────────────────────────────────────────────────

    /// Register a panel and dock it into the main window. Shell takes ownership.
    void RegisterPanel(std::unique_ptr<IPanel> panel,
                       UIDockArea              area = UIDockArea::Right);

    /// Undock and destroy a registered panel after running its shutdown hook.
    [[nodiscard]] bool UnregisterPanel(const std::string& panelId);

    /// Find a registered panel by its stable PanelId.
    [[nodiscard]] IPanel* FindPanel(const std::string& panelId) const;

    /// Return the current panel titles in registration order.
    [[nodiscard]] std::vector<std::string> GetRegisteredPanelTitles() const;

    // ─── Shell Chrome ─────────────────────────────────────────────────────────

    /// Replace the active shell layout descriptor and rebuild menus.
    void SetShellLayout(ShellLayout layout);

    [[nodiscard]] const ShellLayout& GetShellLayout() const noexcept;

    [[nodiscard]] const std::string& GetActiveLayoutPresetId() const noexcept;
    [[nodiscard]] const std::vector<std::string>& GetActiveToolbarCommands() const noexcept;
    [[nodiscard]] const std::vector<std::string>& GetActiveToolCommands() const noexcept;

    // ─── Accessors ────────────────────────────────────────────────────────────

    [[nodiscard]] IUIMainWindow& GetMainWindow() noexcept;
    [[nodiscard]] EditorHost&    GetHost()       noexcept;
    [[nodiscard]] bool CanCloseWorkspace();

private:
    // ─── Internals ────────────────────────────────────────────────────────────

    void RegisterDefaultPanels();
    void BuildDefaultLayout();
    bool BuildCompositionLayout();
    bool ApplyCompositionShortcuts();
    bool ApplyCompositionPanelVisibility();
    void MergeCompositionShellDiagnostics(std::vector<EditorDiagnostic> diagnostics);
    [[nodiscard]] const ResolvedEditorCompositionSnapshot* GetUsableCompositionSnapshot() const;
    [[nodiscard]] std::vector<std::string> GetRegisteredPanelIds() const;
    [[nodiscard]] std::optional<bool> GetCompositionPanelVisibility(
        const std::string& panelId) const;
    [[nodiscard]] UIDockArea ResolveCompositionDockArea(
        const std::string& panelId,
        UIDockArea fallback) const;
    void WireNotificationSink();
    void SyncWorkflowCommandState();
    /// The status bar: Ready or Playing, the scene and selected object, F5.
    void SyncStatusBar(RuntimePlayState runtimeState, const SceneDocument* scene);
    /// Shows why the last Play failed, once per Play session.
    void ReportPlayFailure();
    /// Lists in Problems what the running game says went wrong while it
    /// keeps playing, as it says it.
    void ReportPlayWarnings();
    /// Saga Check: Play without a window for a moment, listed in Problems.
    /// A quiet check runs by itself a moment after Save All: it doesn't
    /// open Problems, and Play or Check Game takes over from it.
    void StartGameCheck(bool quiet = false);
    /// After Play or Check Game saved: true when the packages follow what
    /// was saved. Otherwise it gets them ready and runs `commandId` again by
    /// itself once they are, or says why it can't, so Play is never grey or
    /// silent because of them.
    bool PackagesReadyFor(const std::string& commandId, const std::string& action);
    void RunAfterPackages();
    /// The project file or a script changed while unsaved: the packages
    /// follow once it is saved.
    void RefreshPackagesAfterSave();
    void PollGameCheck();
    /// The line under the scene while the Code Box is closed: what the
    /// selected object runs, and a button that opens it as blocks.
    void SyncBehaviorLine();
    /// The one selected object's name in the open scene, or empty.
    [[nodiscard]] std::string SelectedObjectName() const;
    /// Ticks Single Player or Server + 2 Players in the Play menu.
    void SyncPlayChoice();
    /// The running Play, as the Hierarchy and the Local Session panel follow it.
    [[nodiscard]] LocalPlaySession CurrentPlaySession() const;
    /// Asks for a name and adds a 2D or 3D scene to the project, then shows it.
    void NewScene(SceneDimension dimension);
    /// Opens settings without changing the project. Only Export starts work.
    void StartGameExport();
    std::string BeginGameExport(GameExportSettings& settings);
    /// Finishes a background export once it is done: open the folder or show why not.
    void FinishGameExport();
    /// Shows a list of problems under one Problems source and jumps to the first line.
    void ShowProblems(const char* source, std::vector<DocumentDiagnostic> diagnostics,
                      std::string_view headline);
    /// Opens the C# file of a problem at its line, on whichever Code box tab is open.
    bool ShowSourceLocation(const EditorDiagnosticLocation& location);
    void RegisterLayoutCommands();
    /// Puts Saga Studio's panels in place and applies the person's choices.
    void ApplyStudioLayout(bool restoreLayout);
    void ApplyUserWorkspace(bool restoreLayout);
    /// Applies the person's Code Box, blocks and technical details choices.
    void ApplyPresentation();
    void SaveLayout();

    EditorHost*                          m_host = nullptr; ///< Non-owning.
    std::unique_ptr<IUIMainWindow>       m_window;
    std::vector<std::unique_ptr<IPanel>> m_panels;         ///< All panels, owned.
    ShellLayout                          m_layout;
    std::string                          m_activeLayoutPresetId = "Default";
    std::vector<std::string>             m_activeToolbarCommands;
    std::vector<std::string>             m_activeToolCommands;
    std::vector<EditorDiagnostic>        m_compositionShellDiagnostics;
    EditorNotificationSubscription       m_notificationSubscription =
        kInvalidEditorNotificationSubscription;
    std::unique_ptr<RuntimeProcessController> m_runtimeProcessController;
    /// Set while Saga Check plays the game headless; Play waits for it.
    std::unique_ptr<RuntimeProcessController> m_gameCheck;
    std::optional<std::chrono::steady_clock::time_point> m_gameCheckRunningSince;
    bool m_gameCheckQuiet = false;
    bool m_playAfterCheck = false;
    bool m_checkFoundSomething = false;
    std::optional<std::chrono::steady_clock::time_point> m_quietCheckDue;
    std::chrono::steady_clock::time_point m_nextRecoveryFlush{};
    bool m_recoveryWarningShown = false;
    std::string m_afterPackagesCommand;
    int m_afterPackagesTries = 0;
    bool m_runningAfterPackages = false;
    std::unique_ptr<EditorProjectWorkflowController> m_projectWorkflowController;
    bool m_technicalDetails = false; ///< Customize Editor's Technical details.
    bool m_compositionOwnsToolbar = false; ///< A composition artifact set the toolbar.
    bool m_canReturnHome = false;
    std::function<void()> m_workspaceChanged;
    std::function<void(bool)> m_dirtyChanged;
    std::size_t m_statusEntityIndex = 0; ///< A hint validated against the current scene and selection.
    bool m_lastDirty = false;
    std::string m_reportedPlayFailure; ///< Play session whose failure is already shown.
    std::string m_warningsSession;     ///< Play session whose warnings Problems lists.
    std::size_t m_warningsShown = 0;   ///< How many of them it lists.
    /// Restart stopped the game and starts it again once it has stopped.
    bool m_restartAfterStop = false;
    /// The Play session whose keys the status bar shows.
    std::string m_controlsSession;
    /// Play runs a server on this computer and opens player windows that join it.
    bool m_playWithPlayers = false;
    /// What a server Play sends each player: only the objects this many
    /// metres from their character, or everything at 0.
    std::uint32_t m_playerRange = 0;
    CodeBoxPanel* m_codeBoxPanel = nullptr; ///< Owned by the panel registry.
    /// The selected object's behavior scripts, as Properties lists them.
    std::vector<CSharpSourceDocument*> m_selectedScripts;
    /// True while the Code Box is in view under the scene.
    bool m_codeBoxShown = false;
    std::filesystem::path m_runtimeExecutable;
    struct ExportActivity;
    std::shared_ptr<ExportActivity> m_exportActivity;
    /// Valid while an export runs: the build, then the optional zip made from it.
    std::future<std::pair<StandaloneBuildResult, GameZipResult>> m_gameExport;
};

} // namespace SagaEditor
