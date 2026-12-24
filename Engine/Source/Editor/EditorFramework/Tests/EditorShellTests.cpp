// SPDX-License-Identifier: MPL-2.0
/// @file EditorShellTests.cpp
/// @brief GoogleTest coverage for composition and authoring-mode shell behavior.

#include "SagaEditor/Commands/CommandDispatcher.h"
#include "SagaEditor/Authoring/AuthoringMode.h"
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

namespace
{

using namespace SagaEditor;
namespace fs = std::filesystem;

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
    void ApplyWorkModeLayout(const WorkModeLayout& value) override
    {
        appliedLayouts.push_back(value);
        ResetWorkspaceLayout();
    }
    void SetWorkModes(const std::vector<EditorWorkMode>& modes,
                      const std::string& activeModeId) override
    {
        workModeIds.clear();
        for (const auto& mode : modes) workModeIds.push_back(mode.id);
        activeWorkMode = activeModeId;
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
    std::vector<WorkModeLayout> appliedLayouts;
    std::vector<std::string> workModeIds;
    std::string activeWorkMode;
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

class RecordingAction final : public IEditorAction
{
public:
    void Execute() override { value = true; }
    void Undo() override { value = false; }
    [[nodiscard]] std::string GetLabel() const override { return "Recording action"; }

    bool value = false;
};

void HashAppend(uint64_t& hash, const std::string& bytes)
{
    constexpr uint64_t kPrime = 1099511628211ull;
    for (unsigned char c : bytes)
    {
        hash ^= static_cast<uint64_t>(c);
        hash *= kPrime;
    }
}

[[nodiscard]] std::string StableHashBytes(const std::string& bytes)
{
    uint64_t hash = 14695981039346656037ull;
    HashAppend(hash, bytes);
    std::ostringstream output;
    output << std::hex << std::setw(16) << std::setfill('0') << hash;
    return output.str();
}

void WriteFile(const fs::path& path, const std::string& text)
{
    fs::create_directories(path.parent_path());
    std::ofstream output(path, std::ios::trunc);
    output << text;
}

[[nodiscard]] std::string ShellCompositionArtifactJson()
{
    return R"({
      "artifactKind": "saga.editor.composition",
      "artifactVersion": 1,
      "schemaPackage": "saga.editor",
      "schemaPackageVersion": 1,
      "compositionId": "saga.editor.shell",
      "metadata": { "displayName": "Saga Shell Composition" },
      "panels": [
        {
          "id": "saga.panel.hierarchy",
          "displayName": "Hierarchy",
          "kind": "builtin",
          "defaultVisible": false
        },
        {
          "id": "saga.panel.viewport",
          "displayName": "Viewport",
          "kind": "builtin",
          "defaultVisible": true
        }
      ],
      "actions": [
        {
          "id": "saga.command.file.save",
          "displayName": "Save Scene",
          "category": "File",
          "safeInProduct": true
        },
        {
          "id": "saga.command.view.hierarchy",
          "displayName": "Hierarchy",
          "category": "View",
          "safeInProduct": true
        }
      ],
      "menus": [
        {
          "id": "saga.menu.file",
          "displayName": "Composition File",
          "items": [
            { "kind": "action", "actionId": "saga.command.file.save" },
            { "kind": "separator" },
            { "kind": "action", "actionId": "saga.command.view.hierarchy" }
          ]
        }
      ],
      "toolbars": [
        {
          "id": "saga.toolbar.main",
          "displayName": "Main",
          "actions": ["saga.command.file.save"]
        }
      ],
      "shortcuts": [
        {
          "id": "saga.shortcut.file.save",
          "actionId": "saga.command.file.save",
          "chord": "Ctrl+Alt+S"
        }
      ],
      "workspaceLayouts": [
        {
          "id": "saga.layout.default",
          "displayName": "Default"
        }
      ],
      "workspaces": [
        {
          "id": "saga.workspace.default",
          "displayName": "Default",
          "layoutId": "saga.layout.default",
          "visiblePanels": ["saga.panel.viewport"]
        }
      ],
      "editorModes": [
        {
          "id": "saga.mode.scene",
          "displayName": "Scene",
          "workspaceId": "saga.workspace.default",
          "requiredPanels": ["saga.panel.viewport"]
        }
      ]
    })";
}

[[nodiscard]] std::string ShellCompositionWithMissingBindingsJson()
{
    return R"({
      "artifactKind": "saga.editor.composition",
      "artifactVersion": 1,
      "schemaPackage": "saga.editor",
      "schemaPackageVersion": 1,
      "compositionId": "saga.editor.shell",
      "metadata": { "displayName": "Saga Shell Composition" },
      "panels": [
        {
          "id": "saga.panel.hierarchy",
          "displayName": "Hierarchy",
          "kind": "builtin",
          "defaultVisible": true
        },
        {
          "id": "saga.panel.missing",
          "displayName": "Missing Panel",
          "kind": "builtin",
          "defaultVisible": true
        }
      ],
      "actions": [
        {
          "id": "saga.command.missing",
          "displayName": "Missing Command",
          "category": "Test",
          "safeInProduct": true
        }
      ],
      "menus": [
        {
          "id": "saga.menu.test",
          "displayName": "Composition Test",
          "items": [
            { "kind": "action", "actionId": "saga.command.missing" }
          ]
        }
      ],
      "toolbars": [
        {
          "id": "saga.toolbar.main",
          "displayName": "Main",
          "actions": ["saga.command.missing"]
        }
      ],
      "shortcuts": [
        {
          "id": "saga.shortcut.missing",
          "actionId": "saga.command.missing",
          "chord": "Ctrl+M"
        }
      ],
      "workspaceLayouts": [
        {
          "id": "saga.layout.default",
          "displayName": "Default"
        }
      ],
      "workspaces": [
        {
          "id": "saga.workspace.default",
          "displayName": "Default",
          "layoutId": "saga.layout.default",
          "visiblePanels": ["saga.panel.hierarchy", "saga.panel.missing"]
        }
      ],
      "editorModes": [
        {
          "id": "saga.mode.scene",
          "displayName": "Scene",
          "workspaceId": "saga.workspace.default",
          "requiredPanels": ["saga.panel.hierarchy"]
        }
      ]
    })";
}

[[nodiscard]] fs::path WriteShellCompositionFixture(const fs::path& root,
                                                    std::string artifactText)
{
    fs::remove_all(root);
    WriteFile(root / "saga.editor.shell.composition.json", artifactText);
    WriteFile(root / "saga.editor.shell.manifest.json",
              std::string{R"({
        "manifestKind": "saga.editor.composition.manifest",
        "manifestVersion": 1,
        "compositionId": "saga.editor.shell",
        "artifactPath": "saga.editor.shell.composition.json",
        "artifactHash": ")" + StableHashBytes(artifactText) + R"(",
        "schemaPackage": "saga.editor",
        "schemaPackageVersion": 1,
        "compilerVersion": "test"
      })"});
    return root / "saga.editor.shell.manifest.json";
}

[[nodiscard]] fs::path WriteShellOverlayFixture(const fs::path& root)
{
    WriteFile(root / "saga.editor.shell.overlay.json",
              R"({
        "schemaVersion": 1,
        "baseCompositionId": "saga.editor.shell",
        "overlayId": "user.shell.test",
        "layoutOverrides": [
          {
            "workspaceId": "saga.workspace.default",
            "panelId": "saga.panel.hierarchy",
            "placement": "left",
            "visible": false
          },
          {
            "workspaceId": "saga.workspace.default",
            "panelId": "saga.panel.viewport",
            "placement": "center",
            "visible": true
          }
        ],
        "shortcutOverrides": [],
        "visibilityOverrides": [],
        "toolbarOverrides": []
      })");
    return root / "saga.editor.shell.overlay.json";
}

[[nodiscard]] bool HasDiagnosticCode(const std::vector<EditorDiagnostic>& diagnostics,
                                     const std::string& code)
{
    return std::any_of(diagnostics.begin(),
                       diagnostics.end(),
                       [&code](const EditorDiagnostic& diagnostic)
                       {
                           return diagnostic.source ==
                                      "editor.composition.shell" &&
                                  diagnostic.code == code;
                       });
}

[[nodiscard]] const WorkspaceCustomizationPanelState* FindCustomizationPanel(
    const WorkspaceCustomizationModel& model,
    const std::string& panelId)
{
    for (const WorkspaceCustomizationPanelState& panel : model.panels)
    {
        if (panel.id == panelId)
        {
            return &panel;
        }
    }
    return nullptr;
}

[[nodiscard]] const ActionCustomizationCapability* FindCustomizationAction(
    const WorkspaceCustomizationModel& model,
    const std::string& actionId)
{
    for (const ActionCustomizationCapability& action : model.actions)
    {
        if (action.actionId == actionId)
        {
            return &action;
        }
    }
    return nullptr;
}

// ─── Composition Shell Projection ───────────────────────────────────────────────────────────────────────────────────────

TEST(EditorCompositionShellTest, SnapshotBuildsMenusToolbarsAndShortcuts)
{
    const fs::path root =
        fs::temp_directory_path() / "saga_editor_shell_composition_chrome";
    EditorCompositionStartupConfig composition;
    composition.manifestPath =
        WriteShellCompositionFixture(root, ShellCompositionArtifactJson());

    EditorHost host;
    ASSERT_TRUE(host.Init(std::make_unique<MemoryEditorSettingsStore>(),
                          fs::path{},
                          composition));

    EditorShell shell;
    EditorShellConfig cfg;
    cfg.registerDefaultPanels = false;
    cfg.showOnInit = false;
    ASSERT_TRUE(shell.Init(host, std::make_unique<FakeMainWindow>(), cfg));

    auto& window = dynamic_cast<FakeMainWindow&>(shell.GetMainWindow());
    ASSERT_EQ(window.layout.menus.size(), 1u);
    EXPECT_EQ(window.layout.menus[0].title, "Composition File");
    ASSERT_EQ(window.layout.menus[0].items.size(), 3u);
    EXPECT_EQ(window.layout.menus[0].items[0].commandId,
              "saga.command.file.save");
    EXPECT_EQ(window.layout.menus[0].items[0].shortcut, "Ctrl+Alt+S");
    EXPECT_TRUE(window.layout.menus[0].items[1].separator);
    ASSERT_EQ(window.layout.mainToolbarItems.size(), 1u);
    EXPECT_EQ(window.layout.mainToolbarItems[0].commandId,
              "saga.command.file.save");
    EXPECT_EQ(host.GetShortcutManager().GetBoundCommand(KeyChord{1u | 4u, 'S'}),
              "saga.command.file.save");

    shell.Shutdown();
    host.Shutdown();
}

TEST(EditorCompositionShellTest, SnapshotControlsPanelVisibilityAndPlacement)
{
    const fs::path root =
        fs::temp_directory_path() / "saga_editor_shell_composition_panels";
    EditorCompositionStartupConfig composition;
    composition.manifestPath =
        WriteShellCompositionFixture(root, ShellCompositionArtifactJson());
    composition.overlayPaths.push_back(WriteShellOverlayFixture(root));

    EditorHost host;
    ASSERT_TRUE(host.Init(std::make_unique<MemoryEditorSettingsStore>(),
                          fs::path{},
                          composition));

    EditorShell shell;
    EditorShellConfig cfg;
    cfg.registerDefaultPanels = false;
    cfg.showOnInit = false;
    ASSERT_TRUE(shell.Init(host, std::make_unique<FakeMainWindow>(), cfg));

    shell.RegisterPanel(std::make_unique<FakePanel>("saga.panel.hierarchy",
                                                    "Hierarchy"),
                        UIDockArea::Right);
    shell.RegisterPanel(std::make_unique<FakePanel>("saga.panel.viewport",
                                                    "Viewport"),
                        UIDockArea::Right);

    auto& window = dynamic_cast<FakeMainWindow&>(shell.GetMainWindow());
    EXPECT_FALSE(window.visiblePanels["saga.panel.hierarchy"]);
    EXPECT_TRUE(window.visiblePanels["saga.panel.viewport"]);
    EXPECT_EQ(window.dockAreas["saga.panel.hierarchy"], UIDockArea::Left);
    EXPECT_EQ(window.dockAreas["saga.panel.viewport"], UIDockArea::Center);

    shell.Shutdown();
    host.Shutdown();
}

TEST(EditorCompositionShellTest, RefreshesWorkspaceCustomizationAvailability)
{
    const fs::path root =
        fs::temp_directory_path() / "saga_editor_shell_customization_availability";
    EditorCompositionStartupConfig composition;
    composition.manifestPath =
        WriteShellCompositionFixture(root, ShellCompositionArtifactJson());

    EditorHost host;
    ASSERT_TRUE(host.Init(std::make_unique<MemoryEditorSettingsStore>(),
                          fs::path{},
                          composition));

    EditorShell shell;
    EditorShellConfig cfg;
    cfg.registerDefaultPanels = false;
    cfg.showOnInit = false;
    ASSERT_TRUE(shell.Init(host, std::make_unique<FakeMainWindow>(), cfg));

    shell.RegisterPanel(std::make_unique<FakePanel>("saga.panel.hierarchy",
                                                    "Hierarchy"),
                        UIDockArea::Left);

    const WorkspaceCustomizationModel& model =
        host.GetWorkspaceCustomizationSession().GetModel();
    EXPECT_EQ(model.status, WorkspaceCustomizationStatus::Ready);

    const WorkspaceCustomizationPanelState* hierarchy =
        FindCustomizationPanel(model, "saga.panel.hierarchy");
    ASSERT_NE(hierarchy, nullptr);
    EXPECT_TRUE(hierarchy->editable);

    const WorkspaceCustomizationPanelState* viewport =
        FindCustomizationPanel(model, "saga.panel.viewport");
    ASSERT_NE(viewport, nullptr);
    EXPECT_FALSE(viewport->editable);
    EXPECT_EQ(viewport->lockedReason,
              EditorCustomizationLockReason::UnavailableImplementation);

    const ActionCustomizationCapability* saveAction =
        FindCustomizationAction(model, "saga.command.file.save");
    ASSERT_NE(saveAction, nullptr);
    EXPECT_TRUE(saveAction->commandImplementationAvailable);
    EXPECT_TRUE(saveAction->shortcutAssignable);

    ASSERT_TRUE(host.GetWorkspaceCustomizationSession()
                    .GetController()
                    ->TogglePanelVisibility("saga.panel.hierarchy", true));
    EXPECT_TRUE(host.GetWorkspaceCustomizationSession().GetModel()
                    .restartRequired);

    shell.Shutdown();
    host.Shutdown();
}

TEST(EditorCompositionShellTest, DefaultLayoutHidesIncompleteCustomizationCommands)
{
    EditorHost host;
    ASSERT_TRUE(host.Init(std::make_unique<MemoryEditorSettingsStore>()));

    EditorShell shell;
    EditorShellConfig cfg;
    cfg.registerDefaultPanels = false;
    cfg.showOnInit = false;
    ASSERT_TRUE(shell.Init(host, std::make_unique<FakeMainWindow>(), cfg));

    bool foundCommand = false;
    for (const MenuDescriptor& menu : shell.GetShellLayout().menus)
    {
        for (const MenuItemDescriptor& item : menu.items)
        {
            if (item.commandId == "saga.command.view.customize_workspace")
            {
                foundCommand = true;
            }
        }
    }

    EXPECT_FALSE(foundCommand);
    EXPECT_EQ(host.GetCommandRegistry().Find(
                  "saga.command.view.customize_workspace"),
              nullptr);

    shell.Shutdown();
    host.Shutdown();
}

TEST(EditorCompositionShellTest, CustomizeWorkspacePanelHasProductViewCommand)
{
    EditorHost host;
    ASSERT_TRUE(host.Init(std::make_unique<MemoryEditorSettingsStore>()));

    EditorShell shell;
    EditorShellConfig cfg;
    cfg.registerDefaultPanels = false;
    cfg.showOnInit = false;
    ASSERT_TRUE(shell.Init(host, std::make_unique<FakeMainWindow>(), cfg));

    shell.RegisterPanel(
        std::make_unique<FakePanel>("saga.panel.customize_workspace",
                                    "Customize Workspace"),
        UIDockArea::Right);

    auto& window = dynamic_cast<FakeMainWindow&>(shell.GetMainWindow());
    window.visiblePanels["saga.panel.customize_workspace"] = false;

    EXPECT_TRUE(host.GetCommandDispatcher().Dispatch(
        "saga.command.view.customize_workspace"));
    EXPECT_TRUE(window.visiblePanels["saga.panel.customize_workspace"]);
    ASSERT_EQ(window.focusedPanels.size(), 1u);
    EXPECT_EQ(window.focusedPanels.front(), "saga.panel.customize_workspace");

    shell.Shutdown();
    host.Shutdown();
}

TEST(EditorCompositionShellTest, ShortcutPreferencesPanelHasNoProductCommand)
{
    EditorHost host;
    ASSERT_TRUE(host.Init(std::make_unique<MemoryEditorSettingsStore>()));

    EditorShell shell;
    EditorShellConfig cfg;
    cfg.registerDefaultPanels = false;
    cfg.showOnInit = false;
    ASSERT_TRUE(shell.Init(host, std::make_unique<FakeMainWindow>(), cfg));

    shell.RegisterPanel(
        std::make_unique<FakePanel>("saga.panel.shortcut_preferences",
                                    "Shortcut Preferences"),
        UIDockArea::Right);

    auto& window = dynamic_cast<FakeMainWindow&>(shell.GetMainWindow());
    window.visiblePanels["saga.panel.shortcut_preferences"] = false;

    EXPECT_FALSE(host.GetCommandDispatcher().Dispatch(
        "saga.command.edit.shortcut_preferences"));
    EXPECT_FALSE(window.visiblePanels["saga.panel.shortcut_preferences"]);
    EXPECT_TRUE(window.focusedPanels.empty());

    shell.Shutdown();
    host.Shutdown();
}

TEST(EditorCompositionShellTest, MissingCommandAndPanelEmitDiagnostics)
{
    const fs::path root =
        fs::temp_directory_path() / "saga_editor_shell_composition_diagnostics";
    EditorCompositionStartupConfig composition;
    composition.manifestPath = WriteShellCompositionFixture(
        root,
        ShellCompositionWithMissingBindingsJson());

    EditorHost host;
    ASSERT_TRUE(host.Init(std::make_unique<MemoryEditorSettingsStore>(),
                          fs::path{},
                          composition));

    EditorShell shell;
    EditorShellConfig cfg;
    cfg.registerDefaultPanels = false;
    cfg.showOnInit = false;
    ASSERT_TRUE(shell.Init(host, std::make_unique<FakeMainWindow>(), cfg));

    shell.RegisterPanel(std::make_unique<FakePanel>("saga.panel.hierarchy",
                                                    "Hierarchy"),
                        UIDockArea::Left);

    const std::vector<EditorDiagnostic>& diagnostics =
        host.GetEditorDiagnosticsService().GetAll();
    EXPECT_TRUE(HasDiagnosticCode(diagnostics, "CompositionShell.UnknownCommand"));
    EXPECT_TRUE(HasDiagnosticCode(diagnostics,
                                  "CompositionShell.UnknownShortcutCommand"));
    EXPECT_TRUE(HasDiagnosticCode(diagnostics,
                                  "CompositionShell.MissingPanelImplementation"));

    shell.Shutdown();
    host.Shutdown();
}

// ─── EditorHost / EditorShell Runtime Switch ─────────────────────────────────

TEST(EditorAuthoringModeShellTest, RuntimeModeSwitchChangesPresentationOnly)
{
    EditorHost host;
    ASSERT_TRUE(host.Init(std::make_unique<MemoryEditorSettingsStore>()));

    auto* selectionBefore = &host.GetSelectionManager();
    auto* commandRegistryBefore = &host.GetCommandRegistry();

    EditorShell shell;
    EditorShellConfig cfg;
    cfg.registerDefaultPanels = false;
    ASSERT_TRUE(shell.Init(host, std::make_unique<FakeMainWindow>(), cfg));

    shell.RegisterPanel(std::make_unique<FakePanel>("saga.panel.hierarchy", "Hierarchy"),
                        UIDockArea::Left);
    shell.RegisterPanel(std::make_unique<FakePanel>("saga.panel.viewport", "Viewport"),
                        UIDockArea::Center);
    shell.RegisterPanel(std::make_unique<FakePanel>("saga.panel.inspector", "Inspector"),
                        UIDockArea::Right);
    shell.RegisterPanel(std::make_unique<FakePanel>("saga.panel.console", "Console"),
                        UIDockArea::Bottom);
    shell.RegisterPanel(std::make_unique<FakePanel>("saga.panel.assetbrowser", "Assets"),
                        UIDockArea::Bottom);
    shell.RegisterPanel(std::make_unique<FakePanel>("saga.panel.code_box", "Code Box"),
                        UIDockArea::Bottom);
    shell.RegisterPanel(std::make_unique<FakePanel>("saga.panel.problems", "Problems"),
                        UIDockArea::Bottom);

    ASSERT_TRUE(host.GetCommandDispatcher().Dispatch(
        "saga.command.authoring.quick-production"));
    auto& window = dynamic_cast<FakeMainWindow&>(shell.GetMainWindow());

    EXPECT_EQ(host.GetEditorWorkModeService().Active().id, "quick-production");
    EXPECT_EQ(window.title, "Saga");
    EXPECT_EQ(window.status.rfind("Quick: ", 0), 0u) << "the status bar says how Quick is used";
    const auto viewMenu = [&window]
    {
        std::vector<std::string> ids;
        for (const MenuDescriptor& menu : window.layout.menus)
            if (menu.title == "View")
                for (const MenuItemDescriptor& item : menu.items)
                    if (!item.separator) ids.push_back(item.commandId);
        return ids;
    };
    const auto lists = [](const std::vector<std::string>& ids, const char* id)
    { return std::find(ids.begin(), ids.end(), id) != ids.end(); };
    EXPECT_FALSE(lists(viewMenu(), "saga.command.view.console")) << "Quick's View menu has no engine tools";
    EXPECT_FALSE(lists(viewMenu(), "saga.command.view.gpu_timings"));
    EXPECT_TRUE(lists(viewMenu(), "saga.command.view.problems")) << "messages point to Problems";
    EXPECT_TRUE(lists(viewMenu(), "saga.command.view.packages"));
    EXPECT_FALSE(window.visiblePanels["saga.panel.assetbrowser"]);
    EXPECT_FALSE(window.visiblePanels["saga.panel.code_box"]);
    EXPECT_FALSE(window.visiblePanels["saga.panel.console"]);
    EXPECT_EQ(selectionBefore, &host.GetSelectionManager());
    EXPECT_EQ(commandRegistryBefore, &host.GetCommandRegistry());

    ASSERT_TRUE(host.GetCommandDispatcher().Dispatch(
        "saga.command.authoring.full-control"));
    EXPECT_EQ(host.GetEditorWorkModeService().Active().id, "full-control");
    EXPECT_TRUE(window.visiblePanels["saga.panel.assetbrowser"]);
    EXPECT_TRUE(window.visiblePanels["saga.panel.code_box"]);
    EXPECT_TRUE(window.visiblePanels["saga.panel.problems"]);
    EXPECT_TRUE(window.visiblePanels["saga.panel.console"]);
    EXPECT_TRUE(lists(viewMenu(), "saga.command.view.console")) << "Full Control lists every panel";
    EXPECT_TRUE(lists(viewMenu(), "saga.command.view.gpu_timings"));
    EXPECT_EQ(selectionBefore, &host.GetSelectionManager());
    EXPECT_EQ(commandRegistryBefore, &host.GetCommandRegistry());
    // Quick keeps the objects in the Kit strip; Full Control adds the tree.
    EXPECT_EQ(window.toasts.back(),
        "Full Control: Hierarchy, Code Box, Assets, Problems and Console opened. "
        "The Code Box opens on C#.");
    EXPECT_FALSE(window.visiblePanels["saga.panel.packages"]);
    EXPECT_FALSE(window.visiblePanels["saga.panel.performance_transition"]);
    // Saga Studio is one editor, so the window is offered no modes to switch.
    EXPECT_EQ(window.workModeIds, (std::vector<std::string>{"full-control"}));
    EXPECT_EQ(window.activeWorkMode, "full-control");

    ASSERT_TRUE(host.GetCommandDispatcher().Dispatch(
        "saga.command.authoring.balanced"));
    EXPECT_EQ(host.GetEditorWorkModeService().Active().id, "balanced");
    // Saga Studio gives the scene the room: the Code Box, Problems and
    // Assets wait under it until a behavior or the toolbar opens them.
    EXPECT_TRUE(window.visiblePanels["saga.panel.hierarchy"]);
    EXPECT_FALSE(window.visiblePanels["saga.panel.code_box"]);
    EXPECT_FALSE(window.visiblePanels["saga.panel.assetbrowser"]);
    EXPECT_FALSE(window.visiblePanels["saga.panel.problems"]);
    EXPECT_FALSE(window.visiblePanels["saga.panel.console"]);
    EXPECT_EQ(window.activeWorkMode, "balanced");
    ASSERT_FALSE(window.appliedLayouts.empty());
    EXPECT_EQ(window.appliedLayouts.back().groups.size(), 4u)
        << "Kit, Objects, Properties and the code under the scene";

    shell.Shutdown();
    host.Shutdown();
}

TEST(EditorAuthoringModeShellTest, MountedWindowInitUsesInjectedWindowWithoutShowing)
{
    EditorHost host;
    ASSERT_TRUE(host.Init(std::make_unique<MemoryEditorSettingsStore>()));

    auto window = std::make_unique<FakeMainWindow>();
    FakeMainWindow* windowRaw = window.get();

    EditorShell shell;
    EditorShellConfig cfg;
    cfg.windowTitle = "Saga - Mounted Project";
    cfg.windowWidth = 1280;
    cfg.windowHeight = 720;
    cfg.registerDefaultPanels = false;
    cfg.showOnInit = false;

    ASSERT_TRUE(shell.Init(host, std::move(window), cfg));

    EXPECT_EQ(windowRaw->title, "Saga - Mounted Project");
    EXPECT_EQ(windowRaw->width, 1280);
    EXPECT_EQ(windowRaw->height, 720);
    EXPECT_FALSE(windowRaw->shown);
    EXPECT_FALSE(windowRaw->maximized);

    shell.RegisterPanel(std::make_unique<FakePanel>("saga.panel.hierarchy", "Hierarchy"),
                        UIDockArea::Left);
    shell.RegisterPanel(std::make_unique<FakePanel>("saga.panel.viewport", "Viewport"),
                        UIDockArea::Center);

    const std::vector<std::string> titles = shell.GetRegisteredPanelTitles();
    ASSERT_EQ(titles.size(), 2u);
    EXPECT_EQ(titles[0], "Hierarchy");
    EXPECT_EQ(titles[1], "Viewport");
    EXPECT_TRUE(windowRaw->visiblePanels["saga.panel.hierarchy"]);
    EXPECT_TRUE(windowRaw->visiblePanels["saga.panel.viewport"]);

    shell.Shutdown();
    host.Shutdown();
}

TEST(EditorCommandStateShellTest, PlayMenuChoosesSinglePlayerOrServerWithTwoPlayers)
{
    EditorHost host;
    ASSERT_TRUE(host.Init(std::make_unique<MemoryEditorSettingsStore>()));

    auto window = std::make_unique<FakeMainWindow>();
    FakeMainWindow* windowRaw = window.get();
    EditorShell shell;
    EditorShellConfig cfg;
    cfg.registerDefaultPanels = false;
    cfg.showOnInit = false;
    ASSERT_TRUE(shell.Init(host, std::move(window), cfg));

    std::vector<std::string> playMenu;
    for (const MenuDescriptor& menu : shell.GetShellLayout().menus)
        if (menu.title == "Play")
            for (const MenuItemDescriptor& item : menu.items)
                if (!item.separator) playMenu.push_back(item.commandId);
    EXPECT_EQ(playMenu, (std::vector<std::string>{"saga.command.world.play",
        "saga.command.world.play_single", "saga.command.world.play_server",
        "saga.command.world.range_all", "saga.command.world.range_50",
        "saga.command.world.range_150"}));

    // Single player is the default; the choice is shown as a tick.
    ASSERT_TRUE(host.GetCommandDispatcher().Dispatch("saga.command.world.play_server"));
    EXPECT_TRUE(windowRaw->commandChecked["saga.command.world.play_server"]);
    EXPECT_FALSE(windowRaw->commandChecked["saga.command.world.play_single"]);
    ASSERT_TRUE(host.GetCommandDispatcher().Dispatch("saga.command.world.play_single"));
    EXPECT_TRUE(windowRaw->commandChecked["saga.command.world.play_single"]);
    EXPECT_FALSE(windowRaw->commandChecked["saga.command.world.play_server"]);

    // A server Play sends every object until a range is picked; one is ticked.
    EXPECT_TRUE(windowRaw->commandChecked["saga.command.world.range_all"]);
    ASSERT_TRUE(host.GetCommandDispatcher().Dispatch("saga.command.world.range_50"));
    EXPECT_TRUE(windowRaw->commandChecked["saga.command.world.range_50"]);
    EXPECT_FALSE(windowRaw->commandChecked["saga.command.world.range_all"]);
    EXPECT_FALSE(windowRaw->commandChecked["saga.command.world.range_150"]);

    shell.Shutdown();
    host.Shutdown();
}

TEST(EditorCommandStateShellTest, NoProjectAndUndoRedoPresentationStayTruthful)
{
    EditorHost host;
    ASSERT_TRUE(host.Init(std::make_unique<MemoryEditorSettingsStore>()));

    auto window = std::make_unique<FakeMainWindow>();
    FakeMainWindow* windowRaw = window.get();
    EditorShell shell;
    EditorShellConfig cfg;
    cfg.registerDefaultPanels = false;
    cfg.showOnInit = false;
    ASSERT_TRUE(shell.Init(host, std::move(window), cfg));

    EXPECT_FALSE(windowRaw->commandEnabled["saga.command.file.save"]);
    EXPECT_FALSE(windowRaw->commandEnabled["saga.command.world.play"]);
    EXPECT_FALSE(windowRaw->commandEnabled["saga.command.world.stop"]);
    EXPECT_FALSE(windowRaw->commandEnabled["saga.command.edit.undo"]);
    EXPECT_FALSE(windowRaw->commandEnabled["saga.command.edit.redo"]);
    // Export Game lives in the File menu and needs an open project.
    EXPECT_FALSE(windowRaw->commandEnabled["saga.command.file.export_game"]);
    bool exportInFileMenu = false;
    for (const MenuDescriptor& menu : shell.GetShellLayout().menus)
        for (const MenuItemDescriptor& item : menu.items)
            exportInFileMenu = exportInFileMenu ||
                (menu.title == "File" && item.commandId == "saga.command.file.export_game");
    EXPECT_TRUE(exportInFileMenu);
    EXPECT_FALSE(host.GetCommandDispatcher().Dispatch("saga.command.file.export_game"));

    auto action = std::make_unique<RecordingAction>();
    RecordingAction* actionRaw = action.get();
    host.GetUndoRedoStack().Push(std::move(action));
    ASSERT_TRUE(actionRaw->value);
    ASSERT_TRUE(windowRaw->onWorkflowStatePoll);
    windowRaw->onWorkflowStatePoll();
    EXPECT_TRUE(windowRaw->commandEnabled["saga.command.edit.undo"]);
    EXPECT_FALSE(windowRaw->commandEnabled["saga.command.edit.redo"]);

    ASSERT_TRUE(host.GetCommandDispatcher().Dispatch("saga.command.edit.undo"));
    EXPECT_FALSE(actionRaw->value);
    windowRaw->onWorkflowStatePoll();
    EXPECT_FALSE(windowRaw->commandEnabled["saga.command.edit.undo"]);
    EXPECT_TRUE(windowRaw->commandEnabled["saga.command.edit.redo"]);

    ASSERT_TRUE(host.GetCommandDispatcher().Dispatch("saga.command.edit.redo"));
    EXPECT_TRUE(actionRaw->value);

    shell.Shutdown();
    host.Shutdown();
}

TEST(EditorAuthoringModeShellTest, WorkspaceOverlayIsPersonalPerModeAndResetIsScoped)
{
    auto settings = std::make_unique<MemoryEditorSettingsStore>();
    EditorHost host;
    ASSERT_TRUE(host.Init(std::move(settings)));

    auto window = std::make_unique<FakeMainWindow>();
    FakeMainWindow* windowRaw = window.get();
    EditorShell shell;
    EditorShellConfig cfg;
    cfg.registerDefaultPanels = false;
    cfg.showOnInit = false;
    ASSERT_TRUE(shell.Init(host, std::move(window), cfg));

    windowRaw->savedState = {0x12, 0xab};
    ASSERT_TRUE(host.GetCommandDispatcher().Dispatch(
        "saga.command.authoring.balanced"));

    windowRaw->savedState = {0x34};
    ASSERT_TRUE(host.GetCommandDispatcher().Dispatch(
        "saga.command.authoring.quick-production"));
    EXPECT_EQ(windowRaw->restoredState, (std::vector<uint8_t>{0x12, 0xab}));

    const int resetsBefore = windowRaw->resetLayoutCount;
    ASSERT_TRUE(host.GetCommandDispatcher().Dispatch(
        "saga.command.authoring.reset_layout"));
    EXPECT_GT(windowRaw->resetLayoutCount, resetsBefore);
    EXPECT_EQ(host.GetEditorWorkModeService().Active().id, "quick-production");
    EXPECT_TRUE(host.GetUserWorkspaceService().Effective().machinePlacementState.empty());
    ASSERT_TRUE(host.GetCommandDispatcher().Dispatch(
        "saga.command.authoring.balanced"));
    EXPECT_EQ(windowRaw->restoredState, (std::vector<uint8_t>{0x34}));

    shell.Shutdown();
    host.Shutdown();
}

TEST(EditorAuthoringModeShellTest, ToolbarFollowsModeAndPersonalChoice)
{
    EditorHost host;
    ASSERT_TRUE(host.Init(std::make_unique<MemoryEditorSettingsStore>()));
    auto window = std::make_unique<FakeMainWindow>();
    FakeMainWindow* windowRaw = window.get();
    EditorShell shell;
    EditorShellConfig cfg;
    cfg.registerDefaultPanels = false;
    cfg.showOnInit = false;
    ASSERT_TRUE(shell.Init(host, std::move(window), cfg));

    const auto commands = [windowRaw]
    {
        std::vector<std::string> ids;
        for (const auto& item : windowRaw->layout.mainToolbarItems)
            if (!item.separator) ids.push_back(item.commandId);
        return ids;
    };
    EXPECT_EQ(commands(), (std::vector<std::string>{
        "saga.command.world.play", "saga.command.world.stop",
        "saga.command.file.save", "saga.command.edit.undo",
        "saga.command.edit.redo", "saga.command.view.code_box",
        "saga.command.editor.customize"}))
        << "2D and 3D are chosen in the scene bar over the viewport";

    ASSERT_TRUE(host.GetCommandDispatcher().Dispatch(
        "saga.command.authoring.full-control"));
    EXPECT_EQ(commands().size(), 8u) << "Packages opens from the View menu, in its own window";
    EXPECT_EQ(commands().back(), "saga.command.editor.customize");

    ASSERT_TRUE(host.GetEditorPreferences().SetToolbarCommands("full-control",
        std::vector<std::string>{"saga.command.view.problems"}));
    EXPECT_EQ(commands(), (std::vector<std::string>{
        "saga.command.world.play", "saga.command.view.problems",
        "saga.command.editor.customize"}));
    EXPECT_EQ(shell.GetActiveToolbarCommands(), (std::vector<std::string>{
        "saga.command.world.play", "saga.command.view.problems"}));

    shell.Shutdown();
    host.Shutdown();
}

} // namespace

TEST(EditorAuthoringModeShellTest, NewSceneCommandsSitInTheFileMenuAndWaitForAProject)
{
    EditorHost host;
    ASSERT_TRUE(host.Init(std::make_unique<MemoryEditorSettingsStore>()));
    auto window = std::make_unique<FakeMainWindow>();
    FakeMainWindow* windowRaw = window.get();
    EditorShell shell;
    EditorShellConfig cfg;
    cfg.registerDefaultPanels = false;
    cfg.showOnInit = false;
    ASSERT_TRUE(shell.Init(host, std::move(window), cfg));

    std::vector<std::string> fileItems;
    for (const auto& menu : windowRaw->layout.menus)
        if (menu.title == "File")
            for (const auto& item : menu.items) fileItems.push_back(item.commandId);
    EXPECT_NE(std::find(fileItems.begin(), fileItems.end(), "saga.command.file.new_scene_2d"),
              fileItems.end());
    EXPECT_NE(std::find(fileItems.begin(), fileItems.end(), "saga.command.file.new_scene_3d"),
              fileItems.end());
    // Without a project the commands are grey, so asking for one does nothing.
    for (const char* id : {"saga.command.file.new_scene_2d", "saga.command.file.new_scene_3d"})
    {
        const auto* command = host.GetCommandRegistry().Find(id);
        ASSERT_NE(command, nullptr) << id;
        EXPECT_FALSE(command->enabled) << id;
        EXPECT_FALSE(host.GetCommandDispatcher().Dispatch(id)) << id;
    }

    shell.Shutdown();
    host.Shutdown();
}

TEST(EditorAuthoringModeShellTest, TwoDimensionalSceneSwitchWaitsForAProject)
{
    EditorHost host;
    ASSERT_TRUE(host.Init(std::make_unique<MemoryEditorSettingsStore>()));
    auto window = std::make_unique<FakeMainWindow>();
    FakeMainWindow* windowRaw = window.get();
    EditorShell shell;
    EditorShellConfig cfg;
    cfg.registerDefaultPanels = false;
    cfg.showOnInit = false;
    ASSERT_TRUE(shell.Init(host, std::move(window), cfg));

    bool inViewMenu = false;
    for (const auto& menu : windowRaw->layout.menus)
        for (const auto& item : menu.items)
            if (menu.title == "View" && item.commandId == "saga.command.scene.two_dimensional")
                inViewMenu = true;
    EXPECT_TRUE(inViewMenu);
    // Without a scene the switch is grey, so asking for it does nothing.
    const auto* command = host.GetCommandRegistry().Find("saga.command.scene.two_dimensional");
    ASSERT_NE(command, nullptr);
    EXPECT_FALSE(command->enabled);
    EXPECT_FALSE(host.GetCommandDispatcher().Dispatch("saga.command.scene.two_dimensional"));

    shell.Shutdown();
    host.Shutdown();
}
