// SPDX-License-Identifier: MPL-2.0

#include "SagaEditor/SceneEditing/SceneObjectPresets.h"
#include "QtAuthoringPanelsTestSupport.h"
#include "SagaEditor/Commands/CommandDispatcher.h"
#include "SagaEditor/Commands/CommandRegistry.h"
#include "SagaEditor/Commands/UndoRedoStack.h"
#include "SagaEditor/Panels/HierarchyPanel.h"
#include "SagaEditor/Panels/InspectorPanel.h"
#include "SagaEditor/Panels/KitPanel.h"
#include "SagaEditorQt/Panels/KitCardDelegate.h"
#include "SagaEditor/Panels/LocalSessionPanel.h"
#include "SagaEngine/ECS/StandardComponents.h"
#include "SagaEngine/Replay/MultiplayerRecording.h"
#include "SagaEditor/Kit/KitItems.h"
#include "SagaEditor/Panels/CodeBoxPanel.h"
#include "SagaEditor/Panels/GpuTimingsPanel.h"
#include "SagaEditor/Panels/PackagesPanel.h"
#include "SagaEditor/Panels/PerformanceTransitionPanel.h"
#include "SagaEditor/Panels/ProblemsPanel.h"
#include "SagaEditor/Panels/AssetBrowserPanel.h"
#include "SagaEditor/Diagnostics/EditorDiagnosticsService.h"
#include "SagaEditor/Panels/WorldViewportPanel.h"
#include "SagaEditor/Gizmos/TransformGizmo.h"
#include "SagaEditor/Packages/PackageAuthoring.h"
#include "SagaEditor/SceneEditing/SceneDocumentTransaction.h"
#include "SagaEditor/SceneEditing/Tilemap.h"
#include "SagaEditor/SceneEditing/SceneSelectionIdentity.h"
#include "SagaEditor/Selection/SelectionManager.h"
#include "SagaEditor/Workspace/EditorDocumentWorkspace.h"
#include "SagaEditorQt/EditorStyle.h"
#include "SagaEditorQt/QtUIMainWindow.h"
#include "SagaEditorQt/CustomizeEditorDialog.h"
#include "SagaEditor/Shell/StudioLayout.h"
#include "SagaEditor/Workspaces/UserWorkspace.h"
#include "SagaEditor/Host/EditorHost.h"
#include "SagaEditor/Preferences/EditorPreferences.h"
#include "SagaEditor/Settings/MemoryEditorSettingsStore.h"
#include "SagaEditor/Shell/EditorShell.h"
#include "SagaEditor/Themes/ThemeRegistry.h"
#include "SagaEditor/Workspace/ProjectViewState.h"
#include "../Private/SagaEditorQt/Panels/ViewportBoxSelection.h"

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <QAbstractButton>
#include <QTimer>
#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QFocusEvent>
#include <QDockWidget>
#include <QDoubleSpinBox>
#include <QDialog>
#include <QGroupBox>
#include <QToolButton>
#include <QFrame>
#include <QMenuBar>
#include <QMenu>
#include <QCheckBox>
#include <QRadioButton>
#include <QGuiApplication>
#include <QLabel>
#include <QLineEdit>
#include <QMainWindow>
#include <QToolBar>
#include <QKeyEvent>
#include <QListWidget>
#include <QMouseEvent>
#include <QMimeData>
#include <QDropEvent>
#include <QElapsedTimer>
#include <QPointer>
#include <QTextDocument>
#include <QTextBlock>
#include <QTextLayout>
#include <QScrollArea>
#include <QSlider>
#include <QScrollBar>
#include <QFontMetrics>
#include <QPlainTextEdit>
#include <QTextCursor>
#include <QPushButton>
#include <QScreen>
#include <QStackedWidget>
#include <QTabBar>
#include <QTabWidget>
#include <QTreeWidget>
#include <QWindow>

#include <map>
#include <algorithm>
#include <set>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "../Private/SagaEditorQt/Panels/SelectionLayoutMenu.h"
using namespace QtAuthoringPanelsTestSupport;

namespace
{

TEST(QtSelectionLayoutTests, MenuRespectsSceneDimensionAndIndependentRootCount)
{
    using namespace SagaEditor;
    (void)Application();
    std::optional<GizmoLayoutAxis> chosenAxis;
    std::optional<LayoutOperation> chosenOperation;
    const auto choose = [&](GizmoLayoutAxis axis, LayoutOperation operation)
    {
        chosenAxis = axis;
        chosenOperation = operation;
    };
    QWidget owner;
    auto* flat = CreateSelectionLayoutMenu(&owner, QStringLiteral("Box"),
                                           SceneDimension::TwoD, 2, choose);
    ASSERT_EQ(flat->actions().size(), 3);
    auto* x = flat->actions().at(1)->menu();
    ASSERT_NE(x, nullptr);
    ASSERT_EQ(x->actions().size(), 7);
    EXPECT_TRUE(x->actions().at(1)->isEnabled());
    EXPECT_FALSE(x->actions().at(5)->isEnabled());
    EXPECT_FALSE(x->actions().at(6)->isEnabled());
    x->actions().at(2)->trigger();
    ASSERT_TRUE(chosenAxis && chosenOperation);
    EXPECT_EQ(*chosenAxis, GizmoLayoutAxis::X);
    EXPECT_EQ(std::get<GizmoAlignment>(*chosenOperation), GizmoAlignment::Center);

    auto* spatial = CreateSelectionLayoutMenu(&owner, QStringLiteral("Box"),
                                              SceneDimension::ThreeD, 3, choose);
    ASSERT_EQ(spatial->actions().size(), 4);
    auto* z = spatial->actions().at(3)->menu();
    ASSERT_NE(z, nullptr);
    ASSERT_EQ(z->actions().size(), 7);
    ASSERT_TRUE(z->actions().at(6)->isEnabled());
    z->actions().at(6)->trigger();
    EXPECT_EQ(*chosenAxis, GizmoLayoutAxis::Z);
    EXPECT_EQ(std::get<GizmoDistribution>(*chosenOperation), GizmoDistribution::EqualGaps);
}

} // namespace

TEST(QtAuthoringPanelsTests, HierarchySelectionDrivesCanonicalInspector)
{
    (void)Application();
    Fixture fixture;
    SagaEditor::SelectionManager selection;
    SagaEditor::UndoRedoStack journal;
    SagaEditor::HierarchyPanel hierarchy;
    hierarchy.SetDocumentWorkspace(&fixture.workspace);
    hierarchy.SetSelectionManager(&selection);
    hierarchy.OnInit();
    SagaEditor::InspectorPanel inspector;
    inspector.SetDocumentWorkspace(&fixture.workspace);
    inspector.SetSelectionManager(&selection);
    inspector.SetUndoRedoStack(&journal);
    inspector.OnInit();

    auto* tree = hierarchy.Widget()->findChild<QTreeWidget*>();
    ASSERT_NE(tree, nullptr);
    const auto doorItems = tree->findItems("Door", Qt::MatchExactly | Qt::MatchRecursive);
    ASSERT_EQ(doorItems.size(), 1);
    doorItems.front()->setSelected(true);
    QApplication::processEvents();
    EXPECT_EQ(selection.GetPrimary(), SagaEditor::SceneSelectionId("main", "door"));
    auto* inspectorWidget = inspector.Widget();
    EXPECT_FALSE(inspectorWidget->findChildren<QLineEdit*>().empty());
    hierarchy.OnShutdown(); inspector.OnShutdown();
}

TEST(QtAuthoringPanelsTests, ThePlayProblemStripSaysWhyAndTriesAgain)
{
    (void)Application();
    Fixture fixture;
    SagaEditor::WorldViewportPanel viewport;
    std::vector<std::string> ran;
    viewport.SetCommandRunner([&ran](const std::string& id) { ran.push_back(id); });
    viewport.SetDocumentWorkspace(&fixture.workspace);
    viewport.OnInit();
    auto* frame = viewport.DockWidget();
    auto* strip = frame->findChild<QFrame*>(QStringLiteral("SagaPlayProblem"));
    ASSERT_NE(strip, nullptr);
    EXPECT_FALSE(viewport.PlayProblemShown()) << "nothing to say before a Play";
    viewport.ShowPlayProblem("Mesh 'door.glb' is missing.", fixture.root / "no-such.log");
    EXPECT_TRUE(viewport.PlayProblemShown());
    EXPECT_EQ(frame->findChild<QLabel*>(QStringLiteral("SagaPlayProblemMessage"))->text(),
              QStringLiteral("Mesh 'door.glb' is missing."));
    EXPECT_FALSE(frame->findChild<QToolButton*>(QStringLiteral("SagaPlayProblemLog"))->isVisibleTo(frame))
        << "no log on disk, no button for it";
    frame->findChild<QToolButton*>(QStringLiteral("SagaPlayProblemTryAgain"))->click();
    EXPECT_EQ(ran, (std::vector<std::string>{"saga.command.world.play"}));
    EXPECT_FALSE(viewport.PlayProblemShown()) << "Try again clears it";
    viewport.OnShutdown();
}

TEST(QtAuthoringPanelsTests, PackagesPanelRendersVerifiedPermanentCatalogState)
{
    (void)Application();
    SagaEditor::PackageStateCatalog catalog;
    std::string diagnostic;
    ASSERT_TRUE(catalog.LoadInspection(R"({
      "schemaVersion":1,"status":"Passed","offline":true,
      "graphHash":"sha256:graph","generationId":"generation",
      "modules":[
        {"packageId":"challenge","version":"1","module":"core","enabled":true,
         "runtimeReadiness":"Ready","artifactKinds":["apiSurface"],
         "apiSurfaces":["challenge/core"],"blocksSurfaces":["challenge/core"],
         "capabilities":["Gameplay"],"license":"MPL-2.0",
         "trust":"TrustedEngineDistribution","origin":"built-in","offline":true},
        {"packageId":"challenge","version":"1","module":"instrumentation","enabled":false,
         "runtimeReadiness":"Ready","artifactKinds":["apiSurface"],
         "apiSurfaces":["challenge/instrumentation"],"blocksSurfaces":[],
         "capabilities":["DevelopmentDiagnostics"],"license":"MPL-2.0",
         "trust":"TrustedEngineDistribution","origin":"built-in","offline":true}
      ]})", diagnostic)) << diagnostic;
    SagaEditor::ProjectReadinessSession readiness;
    SagaEditor::PackageModuleWorkflow workflow(readiness, catalog);
    SagaEditor::PackagesPanel panel;
    panel.SetCatalog(&catalog);
    panel.SetReadiness(&readiness);
    panel.SetWorkflow(&workflow);
    panel.OnInit();
    EXPECT_EQ(panel.GetPanelId(), "saga.panel.packages");
    auto* tree = panel.Widget()->findChild<QTreeWidget*>(QStringLiteral("PackageModuleTable"));
    ASSERT_NE(tree, nullptr);
    ASSERT_EQ(tree->topLevelItemCount(), 2);
    EXPECT_EQ(tree->topLevelItem(0)->text(3), "Enabled");
    EXPECT_EQ(tree->topLevelItem(1)->text(2), "instrumentation");
    EXPECT_EQ(tree->topLevelItem(1)->text(3), "Available");
    tree->topLevelItem(1)->setSelected(true);
    QApplication::processEvents();
    const auto buttons = panel.Widget()->findChildren<QPushButton*>();
    const auto enable = std::find_if(buttons.begin(), buttons.end(),
        [](auto* button) { return button->text() == "Enable module…"; });
    ASSERT_NE(enable, buttons.end());
    EXPECT_TRUE((*enable)->isEnabled());
    readiness.SetMutating(true);
    panel.Refresh();
    EXPECT_FALSE((*enable)->isEnabled());
    panel.OnShutdown();
}

TEST(QtAuthoringPanelsTests, GpuTimingsPanelShowsEachPassAndTheFrame)
{
    (void)Application();
    const auto owned = SagaEditor::GpuTimingsPanel::Create();
    auto& panel = *owned;
    EXPECT_EQ(panel.GetPanelId(), "saga.panel.gpu_timings");
    EXPECT_EQ(panel.GetTitle(), "GPU Timings");
    auto* summary = panel.Widget()->findChild<QLabel*>("GpuTimingsSummary");
    auto* table = panel.Widget()->findChild<QTreeWidget*>("GpuTimingsTable");
    ASSERT_NE(summary, nullptr);
    ASSERT_NE(table, nullptr);
    EXPECT_EQ(panel.SummaryText(), "Open a scene in the viewport to measure GPU time.");

    SagaEditor::GpuTimingsSnapshot unsupported;
    panel.SetSource([&unsupported] { return unsupported; });
    EXPECT_EQ(panel.SummaryText(),
              "This GPU cannot time its own work, so there are no timings.");
    EXPECT_EQ(table->topLevelItemCount(), 0);

    SagaEditor::GpuTimingsSnapshot measured;
    measured.supported = true;
    measured.sampledFrames = 30;
    measured.frameMilliseconds = 4.0;
    measured.passes = {{"Shadow", 1.0}, {"Opaque", 2.0}, {"ToneMap", 0.5}};
    panel.SetSource([&measured] { return measured; });
    EXPECT_EQ(panel.SummaryText(), "Frame 4.00 ms over 30 frames");
    ASSERT_EQ(table->topLevelItemCount(), 3);
    EXPECT_EQ(table->topLevelItem(0)->text(0).toStdString(), "Shadow");
    EXPECT_EQ(table->topLevelItem(1)->text(1).toStdString(), "2.00 ms");
    EXPECT_EQ(table->topLevelItem(1)->text(2).toStdString(), "50%");

    measured.passes.pop_back();
    panel.Refresh();
    EXPECT_EQ(table->topLevelItemCount(), 2);
    EXPECT_EQ(panel.Shown().passes.size(), 2u);
    panel.OnShutdown();
}

TEST(QtAuthoringPanelsTests, PerformanceTransitionPanelExposesAnExplicitWorkflow)
{
    (void)Application();
    SagaEditor::PerformanceTransitionPanel panel;
    EXPECT_EQ(panel.GetPanelId(), "saga.panel.performance_transition");
    EXPECT_EQ(panel.GetTitle(), "Gameplay Performance");
    auto* widget = panel.Widget();
    ASSERT_NE(widget, nullptr);
    auto* validate = widget->findChild<QPushButton*>("ValidateBuildProfilesButton");
    auto* create = widget->findChild<QPushButton*>("CreateBenchmarkRunInputButton");
    auto* status = widget->findChild<QLabel*>("PerformanceTransitionStatus");
    auto* standalone = widget->findChild<QPushButton*>("BuildStandaloneButton");
    auto* cancel = widget->findChild<QPushButton*>("CancelStandaloneBuildButton");
    auto* output = widget->findChild<QLineEdit*>("StandaloneOutputDirectory");
    ASSERT_NE(validate, nullptr);
    ASSERT_NE(create, nullptr);
    ASSERT_NE(status, nullptr);
    ASSERT_NE(standalone, nullptr);
    ASSERT_NE(cancel, nullptr);
    ASSERT_NE(output, nullptr);
    validate->click();
    EXPECT_EQ(status->text(), QStringLiteral("No project is open."));
}

TEST(QtAuthoringPanelsTests, RecoveryButtonsForwardExplicitDocumentGestures)
{
    (void)Application();
    Fixture fixture;
    ASSERT_TRUE(fixture.workspace.Scripts().front()->ReplaceText(
        "public class RecoveredDoor {}\n"));
    const auto journal = fixture.workspace.Scripts().front()->Snapshot().recoveryReference;
    ASSERT_TRUE(fs::is_regular_file(journal));
    fixture.workspace.Close();
    ASSERT_TRUE(fixture.workspace.OpenProject(fixture.root / "Project.sagaproj"));
    ASSERT_EQ(fixture.workspace.Scripts().front()->Recovery().status,
        SagaEditor::DocumentRecoveryStatus::Recoverable);

    auto findButton = [](QWidget* widget, const QString& label)
    {
        for (auto* button : widget->findChildren<QPushButton*>())
            if (button->text() == label) return button;
        return static_cast<QPushButton*>(nullptr);
    };
    {
        SagaEditor::CodeBoxPanel panel;
        panel.SetDocumentWorkspace(&fixture.workspace);
        panel.OnInit();
        auto* widget = panel.Widget();
        auto* recover = findButton(widget, QStringLiteral("Recover"));
        ASSERT_NE(recover, nullptr);
        EXPECT_FALSE(recover->isHidden());
        recover->click();
        QApplication::processEvents();
        EXPECT_TRUE(fixture.workspace.Scripts().front()->Snapshot().dirty);
        EXPECT_EQ(fixture.workspace.Scripts().front()->Text(),
            "public class RecoveredDoor {}\n");
        panel.OnShutdown();
    }

    fixture.workspace.Close();
    ASSERT_TRUE(fixture.workspace.OpenProject(fixture.root / "Project.sagaproj"));
    {
        SagaEditor::CodeBoxPanel panel;
        panel.SetDocumentWorkspace(&fixture.workspace);
        panel.OnInit();
        auto* widget = panel.Widget();
        auto* discard = findButton(widget, QStringLiteral("Discard recovery"));
        ASSERT_NE(discard, nullptr);
        EXPECT_FALSE(discard->isHidden());
        discard->click();
        QApplication::processEvents();
        EXPECT_FALSE(fs::exists(journal));
        EXPECT_EQ(fixture.workspace.Scripts().front()->Recovery().status,
            SagaEditor::DocumentRecoveryStatus::None);
        panel.OnShutdown();
    }
}

TEST(QtAuthoringPanelsTests, StudioStacksThePropertiesUnderTheObjects)
{
    (void)Application();
    QMainWindow owner;
    owner.resize(1440, 860);
    auto* stack = new QStackedWidget(&owner);
    owner.setCentralWidget(stack);
    SagaEditor::QtUIMainWindow window(owner, *stack);
    window.DockPanel(new QLabel(QStringLiteral("Scene")), "saga.panel.viewport", "Scene", SagaEditor::UIDockArea::Center);
    window.DockPanel(new QLabel(QStringLiteral("Kit")), "saga.panel.kit", "Kit", SagaEditor::UIDockArea::Left);
    window.DockPanel(new QLabel(QStringLiteral("Objects")), "saga.panel.hierarchy", "Objects", SagaEditor::UIDockArea::Left);
    window.DockPanel(new QLabel(QStringLiteral("Properties")), "saga.panel.inspector", "Properties", SagaEditor::UIDockArea::Right);
    window.DockPanel(new QLabel(QStringLiteral("Code")), "saga.panel.code_box", "Code Box", SagaEditor::UIDockArea::Bottom);
    window.ApplyStudioLayout(SagaEditor::SagaStudioLayout().docks);
    owner.show();
    for (int i = 0; i < 4; ++i) QApplication::processEvents();

    const auto dock = [&owner](const char* id) { return owner.findChild<QDockWidget*>(QString::fromLatin1(id)); };
    auto* kit = dock("saga.panel.kit");
    auto* objects = dock("saga.panel.hierarchy");
    auto* properties = dock("saga.panel.inspector");
    ASSERT_TRUE(kit && objects && properties);
    EXPECT_EQ(owner.dockWidgetArea(kit), Qt::LeftDockWidgetArea);
    EXPECT_EQ(owner.dockWidgetArea(objects), Qt::RightDockWidgetArea);
    EXPECT_EQ(owner.dockWidgetArea(properties), Qt::RightDockWidgetArea);
    EXPECT_FALSE(owner.tabifiedDockWidgets(objects).contains(properties)) << "both are in view at once";
    EXPECT_LT(objects->geometry().top(), properties->geometry().top()) << "the properties sit under the objects";
    EXPECT_EQ(objects->geometry().left(), properties->geometry().left());
    EXPECT_EQ(owner.dockWidgetArea(dock("saga.panel.code_box")), Qt::BottomDockWidgetArea);
}

TEST(QtAuthoringPanelsTests, StudioOpensAsOneEditorAndTechnicalDetailsAddTheCodeTools)
{
    (void)Application();
    SagaEditor::EditorHost host;
    ASSERT_TRUE(host.Init(std::make_unique<SagaEditor::MemoryEditorSettingsStore>()));
    QMainWindow owner;
    owner.resize(1280, 800);
    auto* stack = new QStackedWidget(&owner);
    owner.setCentralWidget(stack);
    SagaEditor::EditorShell shell;
    SagaEditor::EditorShellConfig config;
    config.showOnInit = false;
    ASSERT_TRUE(shell.Init(host, std::make_unique<SagaEditor::QtUIMainWindow>(owner, *stack), config));
    owner.show();
    QApplication::processEvents();

    // Saga Studio is one editor: how deep a behavior goes is chosen per
    // behavior, so the header has no mode switch.
    EXPECT_EQ(host.GetUserWorkspaceService().Effective().layoutId, "studio") << "the editor opens as Saga Studio";
    // One header row, as in the design: the menus move into it, Saved is a
    // state, and the arrow beside Play holds the other ways to play.
    EXPECT_FALSE(owner.menuBar()->isVisible()) << "the menus sit in the header row";
    EXPECT_NE(owner.findChild<QMenuBar*>(QStringLiteral("SagaHeaderMenus")), nullptr);
    EXPECT_NE(owner.findChild<QToolButton*>(QStringLiteral("SagaProjectButton")), nullptr);
    auto* saveState = owner.findChild<QToolButton*>(QStringLiteral("SagaSaveState"));
    ASSERT_NE(saveState, nullptr);
    EXPECT_EQ(saveState->text(), QStringLiteral("Saved"));
    auto* playOptions = owner.findChild<QToolButton*>(QStringLiteral("SagaPlayOptions"));
    ASSERT_NE(playOptions, nullptr);
    ASSERT_NE(playOptions->menu(), nullptr);
    QStringList ways;
    for (QAction* action : playOptions->menu()->actions())
        ways << action->text();
    EXPECT_TRUE(ways.contains(QStringLiteral("Server + 2 Players"))) << ways.join(", ").toStdString();
    // The scene bar sits over the scene and opens on Select.
    auto* sceneBar = owner.findChild<QFrame*>(QStringLiteral("SagaSceneToolbar"));
    ASSERT_NE(sceneBar, nullptr) << "the scene has its own bar";
    auto* selectTool = sceneBar->findChild<QToolButton*>(QStringLiteral("SagaSceneSelect"));
    ASSERT_NE(selectTool, nullptr);
    EXPECT_TRUE(selectTool->isChecked());
    EXPECT_NE(sceneBar->findChild<QLabel*>(QStringLiteral("SagaSceneDimension")), nullptr)
        << "the scene bar says whether the scene is 2D or 3D";
    EXPECT_EQ(sceneBar->findChild<QToolButton*>(QStringLiteral("SagaSceneDimension")), nullptr)
        << "a scene is not switched between 2D and 3D";
    // The status bar says what the editor is doing and which key plays.
    auto* statusState = owner.findChild<QLabel*>(QStringLiteral("SagaStatusState"));
    ASSERT_NE(statusState, nullptr);
    EXPECT_EQ(statusState->text(), QStringLiteral("Ready"));
    // Restart sits beside Play and shows only while the game runs.
    auto* restart = owner.findChild<QToolButton*>(QStringLiteral("SagaRestartButton"));
    ASSERT_NE(restart, nullptr);
    EXPECT_FALSE(restart->isVisible());
    auto* objectsDock = owner.findChild<QDockWidget*>(QStringLiteral("saga.panel.hierarchy"));
    auto* kitDock = owner.findChild<QDockWidget*>(QStringLiteral("saga.panel.kit"));
    ASSERT_NE(objectsDock, nullptr);
    ASSERT_NE(kitDock, nullptr);
    auto* objectTree = objectsDock->findChild<QTreeWidget*>(QStringLiteral("SagaHierarchyTree"));
    ASSERT_NE(objectTree, nullptr);
    EXPECT_EQ(owner.dockWidgetArea(kitDock), Qt::LeftDockWidgetArea)
        << "the Kit is always open on the left";
    EXPECT_TRUE(kitDock->isVisible());
    auto* kitTabs = kitDock->findChild<QTabBar*>(QStringLiteral("SagaKitSections"));
    ASSERT_NE(kitTabs, nullptr);
    EXPECT_NE(kitTabs->tabText(0), QStringLiteral("Objects")) << "the objects have their own panel";
    auto* propertiesDock = owner.findChild<QDockWidget*>(QStringLiteral("saga.panel.inspector"));
    ASSERT_NE(propertiesDock, nullptr);
    EXPECT_EQ(owner.dockWidgetArea(objectsDock), Qt::RightDockWidgetArea) << "the objects sit on the right";
    EXPECT_EQ(owner.dockWidgetArea(propertiesDock), Qt::RightDockWidgetArea);
    EXPECT_TRUE(objectsDock->isVisible());
    EXPECT_TRUE(propertiesDock->isVisible());
    EXPECT_LT(objectsDock->geometry().top(), propertiesDock->geometry().top())
        << "the properties are stacked under the objects";
    EXPECT_FALSE(owner.tabifiedDockWidgets(objectsDock).contains(propertiesDock))
        << "both are in view at once";
    EXPECT_TRUE(objectTree->isVisibleTo(objectsDock));
    auto* closedCode = owner.findChild<QDockWidget*>(QStringLiteral("saga.panel.code_box"));
    ASSERT_NE(closedCode, nullptr);
    EXPECT_FALSE(closedCode->isVisible()) << "the scene has the room until a behavior is opened";

    // Technical details bring the code tools along without moving a panel.
    ASSERT_TRUE(host.GetEditorPreferences().SetTechnicalDetails(true));
    QApplication::processEvents();
    auto* codeDock = closedCode;
    EXPECT_FALSE(codeDock->isVisible()) << "technical details change what shows, not where panels sit";
    EXPECT_EQ(owner.dockWidgetArea(codeDock), Qt::BottomDockWidgetArea);
    EXPECT_EQ(owner.dockWidgetArea(objectsDock), Qt::RightDockWidgetArea) << "the objects stay on the right";
    auto* tabs = codeDock->findChild<QTabWidget*>();
    ASSERT_NE(tabs, nullptr);
    ASSERT_EQ(tabs->count(), 3);
    EXPECT_EQ(tabs->tabText(tabs->currentIndex()), QStringLiteral("Blocks"))
        << "the Code Box still starts on the blocks";
    auto* save = codeDock->findChild<QPushButton*>(QStringLiteral("CodeBoxSaveButton"));
    ASSERT_NE(save, nullptr);
    EXPECT_TRUE(save->isVisibleTo(codeDock)) << "technical details put Save on the strip";
    EXPECT_NE(codeDock->findChild<QAction*>(QStringLiteral("CodeBoxDefinitionAction")), nullptr)
        << "code navigation lives in the right-click menu and F12";
    auto* technicalTools = codeDock->findChild<QWidget*>(QStringLiteral("CodeBoxTechnicalTools"));
    ASSERT_NE(technicalTools, nullptr);
    EXPECT_TRUE(technicalTools->isVisibleTo(codeDock)) << "technical details keep the code tools on the strip";
    EXPECT_FALSE(tabs->tabBar()->isVisibleTo(codeDock)) << "the strip's view switch replaces the page tabs";
    auto* codeButton = codeDock->findChild<QToolButton*>(QStringLiteral("CodeBoxView.code"));
    auto* splitButton = codeDock->findChild<QToolButton*>(QStringLiteral("CodeBoxView.split"));
    ASSERT_NE(codeButton, nullptr);
    ASSERT_NE(splitButton, nullptr);
    EXPECT_TRUE(splitButton->isVisibleTo(codeDock)) << "technical details offer Split";
    codeButton->click();
    EXPECT_EQ(tabs->tabText(tabs->currentIndex()), QStringLiteral("C#"));
    EXPECT_TRUE(codeButton->isChecked());
    splitButton->click();
    EXPECT_EQ(tabs->tabText(tabs->currentIndex()), QStringLiteral("Blocks")) << "Split shows the blocks";
    EXPECT_TRUE(splitButton->isChecked());
    auto* more = codeDock->findChild<QToolButton*>(QStringLiteral("CodeBoxMoreButton"));
    ASSERT_NE(more, nullptr);
    ASSERT_NE(more->menu(), nullptr);
    EXPECT_TRUE(more->menu()->actions().contains(
        codeDock->findChild<QAction*>(QStringLiteral("CodeBoxAnalyzeAction"))));
    for (const char* tool : {"saga.panel.packages", "saga.panel.performance_transition"})
        if (auto* dock = owner.findChild<QDockWidget*>(QString::fromLatin1(tool)))
        {
            EXPECT_FALSE(dock->isVisible()) << tool << " stays closed until asked for";
            EXPECT_TRUE(dock->isFloating()) << tool << " opens in its own window";
        }
    EXPECT_TRUE(objectTree->isVisibleTo(objectsDock));
    EXPECT_FALSE(objectsDock->findChild<QListWidget*>(QStringLiteral("SagaHierarchyCards"))->isVisibleTo(objectsDock));
    EXPECT_NE(owner.findChild<QToolButton*>(QStringLiteral("SagaHierarchyAddButton")), nullptr);

    {
        SagaEditor::CustomizeEditorDialog dialog(host, &owner);
        dialog.ShowPage(QStringLiteral("code"));
        auto* details = dialog.findChild<QCheckBox*>(QStringLiteral("SagaCustomizeTechnicalDetails"));
        ASSERT_NE(details, nullptr);
        EXPECT_TRUE(details->isChecked()) << "the switch shows technical details are on";
        auto* networkCost = dialog.findChild<QComboBox*>(QStringLiteral("SagaCustomizeNetworkCost"));
        ASSERT_NE(networkCost, nullptr);
        EXPECT_EQ(networkCost->currentData().toString(), QStringLiteral("always"))
            << "technical details show what every object sends in Play";
        networkCost->setCurrentIndex(networkCost->findData(QStringLiteral("expensive")));
        EXPECT_EQ(host.GetEditorPreferences().Effective(SagaEditor::SagaStudioLayout()).networkCost, "expensive");
        auto* blocksView = dialog.findChild<QRadioButton*>(QStringLiteral("SagaCustomizeCodeBoxView.blocks"));
        ASSERT_NE(blocksView, nullptr);
        EXPECT_TRUE(blocksView->isChecked()) << "Saga Studio starts on the blocks";
        auto* codeView = dialog.findChild<QRadioButton*>(QStringLiteral("SagaCustomizeCodeBoxView.code"));
        ASSERT_NE(codeView, nullptr);
        codeView->click();
        QApplication::processEvents();
        EXPECT_EQ(host.GetEditorPreferences().Effective(SagaEditor::SagaStudioLayout()).codeBoxView, "code")
            << "the personal choice is kept";
        EXPECT_EQ(tabs->tabText(tabs->currentIndex()), QStringLiteral("C#"));
        auto* highBlocks = dialog.findChild<QRadioButton*>(QStringLiteral("SagaCustomizeBlockDepth.high"));
        ASSERT_NE(highBlocks, nullptr);
        EXPECT_TRUE(highBlocks->isChecked()) << "Saga Studio starts on high blocks";
        dialog.findChild<QRadioButton*>(QStringLiteral("SagaCustomizeBlockDepth.low"))->click();
        QApplication::processEvents();
        EXPECT_EQ(host.GetEditorPreferences().Effective(SagaEditor::SagaStudioLayout()).blockDepth, "low");
        EXPECT_TRUE(codeDock->findChild<QToolButton*>(QStringLiteral("CodeBoxLevel.low"))->isChecked());
        EXPECT_EQ(dialog.findChild<QWidget*>(QStringLiteral("SagaCustomizeEditorPage.layouts")), nullptr)
            << "there are no saved layouts to manage";
        EXPECT_EQ(dialog.findChild<QWidget*>(QStringLiteral("SagaCustomizeEditorPage.modes")), nullptr)
            << "there are no work modes to choose";
        EXPECT_NE(dialog.findChild<QComboBox*>(QStringLiteral("SagaCustomizeTextSize")), nullptr);
        auto* look = dialog.findChild<QComboBox*>(QStringLiteral("SagaCustomizeBlockLook"));
        ASSERT_NE(look, nullptr) << "the block look is chosen with the rest of the appearance";
        look->setCurrentIndex(look->findData(QStringLiteral("puzzle")));
        QApplication::processEvents();
        auto* canvasLook = codeDock->findChild<QComboBox*>(QStringLiteral("SagaBlocksTheme"));
        ASSERT_NE(canvasLook, nullptr);
        EXPECT_FALSE(canvasLook->isVisibleTo(codeDock)) << "no look chooser over the blocks";
        EXPECT_EQ(canvasLook->currentIndex(), 2) << "the Code Box draws the chosen look";
        auto* valuePanel = dialog.findChild<QCheckBox*>(QStringLiteral("SagaCustomizeBlockValuePanel"));
        ASSERT_NE(valuePanel, nullptr) << "the dial and slider for measures can be turned off";
        EXPECT_TRUE(valuePanel->isChecked());
        valuePanel->click();
        EXPECT_FALSE(host.GetEditorPreferences().BlockValuePanel());
        valuePanel->click();
        EXPECT_TRUE(host.GetEditorPreferences().BlockValuePanel());
        details->click();
        QApplication::processEvents();
        EXPECT_FALSE(host.GetEditorPreferences().Effective(SagaEditor::SagaStudioLayout()).technicalDetails)
            << "the switch turns technical details off again";
    }

    EXPECT_FALSE(save->isVisibleTo(codeDock)) << "Saga Studio saves without a Save button";
    EXPECT_FALSE(technicalTools->isVisibleTo(codeDock)) << "the code tools wait under the more menu";
    ASSERT_TRUE(host.GetEditorPreferences().SetCodeBoxView("blocks"));
    QApplication::processEvents();
    EXPECT_TRUE(tabs->isTabVisible(0)) << "blocks first keeps their C# one switch away";
    EXPECT_FALSE(splitButton->isVisibleTo(codeDock)) << "blocks first has Blocks and C# only";

    shell.Shutdown();
    host.Shutdown();
}

TEST(QtAuthoringPanelsTests, ProblemsSayWhatIsWrongWithoutEngineCodes)
{
    using SagaEditor::DescribeProblemRow;
    using SagaEditor::EditorDiagnostic;
    using SagaEditor::EditorDiagnosticSeverity;

    EditorDiagnostic packages;
    packages.severity = EditorDiagnosticSeverity::Error;
    packages.source = "editor.packages";
    packages.code = "editor.packages.generation-refresh-failed";
    packages.message =
        "Script.Analysis.PackageVerifyFailed: Error Package.Generation.CurrentMissing: "
        "Selected package generation current.json is missing. [/home/me/Game/Build/current.json]\n"
        "Error Package.Lock.GraphMismatch: Locked package graph does not match.";
    const auto packageRow = DescribeProblemRow(packages);
    EXPECT_EQ(packageRow.part, "Packages");
    EXPECT_EQ(packageRow.message, "Selected package generation current.json is missing.");
    EXPECT_TRUE(packageRow.place.empty());
    // Nothing the tool wrote is lost: the tooltip keeps all of it.
    EXPECT_NE(packageRow.details.find("Package.Lock.GraphMismatch"), std::string::npos);
    EXPECT_NE(packageRow.details.find("Code: editor.packages.generation-refresh-failed"),
              std::string::npos);

    EditorDiagnostic code;
    code.severity = EditorDiagnosticSeverity::Error;
    code.source = "editor.language-service";
    code.code = "CS0246";
    code.message = "CS0246: The type or namespace name 'Door' could not be found";
    code.location.resource = "/home/me/Game/Scripts/DoorController.cs";
    code.location.line = 12;
    code.location.column = 5;
    const auto codeRow = DescribeProblemRow(code);
    EXPECT_EQ(codeRow.part, "Code");
    EXPECT_EQ(codeRow.message, "The type or namespace name 'Door' could not be found");
    EXPECT_EQ(codeRow.place, "DoorController.cs line 12");
    EXPECT_NE(codeRow.details.find("/home/me/Game/Scripts/DoorController.cs:12:5"),
              std::string::npos);

    code.location.resource = "script:Scripts/DoorController.cs";
    EXPECT_EQ(DescribeProblemRow(code).place, "DoorController.cs line 12");
    code.location.resource = "C:/Game/Scripts/DoorController.cs";
    EXPECT_EQ(DescribeProblemRow(code).place, "DoorController.cs line 12");
    code.location.resource = "/home/me/Game/Scripts/DoorController.cs";

    // Ordinary words before a colon stay; only codes are taken off.
    EditorDiagnostic note;
    note.source = "asset-import";
    note.message = "Note: the texture is larger than 4096 pixels.";
    EXPECT_EQ(DescribeProblemRow(note).message, note.message);
    EXPECT_EQ(DescribeProblemRow(note).part, "Assets");

    SagaEditor::ProblemsPanel panel;
    panel.SetDiagnostics({packages, code});
    auto* tree = panel.Widget()->findChild<QTreeWidget*>(QStringLiteral("SagaProblemsList"));
    ASSERT_NE(tree, nullptr);
    ASSERT_EQ(tree->topLevelItemCount(), 2);
    EXPECT_EQ(tree->headerItem()->text(1), QStringLiteral("Problem"));
    EXPECT_EQ(tree->topLevelItem(1)->text(1),
              QStringLiteral("The type or namespace name 'Door' could not be found"));
    EXPECT_EQ(tree->topLevelItem(1)->text(3), QStringLiteral("DoorController.cs line 12"));
    auto* summary = panel.Widget()->findChild<QLabel*>();
    ASSERT_NE(summary, nullptr);
    EXPECT_EQ(summary->text(), QStringLiteral("2 errors"));

    // The code column comes with technical details.
    EXPECT_TRUE(tree->isColumnHidden(4));
    panel.SetTechnicalDetails(true);
    EXPECT_FALSE(tree->isColumnHidden(4));
    EXPECT_EQ(tree->topLevelItem(1)->text(4), QStringLiteral("CS0246"));
    panel.SetTechnicalDetails(false);
    EXPECT_TRUE(tree->isColumnHidden(4));

    panel.SetDiagnostics({});
    EXPECT_EQ(summary->text(), QStringLiteral("No problems"));
}

TEST(QtAuthoringPanelsTests, TechnicalDetailsSplitProblemsIntoRunAndCodeChecks)
{
    (void)Application();
    using SagaEditor::EditorDiagnostic;
    EditorDiagnostic startup;
    startup.severity = SagaEditor::EditorDiagnosticSeverity::Error;
    startup.source = "play";
    startup.code = "Play.Runtime.StartupFailure";
    startup.message = "The game could not start. SagaRuntime exited before it was ready.";
    EditorDiagnostic packages;
    packages.severity = SagaEditor::EditorDiagnosticSeverity::Error;
    packages.source = "editor.packages";
    packages.code = "Package.Lock.GraphMismatch";
    packages.message = "The package list changed.";
    EditorDiagnostic compile;
    compile.severity = SagaEditor::EditorDiagnosticSeverity::Error;
    compile.source = "play";
    compile.code = "CS0103";
    compile.message = "The name 'spead' does not exist in the current context";
    compile.location.resource = "Scripts/OpeningDoor.cs";
    compile.location.line = 19;
    EXPECT_EQ(SagaEditor::GroupOfProblem(startup), SagaEditor::ProblemGroup::Run);
    EXPECT_EQ(SagaEditor::GroupOfProblem(packages), SagaEditor::ProblemGroup::Other);
    EXPECT_EQ(SagaEditor::GroupOfProblem(compile), SagaEditor::ProblemGroup::CodeChecks)
        << "a C# error found by Play is still a problem in the code";

    SagaEditor::ProblemCounts counts;
    counts.run = 1;
    EXPECT_EQ(SagaEditor::ProblemSummary(counts, true), "Code checks passed \xC2\xB7 1 run error");
    EXPECT_EQ(SagaEditor::ProblemSummary(counts, false), "1 run error") << "no pass before the code was read";
    counts = {};
    counts.codeChecks = 2;
    EXPECT_EQ(SagaEditor::ProblemSummary(counts, true), "2 code problems");
    EXPECT_EQ(SagaEditor::ProblemSummary({}, false), "");

    SagaEditor::ProblemsPanel panel;
    int retried = 0;
    panel.SetRetry([&retried] { ++retried; });
    panel.SetDiagnostics({packages, startup});
    auto* widget = panel.Widget();
    auto* tree = widget->findChild<QTreeWidget*>(QStringLiteral("SagaProblemsList"));
    auto* groups = widget->findChild<QWidget*>(QStringLiteral("SagaProblemsGroups"));
    auto* run = widget->findChild<QToolButton*>(QStringLiteral("SagaProblemsRunTab"));
    auto* code = widget->findChild<QToolButton*>(QStringLiteral("SagaProblemsCodeTab"));
    auto* other = widget->findChild<QToolButton*>(QStringLiteral("SagaProblemsOtherTab"));
    auto* card = widget->findChild<QWidget*>(QStringLiteral("SagaProblemsRunCard"));
    auto* heading = widget->findChild<QLabel*>(QStringLiteral("SagaProblemsRunHeading"));
    auto* note = widget->findChild<QLabel*>(QStringLiteral("SagaProblemsRunNote"));
    auto* retry = widget->findChild<QToolButton*>(QStringLiteral("SagaProblemsRetry"));
    auto* log = widget->findChild<QToolButton*>(QStringLiteral("SagaProblemsOpenLog"));
    ASSERT_TRUE(tree && groups && run && code && other && card && heading && note && retry && log);
    EXPECT_TRUE(groups->isHidden()) << "Saga Studio keeps one list";
    EXPECT_TRUE(card->isHidden());
    EXPECT_FALSE(tree->topLevelItem(0)->isHidden());

    panel.SetTechnicalDetails(true);
    EXPECT_FALSE(groups->isHidden());
    EXPECT_EQ(run->text(), QStringLiteral("Run  1"));
    EXPECT_EQ(code->text(), QStringLiteral("Code checks  0"));
    EXPECT_FALSE(other->isHidden());
    EXPECT_TRUE(run->isChecked()) << "a run failure comes forward";
    EXPECT_FALSE(card->isHidden());
    EXPECT_EQ(heading->text(), QStringLiteral("Game did not start"));
    EXPECT_FALSE(note->isHidden()) << "no code problem is listed against it";
    EXPECT_TRUE(log->isHidden()) << "no log on disk";
    EXPECT_TRUE(tree->topLevelItem(0)->isHidden()) << "the package problem is under Other";
    EXPECT_FALSE(tree->topLevelItem(1)->isHidden());
    retry->click();
    EXPECT_EQ(retried, 1);

    const auto logPath = fs::temp_directory_path() / "saga-problems-run.log";
    { std::ofstream file(logPath); file << "log"; }
    panel.SetRunLog(logPath);
    EXPECT_FALSE(log->isHidden());
    fs::remove(logPath);

    code->click();
    EXPECT_TRUE(card->isHidden());
    EXPECT_TRUE(tree->topLevelItem(0)->isHidden());
    EXPECT_TRUE(tree->topLevelItem(1)->isHidden());
    // The creator's tab stays when the list changes; a new failure brings Run back.
    panel.SetDiagnostics({packages, startup, compile});
    EXPECT_TRUE(code->isChecked());
    EXPECT_FALSE(tree->topLevelItem(2)->isHidden());
    panel.ShowRun();
    EXPECT_TRUE(run->isChecked());
    EXPECT_FALSE(card->isHidden());
    EXPECT_TRUE(note->isHidden()) << "a code problem is listed, so the note does not blame the start";

    panel.SetTechnicalDetails(false);
    EXPECT_TRUE(groups->isHidden());
    EXPECT_TRUE(card->isHidden());
    for (int row = 0; row < tree->topLevelItemCount(); ++row) EXPECT_FALSE(tree->topLevelItem(row)->isHidden());
}

TEST(QtAuthoringPanelsTests, ProjectPanelListsTheProjectsFilesAndOpensThem)
{
    (void)Application();
    Fixture fixture;
    Write(fixture.root / "Assets/Models/crate.glb", "glb");
    Write(fixture.root / "Assets/door.png", "png");
    SagaEditor::AssetBrowserPanel panel;
    std::string openedScene;
    SagaEditor::CSharpSourceDocument* openedScript = nullptr;
    int openedPackages = 0;
    panel.SetOpenSceneHandler([&](const std::string& scene) { openedScene = scene; });
    panel.SetOpenScriptHandler([&](SagaEditor::CSharpSourceDocument& script) { openedScript = &script; });
    panel.SetOpenPackagesHandler([&] { ++openedPackages; });
    panel.SetDocumentWorkspace(&fixture.workspace);
    panel.OnInit();
    EXPECT_EQ(panel.GetTitle(), "Project");
    auto* tree = panel.Widget()->findChild<QTreeWidget*>("SagaProjectTree");
    auto* search = panel.Widget()->findChild<QLineEdit*>("SagaProjectSearch");
    ASSERT_TRUE(tree && search);
    QStringList top;
    for (int index = 0; index < tree->topLevelItemCount(); ++index) top << tree->topLevelItem(index)->text(0);
    EXPECT_EQ(top, (QStringList{"Scenes", "Scripts", "Assets", "Packages", "Project.sagaproj"}));
    auto* scenes = tree->topLevelItem(0);
    ASSERT_EQ(scenes->childCount(), 1);
    EXPECT_EQ(scenes->child(0)->text(0), QStringLiteral("Main"));
    EXPECT_TRUE(scenes->child(0)->font(0).bold() || scenes->child(0)->font(0).weight() >= QFont::DemiBold)
        << "the open scene stands out";
    auto* scripts = tree->topLevelItem(1);
    ASSERT_EQ(scripts->childCount(), 1);
    EXPECT_EQ(scripts->child(0)->text(0), QStringLiteral("Door.cs"));
    auto* assets = tree->topLevelItem(2);
    EXPECT_FALSE(assets->isExpanded()) << "Assets starts closed";
    ASSERT_EQ(assets->childCount(), 2);
    EXPECT_EQ(assets->child(0)->text(0), QStringLiteral("Models"));
    EXPECT_EQ(assets->child(0)->child(0)->text(0), QStringLiteral("crate.glb"));
    EXPECT_EQ(assets->child(1)->text(0), QStringLiteral("door.png"));

    Q_EMIT tree->itemActivated(scenes->child(0), 0);
    EXPECT_EQ(openedScene, "main");
    Q_EMIT tree->itemActivated(scripts->child(0), 0);
    ASSERT_NE(openedScript, nullptr);
    EXPECT_EQ(openedScript->Snapshot().canonicalSourcePath.filename(), "Door.cs");
    Q_EMIT tree->itemActivated(tree->topLevelItem(3), 0);
    EXPECT_EQ(openedPackages, 1);

    // Find files keeps the matches and their folders.
    search->setText(QStringLiteral("crate"));
    EXPECT_TRUE(scenes->isHidden());
    EXPECT_TRUE(scripts->isHidden());
    EXPECT_FALSE(assets->isHidden());
    EXPECT_TRUE(assets->isExpanded());
    EXPECT_TRUE(assets->child(1)->isHidden());
    EXPECT_FALSE(assets->child(0)->child(0)->isHidden());
    search->clear();
    EXPECT_FALSE(scenes->isHidden());
    EXPECT_FALSE(assets->isExpanded()) << "Assets closes again";

    // A closed folder stays closed when the list is made again.
    scripts->setExpanded(false);
    panel.SetWorkspaceRoot(fixture.root.string());
    EXPECT_FALSE(tree->topLevelItem(1)->isExpanded());
    panel.OnShutdown();
}
