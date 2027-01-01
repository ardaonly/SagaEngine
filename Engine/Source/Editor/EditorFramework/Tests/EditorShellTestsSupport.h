// SPDX-License-Identifier: MPL-2.0
/// @file EditorShellTestsSupport.h
/// @brief The fixtures and helpers the tests split out of EditorShellTests.cpp share.

#pragma once

#include "SagaEditor/Commands/CommandDispatcher.h"
#include "SagaEditor/Shell/StudioLayout.h"
#include "SagaEditor/Commands/CommandRegistry.h"
#include "SagaEditor/Commands/ShortcutManager.h"
#include "SagaEditor/Commands/UndoRedoStack.h"
#include "SagaEditor/Customization/WorkspaceCustomizationSession.h"
#include "SagaEditor/Diagnostics/IEditorDiagnosticsService.h"
#include "SagaEditor/Host/EditorHost.h"
#include "SagaEditor/Panels/IPanel.h"
#include "SagaEditor/Selection/SelectionManager.h"
#include "SagaEditor/Settings/MemoryEditorSettingsStore.h"
#include "SagaEditor/Shell/EditorShell.h"
#include "SagaEditor/Preferences/EditorPreferences.h"
#include "SagaEditor/UI/IUIMainWindow.h"
#include "SagaEditor/Workspaces/UserWorkspace.h"
#include "SagaEditor/Workspaces/LegacyLayoutIds.h"
#include <gtest/gtest.h>
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iterator>
#include <memory>
#include <sstream>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace EditorShellTestsSupport
{

using namespace SagaEditor;

class FakeMainWindow final : public IUIMainWindow
{
public:
    void Show() override { shown = true; }
    void ShowMaximized() override { maximized = true; shown = true; }
    void Hide() override { shown = false; }
    void Close() override
    {
        closed = true;
        if (onClose)
        {
            onClose();
        }
    }

    void SetTitle(const std::string& value) override { title = value; }
    void SetSize(int w, int h) override { width = w; height = h; }

    [[nodiscard]] int GetWidth() const noexcept override { return width; }
    [[nodiscard]] int GetHeight() const noexcept override { return height; }

    void ApplyShellLayout(const ShellLayout& value) override
    {
        layout = value;
        ++layoutApplyCount;
    }

    void SetStatusMessage(const std::string& value) override { status = value; }
    void SetCommandEnabled(const std::string& commandId, bool enabled) override
    {
        commandEnabled[commandId] = enabled;
    }
    void SetCommandChecked(const std::string& commandId, bool checked) override
    {
        commandChecked[commandId] = checked;
    }
    void ResetWorkspaceLayout() override { ++resetLayoutCount; }
    void ApplyStudioLayout(const StudioDockLayout& value) override
    {
        appliedLayouts.push_back(value);
        ResetWorkspaceLayout();
    }
    void ShowToast(const std::string& message) override { toasts.push_back(message); }

    void DockPanel(QWidget*,
                   const std::string& panelId,
                   const std::string&,
                   UIDockArea area) override
    {
        visiblePanels[panelId] = true;
        dockAreas[panelId] = area;
    }

    void UndockPanel(const std::string& panelId) override
    {
        visiblePanels.erase(panelId);
    }

    void FocusPanel(const std::string& panelId) override
    {
        focusedPanels.push_back(panelId);
    }

    void SetPanelVisible(const std::string& panelId, bool visible) override
    {
        visiblePanels[panelId] = visible;
    }

    [[nodiscard]] std::vector<uint8_t> SaveState() const override { return savedState; }
    [[nodiscard]] bool RestoreState(const std::vector<uint8_t>& state) override
    {
        restoredState = state;
        ++restoreStateCount;
        return restoreStateResult;
    }

    void SetOnClose(CloseCallback cb) override { onClose = std::move(cb); }
    void SetOnCommand(CommandCallback cb) override { onCommand = std::move(cb); }
    void SetOnWorkflowStatePoll(WorkflowStateCallback cb) override
    {
        onWorkflowStatePoll = std::move(cb);
    }

    int width = 1600;
    int height = 900;
    bool shown = false;
    bool maximized = false;
    bool closed = false;
    std::string title;
    std::string status;
    ShellLayout layout;
    int layoutApplyCount = 0;
    int resetLayoutCount = 0;
    int restoreStateCount = 0;
    bool restoreStateResult = true;
    std::vector<uint8_t> savedState;
    std::vector<uint8_t> restoredState;
    std::unordered_map<std::string, bool> visiblePanels;
    std::unordered_map<std::string, UIDockArea> dockAreas;
    std::unordered_map<std::string, bool> commandEnabled;
    std::unordered_map<std::string, bool> commandChecked;
    std::vector<std::string> focusedPanels;
    std::vector<StudioDockLayout> appliedLayouts;
    std::vector<std::string> toasts;
    CloseCallback onClose;
    CommandCallback onCommand;
    WorkflowStateCallback onWorkflowStatePoll;
};

class FakePanel final : public IPanel
{
public:
    FakePanel(std::string panelId, std::string titleText)
        : id(std::move(panelId)), title(std::move(titleText))
    {}

    [[nodiscard]] PanelId GetPanelId() const override { return id; }
    [[nodiscard]] std::string GetTitle() const override { return title; }
    [[nodiscard]] QWidget* Widget() const noexcept override { return nullptr; }

    std::string id;
    std::string title;
};

} // namespace EditorShellTestsSupport
