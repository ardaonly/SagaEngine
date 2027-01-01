// SPDX-License-Identifier: MPL-2.0
/// @file EditorShellStudioTests.cpp
/// @brief Editor shell tests for the Studio layout and command states.

#include "SagaEditor/Commands/CommandDispatcher.h"
#include "EditorShellTestsSupport.h"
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
using namespace EditorShellTestsSupport;

namespace
{

using namespace SagaEditor;

class RecordingAction final : public IEditorAction
{
public:
    void Execute() override { value = true; }
    void Undo() override { value = false; }
    [[nodiscard]] std::string GetLabel() const override { return "Recording action"; }

    bool value = false;
};

// ─── EditorHost / EditorShell Runtime Switch ─────────────────────────────────

TEST(EditorStudioShellTest, TechnicalDetailsChangePresentationOnly)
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
        "saga.command.workspace.reset_layout"));
    auto& window = dynamic_cast<FakeMainWindow&>(shell.GetMainWindow());

    EXPECT_EQ(window.title, "Saga");
    EXPECT_EQ(window.status.rfind("Add parts from the Kit", 0), 0u)
        << "the status bar says how Saga Studio is used";
    // Retired layout switches must stay unavailable, even via a saved shortcut.
    for (const std::string id : LegacyLayout::Ids)
        EXPECT_FALSE(host.GetCommandDispatcher().Dispatch("saga.command.authoring." + id)) << id;
    EXPECT_FALSE(host.GetCommandDispatcher().Dispatch("saga.command.authoring.level1"));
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
    EXPECT_FALSE(lists(viewMenu(), "saga.command.view.console"))
        << "the engine's tools wait for technical details";
    EXPECT_FALSE(lists(viewMenu(), "saga.command.view.gpu_timings"));
    EXPECT_TRUE(lists(viewMenu(), "saga.command.view.problems"));
    EXPECT_TRUE(lists(viewMenu(), "saga.command.view.packages"));
    // Saga Studio gives the scene the room: the Code Box, Problems and
    // Assets wait under it until a behavior or the toolbar opens them.
    EXPECT_TRUE(window.visiblePanels["saga.panel.hierarchy"]);
    EXPECT_FALSE(window.visiblePanels["saga.panel.code_box"]);
    EXPECT_FALSE(window.visiblePanels["saga.panel.assetbrowser"]);
    EXPECT_FALSE(window.visiblePanels["saga.panel.problems"]);
    EXPECT_FALSE(window.visiblePanels["saga.panel.console"]);
    EXPECT_FALSE(window.visiblePanels["saga.panel.packages"]);
    ASSERT_FALSE(window.appliedLayouts.empty());
    EXPECT_EQ(window.appliedLayouts.back().groups.size(), 4u)
        << "Kit, Objects, Properties and the code under the scene";

    ASSERT_TRUE(host.GetEditorPreferences().SetTechnicalDetails(true));
    EXPECT_TRUE(lists(viewMenu(), "saga.command.view.console"));
    EXPECT_TRUE(lists(viewMenu(), "saga.command.view.gpu_timings"));
    EXPECT_FALSE(window.visiblePanels["saga.panel.console"])
        << "technical details offer the console, they do not open it";
    EXPECT_EQ(selectionBefore, &host.GetSelectionManager());
    EXPECT_EQ(commandRegistryBefore, &host.GetCommandRegistry());

    ASSERT_TRUE(host.GetEditorPreferences().SetTechnicalDetails(std::nullopt));
    EXPECT_FALSE(lists(viewMenu(), "saga.command.view.console"));

    shell.Shutdown();
    host.Shutdown();
}

TEST(EditorStudioShellTest, MountedWindowInitUsesInjectedWindowWithoutShowing)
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
        "saga.command.world.check", "saga.command.world.play_single", "saga.command.world.play_server",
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
    // So does Project Settings, just above it.
    EXPECT_FALSE(windowRaw->commandEnabled["saga.command.file.project_settings"]);
    bool settingsInFileMenu = false;
    for (const MenuDescriptor& menu : shell.GetShellLayout().menus)
        for (const MenuItemDescriptor& item : menu.items)
            settingsInFileMenu = settingsInFileMenu ||
                (menu.title == "File" && item.commandId == "saga.command.file.project_settings");
    EXPECT_TRUE(settingsInFileMenu);
    EXPECT_FALSE(host.GetCommandDispatcher().Dispatch("saga.command.file.project_settings"));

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

TEST(EditorStudioShellTest, ResetLayoutPutsSagaStudioBackAndForgetsThePlacement)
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
    ASSERT_TRUE(host.GetCommandDispatcher().Dispatch("saga.command.workspace.save"));
    EXPECT_EQ(host.GetUserWorkspaceService().Effective().machinePlacementState, "12ab");

    const int resetsBefore = windowRaw->resetLayoutCount;
    ASSERT_TRUE(host.GetCommandDispatcher().Dispatch(
        "saga.command.workspace.reset_layout"));
    EXPECT_GT(windowRaw->resetLayoutCount, resetsBefore);
    EXPECT_TRUE(host.GetUserWorkspaceService().Effective().machinePlacementState.empty());
    EXPECT_EQ(host.GetUserWorkspaceService().Effective().identity, "layout:studio");

    shell.Shutdown();
    host.Shutdown();
}

TEST(EditorStudioShellTest, ToolbarFollowsSagaStudioAndPersonalChoice)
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

    ASSERT_TRUE(host.GetEditorPreferences().SetToolbarCommands(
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

TEST(EditorStudioShellTest, NewSceneCommandsSitInTheFileMenuAndWaitForAProject)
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

TEST(EditorStudioShellTest, ScenesAreAdded2DOr3DAndNeverSwitched)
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

    // A scene is made 2D or 3D and stays so: there is no switch that shows
    // a 3D scene flat. File offers a new scene of either kind.
    EXPECT_EQ(host.GetCommandRegistry().Find("saga.command.scene.two_dimensional"), nullptr);
    bool new2D = false;
    bool new3D = false;
    for (const auto& menu : windowRaw->layout.menus)
        for (const auto& item : menu.items)
        {
            EXPECT_NE(item.commandId, "saga.command.scene.two_dimensional") << menu.title;
            new2D = new2D || (menu.title == "File" && item.commandId == "saga.command.file.new_scene_2d");
            new3D = new3D || (menu.title == "File" && item.commandId == "saga.command.file.new_scene_3d");
        }
    EXPECT_TRUE(new2D);
    EXPECT_TRUE(new3D);
    // Without a project there is nowhere to add a scene.
    for (const auto* id : {"saga.command.file.new_scene_2d", "saga.command.file.new_scene_3d"})
    {
        const auto* command = host.GetCommandRegistry().Find(id);
        ASSERT_NE(command, nullptr) << id;
        EXPECT_FALSE(command->enabled) << id;
    }

    shell.Shutdown();
    host.Shutdown();
}
