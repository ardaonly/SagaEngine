// SPDX-License-Identifier: MPL-2.0
/// @file IUIMainWindow.h
/// @brief Abstract main window — title, visibility, menus, status, and docking host.

#pragma once

#include "SagaEditor/Shell/StudioLayout.h"
#include "SagaEditor/Shell/ShellLayout.h"
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>

class QWidget;

namespace SagaEditor
{
struct ExportedGame;
struct GameExportSettings;
struct GameExportReport;
struct StandaloneBuildProgress;
// ─── Dock Area Hint ───────────────────────────────────────────────────────────

/// What the editor is doing, for the dot or mark at the start of the status
/// bar: ready, busy (starting or stopping the game), playing, or a problem.
enum class UIStatusState : uint8_t
{
    Ready,
    Working,
    Playing,
    Problem,
};

/// Typed editor-shell dock placement hint interpreted by the Qt composition.
enum class UIDockArea : uint8_t
{
    Left,
    Right,
    Top,
    Bottom,
    Center,   ///< Set as the central widget (not a dock).
    Floating, ///< Open as a floating window.
};

// ─── Main Window Interface ────────────────────────────────────────────────────

/// Editor-shell window ownership and test seam for chrome, docking, and events.
/// QtUIMainWindow is the production implementation composed by EditorQt.
class IUIMainWindow
{
public:
    using CloseCallback = std::function<bool()>;
    using CommandCallback = std::function<void(const std::string& commandId)>;
    using WorkflowStateCallback = std::function<void()>;
    using ExportCallback = std::function<std::string(GameExportSettings&)>;
    // Runs on a worker. Capture immutable data only, never the editor or window.
    using ExportInspector = std::function<GameExportReport(const GameExportSettings&)>;

    /// The callback starts a build or returns a problem for the still-open dialog.
    virtual void ShowGameExport(const GameExportSettings&, ExportCallback, std::function<void()>,
                                ExportInspector = {}) {}
    virtual void UpdateGameExport(const StandaloneBuildProgress&) {}
    virtual void EndGameExport(const std::string& /*problem*/) {}
    virtual void CompleteGameExport(const ExportedGame&) { EndGameExport({}); }

    virtual ~IUIMainWindow() = default;

    // ─── Visibility & Sizing ──────────────────────────────────────────────────

    virtual void Show()                          = 0;
    virtual void ShowMaximized()                 = 0;
    virtual void Hide()                          = 0;
    virtual void Close()                         = 0;

    virtual void SetTitle(const std::string& title) = 0;
    virtual void SetSize(int width, int height)     = 0;

    [[nodiscard]] virtual int  GetWidth()        const noexcept = 0;
    [[nodiscard]] virtual int  GetHeight()       const noexcept = 0;

    // ─── Chrome ───────────────────────────────────────────────────────────────

    /// Rebuild the entire menu bar from a ShellLayout descriptor.
    virtual void ApplyShellLayout(const ShellLayout& layout) = 0;

    /// Write a message to the status bar.
    virtual void SetStatusMessage(const std::string& message) = 0;

    /// The status bar's parts, as in the editor design: what the editor is
    /// doing ("Ready"), where the creator is ("Main / Door") and the keys
    /// that help next ("F5  Play"). Repeating a value changes nothing.
    virtual void SetStatusState(UIStatusState, const std::string& /*label*/) {}
    virtual void SetStatusContext(const std::string& /*context*/) {}
    virtual void SetStatusHint(const std::string& /*hint*/) {}
    /// While the game runs: the keys that play it, each in a key box, and
    /// what they do ("W A S D" "or arrow keys to move"). No keys hide it.
    virtual void SetStatusControls(const std::vector<std::string>& /*keys*/,
                                   const std::string& /*words*/) {}

    /// Synchronise every native action representing a command.
    virtual void SetCommandEnabled(const std::string&, bool) {}
    virtual void SetCommandChecked(const std::string&, bool) {}
    /// The one Play button turns into Stop while the game runs.
    virtual void SetPlayActive(bool) {}
    /// Why Play is greyed out, shown on the button; empty while it can be pressed.
    virtual void SetPlayUnavailableReason(const std::string& /*reason*/) {}
    /// Opens a folder in the system file browser (an exported game, say).
    virtual bool RevealFolder(const std::filesystem::path&) { return false; }
    /// Asks the creator a yes or no question. Without a screen the answer is no.
    virtual bool AskYesNo(const std::string& /*title*/, const std::string& /*question*/)
    { return false; }
    /// Asks the creator for a short text such as a name, starting from
    /// `suggestion`. Nothing when they cancel or there is no screen.
    virtual std::optional<std::string> AskText(const std::string& /*title*/,
        const std::string& /*question*/, const std::string& /*suggestion*/)
    { return std::nullopt; }

    /// Restore the backend's canonical dock placement.
    virtual void ResetWorkspaceLayout() {}

    /// Arrange docks the way Saga Studio describes: tabbed groups left,
    /// right and under the scene. Backends without zones fall back to their
    /// canonical placement.
    virtual void ApplyStudioLayout(const StudioDockLayout&) { ResetWorkspaceLayout(); }

    /// A short, self-dismissing message such as what a reset put back.
    virtual void ShowToast(const std::string& message) { SetStatusMessage(message); }

    // ─── Panel Docking ────────────────────────────────────────────────────────

    /// Dock a panel widget into the given area. The window takes display
    /// ownership of the widget.
    virtual void DockPanel(QWidget*           widget,
                           const std::string& panelId,
                           const std::string& title,
                           UIDockArea         area)         = 0;

    /// Remove a docked panel by its PanelId.
    virtual void UndockPanel(const std::string& panelId)   = 0;

    /// Raise / show a docked panel by its PanelId.
    virtual void FocusPanel(const std::string& panelId)    = 0;

    /// Show or hide a docked panel by its PanelId without destroying it.
    virtual void SetPanelVisible(const std::string& panelId,
                                 bool               visible) = 0;


    // ─── Layout Persistence ───────────────────────────────────────────────────

    /// Serialise the current window and dock arrangement to a byte blob.
    [[nodiscard]] virtual std::vector<uint8_t> SaveState()                        const = 0;

    /// Restore a previously saved arrangement. Returns false on mismatch.
    [[nodiscard]] virtual bool                 RestoreState(const std::vector<uint8_t>& state) = 0;

    // ─── Events ───────────────────────────────────────────────────────────────

    /// Install close policy when this adapter owns the top-level window.
    /// A composition attaching to a foreign desktop window leaves close
    /// authority with that owner, which must query the workspace session.
    virtual void SetOnClose(CloseCallback cb) = 0;

    /// Called when a menu or toolbar action carrying a command id is triggered.
    virtual void SetOnCommand(CommandCallback cb) = 0;

    /// Lightweight callback driven by the native UI event loop.
    virtual void SetOnWorkflowStatePoll(WorkflowStateCallback) {}
};

} // namespace SagaEditor
