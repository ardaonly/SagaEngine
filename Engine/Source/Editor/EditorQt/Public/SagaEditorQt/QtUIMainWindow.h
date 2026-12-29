// SPDX-License-Identifier: MPL-2.0
/// @file QtUIMainWindow.h
/// @brief Qt backend implementation of IUIMainWindow — wraps QMainWindow.

#pragma once

#include "SagaEditor/UI/IUIMainWindow.h"
#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

class QMainWindow;
class QStackedWidget;

namespace SagaEditor
{

// ─── Qt Main Window ───────────────────────────────────────────────────────────

/// Concrete QMainWindow hidden behind IUIMainWindow. The typed Window accessor
/// exists only so the Qt composition root can parent native dialogs.
class QtUIMainWindow final : public IUIMainWindow
{
public:
    QtUIMainWindow(const std::string& title, int width, int height);
    /// Attach Editor chrome to a foreign product window without taking its
    /// lifetime or top-level close policy. The product owner must consult
    /// EditorWorkspaceSession::CanCloseWorkspace() from its closeEvent.
    QtUIMainWindow(QMainWindow& window, QStackedWidget& centralStack);
    ~QtUIMainWindow() override;

    /// Set before mounting the editor to offer the host's feedback dialog.
    void SetOnFeedback(std::function<void()> callback);

    // ─── IUIMainWindow ────────────────────────────────────────────────────────

    void Show()                              override;
    void ShowMaximized()                     override;
    void Hide()                              override;
    void Close()                             override;
    void SetTitle(const std::string& title)  override;
    void SetSize(int width, int height)      override;

    [[nodiscard]] int   GetWidth()           const noexcept override;
    [[nodiscard]] int   GetHeight()          const noexcept override;

    void ApplyShellLayout(const ShellLayout& layout)  override;
    void SetStatusMessage(const std::string& message) override;
    void SetStatusState(UIStatusState state, const std::string& label) override;
    void SetStatusContext(const std::string& context) override;
    void SetStatusHint(const std::string& hint) override;
    void SetStatusControls(const std::vector<std::string>& keys, const std::string& words) override;
    void SetCommandEnabled(const std::string& commandId, bool enabled) override;
    void SetCommandChecked(const std::string& commandId, bool checked) override;
    void SetPlayActive(bool active) override;
    void SetPlayUnavailableReason(const std::string& reason) override;
    bool RevealFolder(const std::filesystem::path& folder) override;
    void ShowGameExport(const GameExportSettings&, ExportCallback, std::function<void()>,
                        ExportInspector = {}) override;
    void UpdateGameExport(const StandaloneBuildProgress&) override;
    void EndGameExport(const std::string& problem) override;
    void CompleteGameExport(const ExportedGame& game) override;
    bool AskYesNo(const std::string& title, const std::string& question) override;
    std::optional<std::string> AskText(const std::string& title, const std::string& question,
        const std::string& suggestion) override;
    void ResetWorkspaceLayout() override;
    void ApplyStudioLayout(const StudioDockLayout& layout) override;
    void ShowToast(const std::string& message) override;
    void DockPanel(QWidget*           widget,
                   const std::string& panelId,
                   const std::string& title,
                   UIDockArea         area)            override;
    void UndockPanel(const std::string& panelId)      override;
    void FocusPanel (const std::string& panelId)      override;
    void SetPanelVisible(const std::string& panelId,
                         bool               visible)  override;

    [[nodiscard]] std::vector<uint8_t> SaveState()                             const override;
    [[nodiscard]] bool                 RestoreState(const std::vector<uint8_t>& state) override;

    void SetOnClose(CloseCallback cb) override;
    void SetOnCommand(CommandCallback cb) override;
    void SetOnWorkflowStatePoll(WorkflowStateCallback cb) override;

    [[nodiscard]] ::QMainWindow* Window() const noexcept;

private:
    struct Impl;                   ///< Pimpl — hides QMainWindow and all Qt types.
    std::unique_ptr<Impl> m_impl;
};

} // namespace SagaEditor
