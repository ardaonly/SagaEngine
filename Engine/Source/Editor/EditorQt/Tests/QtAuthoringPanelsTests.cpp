// SPDX-License-Identifier: MPL-2.0

#include "SagaEditor/SceneEditing/SceneObjectPresets.h"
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

namespace
{
namespace fs = std::filesystem;

QApplication& Application()
{
    static const bool configured = []
    {
        qputenv("QT_QPA_PLATFORM", "offscreen");
        // The panels draw their icons from the editor's own content.
        SagaEditor::SetEditorContentRoot(fs::path(SAGA_SOURCE_ROOT) / "Engine" / "Content" / "Editor");
        return true;
    }();
    (void)configured;
    if (auto* existing = qobject_cast<QApplication*>(QCoreApplication::instance()))
        return *existing;
    static int argc = 1;
    static char name[] = "SagaEditorQtTests";
    static char* argv[] = {name, nullptr};
    static QApplication application(argc, argv);
    return application;
}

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

class FakeClient final : public SagaEditor::IProjectToolClient
{
public:
    SagaEditor::ProjectToolResult result;
    SagaEditor::ProjectToolResult Validate(const fs::path&) const override { return result; }
    SagaEditor::ProjectToolResult CreateStarterArena(
        const SagaEditor::ProjectTemplateRequest&) const override { return result; }
};

void Write(const fs::path& path, std::string_view bytes)
{
    fs::create_directories(path.parent_path());
    std::ofstream(path, std::ios::binary) << bytes;
}

struct Fixture
{
    fs::path root;
    std::shared_ptr<FakeClient> client = std::make_shared<FakeClient>();
    SagaEditor::EditorDocumentWorkspace workspace{client};

    Fixture()
    {
        root = fs::temp_directory_path() / ("saga-qt-authoring-" + std::to_string(
            std::chrono::steady_clock::now().time_since_epoch().count()));
        Write(root / "Project.sagaproj", "{}\n");
        Write(root / "Scene.sagascene",
            R"({"schemaVersion":1,"sceneId":"main","entities":[{"entityId":"root","name":"Root","components":[{"type":"Transform","position":[0,0,0],"rotation":[0,0,0,1],"scale":[1,1,1]}]},{"entityId":"door","parentEntityId":"root","name":"Door","components":[{"type":"Transform","position":[0,0,0],"rotation":[0,0,0,1],"scale":[1,1,1]}]}]})");
        Write(root / "Scripts/Door.cs", "public class Door {}\n");
        client->result.passed = true;
        client->result.project.projectId = "f2ea2b57-ed20-4daa-87ee-acaf79681b5b";
        client->result.project.displayName = "Qt Fixture";
        client->result.project.projectRoot = root;
        client->result.project.manifestPath = root / "Project.sagaproj";
        client->result.project.sources = {
            {"scene", "main", "scene", "Scene.sagascene", root / "Scene.sagascene"},
            {"scriptFolder", "scripts", "csharp", "Scripts", root / "Scripts"}};
        EXPECT_TRUE(workspace.OpenProject(root));
    }
    ~Fixture() { fs::remove_all(root); }
};
}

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

TEST(QtAuthoringPanelsTests, InspectorEditsTransformInDegreesOneAxisAtATime)
{
    (void)Application();
    Fixture fixture;
    SagaEditor::SelectionManager selection;
    SagaEditor::UndoRedoStack journal;
    SagaEditor::InspectorPanel inspector;
    inspector.SetDocumentWorkspace(&fixture.workspace);
    inspector.SetSelectionManager(&selection);
    inspector.SetUndoRedoStack(&journal);
    inspector.OnInit();
    selection.SetSelection(SagaEditor::SceneSelectionId("main", "door"));
    auto* widget = inspector.Widget();
    auto* yaw = widget->findChild<QDoubleSpinBox*>("SagaInspectorRotationY");
    auto* positionX = widget->findChild<QDoubleSpinBox*>("SagaInspectorPositionX");
    ASSERT_NE(yaw, nullptr);
    ASSERT_NE(positionX, nullptr);
    EXPECT_EQ(yaw->suffix(), QString(QChar(0x00B0)));
    EXPECT_DOUBLE_EQ(yaw->value(), 0.0);

    yaw->setValue(90.0);
    const auto* door = fixture.workspace.ActiveScene()->FindEntity("door");
    EXPECT_NEAR(door->transform->rotation[1], std::sqrt(0.5), 1.0e-6);
    EXPECT_NEAR(door->transform->rotation[3], std::sqrt(0.5), 1.0e-6);
    EXPECT_EQ(journal.GetUndoLabel(), "Edit Transform");

    positionX->setValue(2.5);
    QApplication::processEvents();
    door = fixture.workspace.ActiveScene()->FindEntity("door");
    EXPECT_DOUBLE_EQ(door->transform->position[0], 2.5);
    EXPECT_NEAR(door->transform->rotation[1], std::sqrt(0.5), 1.0e-6) << "other values stay";
    EXPECT_EQ(widget->findChild<QDoubleSpinBox*>("SagaInspectorPositionX"), positionX)
        << "a value edit keeps the editors in place";

    journal.Undo();
    QApplication::processEvents();
    EXPECT_DOUBLE_EQ(positionX->value(), 0.0);
    EXPECT_NEAR(yaw->value(), 90.0, 0.01);
    const auto labels = widget->findChildren<QLabel*>();
    EXPECT_TRUE(std::none_of(labels.begin(), labels.end(),
        [](const QLabel* label) { return label->text().contains("\"Transform\""); }))
        << "the transform is not repeated as raw component text";
    inspector.OnShutdown();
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

TEST(QtAuthoringPanelsTests, TheClosedCodeBoxIsOneLineUnderTheScene)
{
    (void)Application();
    Fixture fixture;
    SagaEditor::WorldViewportPanel viewport;
    viewport.SetDocumentWorkspace(&fixture.workspace);
    viewport.OnInit();
    auto* frame = viewport.DockWidget();
    auto* line = frame->findChild<QFrame*>(QStringLiteral("SagaSceneBehaviorLine"));
    ASSERT_NE(line, nullptr);
    EXPECT_FALSE(viewport.BehaviorLineShown()) << "nothing selected, nothing to open";
    int opened = 0;
    viewport.SetBehaviorLine("Door runs OpeningDoor", "Open its blocks", [&opened] { ++opened; });
    EXPECT_TRUE(viewport.BehaviorLineShown());
    EXPECT_EQ(frame->findChild<QLabel*>(QStringLiteral("SagaSceneBehaviorText"))->text(),
              QStringLiteral("Door runs OpeningDoor"));
    auto* open = frame->findChild<QToolButton*>(QStringLiteral("SagaSceneBehaviorOpen"));
    ASSERT_NE(open, nullptr);
    EXPECT_EQ(open->text(), QStringLiteral("Open its blocks"));
    open->click();
    EXPECT_EQ(opened, 1);
    viewport.SetBehaviorLine({}, {}, {});
    EXPECT_FALSE(viewport.BehaviorLineShown()) << "an open Code Box takes the line away";
    viewport.OnShutdown();
}

TEST(QtAuthoringPanelsTests, TheCodeBoxSaysWhenItOpensAndCloses)
{
    (void)Application();
    SagaEditor::CodeBoxPanel panel;
    panel.OnInit();
    std::vector<bool> shown;
    panel.SetOnShownChanged([&shown](bool now) { shown.push_back(now); });
    panel.Widget()->show();
    panel.Widget()->hide();
    EXPECT_EQ(shown, (std::vector<bool>{true, false}));
}

TEST(QtAuthoringPanelsTests, TheCodeBoxFillsTheEditorOrTheScreenAndEscBringsItBack)
{
    (void)Application();
    QMainWindow window;
    window.resize(1280, 800);
    window.setCentralWidget(new QLabel(QStringLiteral("Scene")));
    SagaEditor::CodeBoxPanel panel;
    panel.OnInit();
    panel.SetPresentation("code", "low", true);
    std::vector<bool> shown;
    panel.SetOnShownChanged([&shown](bool now) { shown.push_back(now); });
    auto* dock = new QDockWidget(QStringLiteral("Code Box"), &window);
    dock->setWidget(panel.Widget());
    window.addDockWidget(Qt::BottomDockWidgetArea, dock);
    window.show();
    QApplication::processEvents();
    shown.clear();

    auto* holder = panel.Widget();
    auto* editor = holder->findChild<QPlainTextEdit*>(QStringLiteral("CodeBoxCSharpEditor"));
    auto* expand = holder->findChild<QToolButton*>(QStringLiteral("CodeBoxExpandButton"));
    auto* fullScreen = holder->findChild<QToolButton*>(QStringLiteral("CodeBoxFullScreenButton"));
    auto* grip = holder->findChild<QWidget*>(QStringLiteral("CodeBoxResizeGrip"));
    ASSERT_TRUE(editor && expand && fullScreen && grip);
    EXPECT_GT(grip->height(), 0) << "the edge over the code can be dragged";
    EXPECT_FALSE(expand->icon().isNull());
    EXPECT_FALSE(fullScreen->icon().isNull());
    EXPECT_EQ(fullScreen->toolTip(), QStringLiteral("Full screen (F11)"));
    auto* more = holder->findChild<QToolButton*>(QStringLiteral("CodeBoxMoreButton"));
    ASSERT_TRUE(more && more->menu());
    EXPECT_EQ(more->menu()->actions().front()->objectName(), QStringLiteral("CodeBoxExpandAction"));

    const auto escape = [](QWidget* focus)
    {
        QKeyEvent override(QEvent::ShortcutOverride, Qt::Key_Escape, Qt::NoModifier);
        override.ignore();
        QApplication::sendEvent(focus, &override);
        QKeyEvent press(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
        QApplication::sendEvent(focus, &press);
        QKeyEvent release(QEvent::KeyRelease, Qt::Key_Escape, Qt::NoModifier);
        QApplication::sendEvent(focus, &release);
        for (int round = 0; round < 3; ++round) QApplication::processEvents();
    };

    editor->setFocus();
    expand->click();
    QApplication::processEvents();
    EXPECT_TRUE(expand->isChecked());
    EXPECT_FALSE(holder->isAncestorOf(editor)) << "the code left the zone under the scene";
    EXPECT_TRUE(editor->isVisible());
    EXPECT_EQ(editor->window(), &window) << "it covers the editor window";
    EXPECT_GT(editor->height(), dock->height()) << "with more room than the zone had";
    EXPECT_EQ(expand->toolTip(), QStringLiteral("Back under the scene (Esc)"));
    // With the room it reads like a code editor: the file in miniature, a
    // status line with the caret's place, and the way out in view.
    auto* minimap = holder->window()->findChild<QWidget*>(QStringLiteral("CodeMinimap"));
    auto* status = editor->window()->findChild<QWidget*>(QStringLiteral("CodeBoxStatusBar"));
    auto* position = editor->window()->findChild<QLabel*>(QStringLiteral("CodeBoxStatusPosition"));
    ASSERT_TRUE(minimap && status && position);
    EXPECT_TRUE(minimap->isVisible());
    EXPECT_TRUE(status->isVisible());
    EXPECT_EQ(position->text(), QStringLiteral("Ln 1, Col 1"));
    auto* way = editor->window()->findChild<QPushButton*>(QStringLiteral("PanelStageExit"));
    ASSERT_NE(way, nullptr);
    EXPECT_TRUE(way->isVisible());
    escape(editor);
    EXPECT_FALSE(minimap->isVisible()) << "under the scene the code keeps its width";
    EXPECT_FALSE(status->isVisible());
    EXPECT_FALSE(expand->isChecked());
    EXPECT_TRUE(holder->isAncestorOf(editor));

    fullScreen->click();
    QElapsedTimer transition;
    transition.start();
    QApplication::processEvents();
    while (!editor->window()->isFullScreen() && transition.elapsed() < 2000)
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        QApplication::processEvents(QEventLoop::AllEvents, 10);
    }
    EXPECT_TRUE(fullScreen->isChecked());
    ASSERT_NE(editor->window(), &window);
    EXPECT_TRUE(editor->window()->windowState().testFlag(Qt::WindowFullScreen));
    EXPECT_EQ(fullScreen->toolTip(), QStringLiteral("Leave full screen (Esc)"));
    EXPECT_FALSE(fullScreen->isVisibleTo(holder->window()) && fullScreen->isVisible())
        << "the bar over the Code Box carries the way out, in words";
    auto* leave = editor->window()->findChild<QPushButton*>(QStringLiteral("PanelStageExit"));
    ASSERT_NE(leave, nullptr);
    EXPECT_EQ(leave->text(), QStringLiteral("Exit full screen"));
    leave->click();
    for (int round = 0; round < 3; ++round) QApplication::processEvents();
    EXPECT_TRUE(fullScreen->isVisible());
    EXPECT_FALSE(fullScreen->isChecked());
    EXPECT_TRUE(holder->isAncestorOf(editor));
    EXPECT_TRUE(shown.empty()) << "giving the code room is not closing the Code Box";
    panel.OnShutdown();
}

TEST(QtAuthoringPanelsTests, TheCodeBoxDeletesAScriptAndPlaysFromFullScreen)
{
    (void)Application();
    Fixture fixture;
    Write(fixture.root / "Scripts/Spinner.cs", "public class Spinner {}\n");
    fixture.workspace.Close();
    ASSERT_TRUE(fixture.workspace.OpenProject(fixture.root / "Project.sagaproj"));
    ASSERT_EQ(fixture.workspace.Scripts().size(), 2u);

    QMainWindow window;
    window.resize(1280, 800);
    window.setCentralWidget(new QLabel(QStringLiteral("Scene")));
    // The editor's Play, as the header has it.
    auto* header = window.addToolBar(QStringLiteral("Header"));
    QAction* editorPlay = header->addAction(QStringLiteral("Play"));
    qobject_cast<QToolButton*>(header->widgetForAction(editorPlay))->setObjectName(QStringLiteral("SagaPlayButton"));
    int played = 0;
    QObject::connect(editorPlay, &QAction::triggered, [&played] { ++played; });

    SagaEditor::UndoRedoStack journal;
    SagaEditor::CodeBoxPanel panel;
    panel.SetDocumentWorkspace(&fixture.workspace);
    panel.SetUndoRedoStack(&journal);
    panel.OnInit();
    std::vector<std::string> asked;
    panel.SetOnDeleteScript([&asked](const std::string& question) { asked.push_back(question); return true; },
                            [&fixture](SagaEditor::CSharpSourceDocument& script)
                            { return fixture.workspace.DeleteScript(script); });
    auto* dock = new QDockWidget(QStringLiteral("Code Box"), &window);
    dock->setWidget(panel.Widget());
    window.addDockWidget(Qt::BottomDockWidgetArea, dock);
    window.show();
    QApplication::processEvents();

    auto* holder = panel.Widget();
    auto* tabs = holder->findChild<QTabBar*>(QStringLiteral("CodeBoxScriptTabs"));
    auto* remove = holder->findChild<QAction*>(QStringLiteral("CodeBoxDeleteScriptAction"));
    ASSERT_TRUE(tabs && remove);
    EXPECT_TRUE(remove->isVisible());
    ASSERT_EQ(tabs->count(), 2);
    tabs->setCurrentIndex(1);
    QApplication::processEvents();
    ASSERT_EQ(tabs->tabText(1).left(10), QStringLiteral("Spinner.cs"));

    auto* fullScreen = holder->findChild<QToolButton*>(QStringLiteral("CodeBoxFullScreenButton"));
    ASSERT_NE(fullScreen, nullptr);
    fullScreen->click();
    QApplication::processEvents();
    QWidget* screen = nullptr;
    for (QWidget* top : QApplication::topLevelWidgets())
        if (top->objectName() == QStringLiteral("PanelStage") && top->isVisible()) screen = top;
    ASSERT_NE(screen, nullptr);
    auto* play = screen->findChild<QToolButton*>(QStringLiteral("CodeBoxStagePlay"));
    auto* bin = screen->findChild<QToolButton*>(QStringLiteral("CodeBoxStageDeleteScript"));
    ASSERT_TRUE(play && bin);
    EXPECT_EQ(play->defaultAction(), editorPlay) << "the editor's own Play, Stop and shortcut";
    play->click();
    EXPECT_EQ(played, 1);
    EXPECT_FALSE(bin->icon().isNull());

    bin->click();
    for (int round = 0; round < 3; ++round) QApplication::processEvents();
    ASSERT_EQ(asked.size(), 1u);
    EXPECT_NE(asked.front().find("Spinner.cs"), std::string::npos) << "it names the script it deletes";
    EXPECT_EQ(fixture.workspace.Scripts().size(), 1u);
    EXPECT_FALSE(fs::exists(fixture.root / "Scripts/Spinner.cs"));
    EXPECT_TRUE(fs::exists(fixture.root / ".saga/user/deleted-scripts/Spinner.cs"));
    EXPECT_EQ(tabs->count(), 1);
    auto* state = screen->findChild<QLabel*>(QStringLiteral("CodeBoxState"));
    ASSERT_NE(state, nullptr);
    EXPECT_EQ(state->text(), QStringLiteral("Deleted Spinner.cs"));
    panel.OnShutdown();
}

TEST(QtAuthoringPanelsTests, ViewportDistinguishesModifiedMissesDragsAndPlainClicks)
{
    (void)Application();
    Fixture fixture;
    SagaEditor::SelectionManager selection;
    SagaEditor::WorldViewportPanel viewport;
    const std::vector<SagaEditor::SelectableId> group{
        SagaEditor::SceneSelectionId("main", "door"), SagaEditor::SceneSelectionId("main", "root")};
    selection.SetSelection(group);
    viewport.SetDocumentWorkspace(&fixture.workspace);
    viewport.SetSelectionManager(&selection);
    viewport.OnInit();
    auto* surface = viewport.Widget();
    surface->resize(800, 600);
    const QPointF start(20, 20);
    const auto send = [&](QEvent::Type type, QPointF at, Qt::KeyboardModifiers modifiers)
    {
        const auto button = type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton;
        const auto buttons = type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton;
        QMouseEvent event(type, at, surface->mapToGlobal(at), button, buttons, modifiers);
        QApplication::sendEvent(surface, &event);
    };

    // The fixture has no renderable meshes. Modifiers belong to the press.
    for (auto modifier : {Qt::ShiftModifier, Qt::ControlModifier, Qt::MetaModifier})
    {
        send(QEvent::MouseButtonPress, start, modifier);
        send(QEvent::MouseButtonRelease, start, Qt::NoModifier);
        EXPECT_EQ(selection.GetAll(), group);
    }
    send(QEvent::MouseButtonPress, start, Qt::NoModifier);
    send(QEvent::MouseMove, start + QPointF(12, 0), Qt::NoModifier);
    send(QEvent::MouseMove, start, Qt::NoModifier);
    send(QEvent::MouseButtonRelease, start, Qt::NoModifier);
    EXPECT_EQ(selection.GetAll(), group);
    send(QEvent::MouseButtonPress, start, Qt::NoModifier);
    send(QEvent::MouseButtonRelease, start, Qt::NoModifier);
    EXPECT_TRUE(selection.IsEmpty());

    selection.SetSelection(group);
    QKeyEvent escape(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
    QApplication::sendEvent(surface, &escape);
    EXPECT_TRUE(selection.IsEmpty());
    EXPECT_FALSE(fixture.workspace.ActiveScene()->Snapshot().dirty);
    viewport.OnShutdown();
}

TEST(QtAuthoringPanelsTests, ViewportFlightAndToolKeysStayLocal)
{
    (void)Application();
    SagaEditor::WorldViewportPanel viewport;
    viewport.OnInit();
    auto* surface = viewport.Widget();
    const auto key = [&](QEvent::Type type, Qt::Key value)
    {
        QKeyEvent event(type, value, Qt::NoModifier);
        event.ignore();
        QApplication::sendEvent(surface, &event);
        return event.isAccepted();
    };
    for (const auto value : {Qt::Key_W, Qt::Key_A, Qt::Key_S, Qt::Key_D, Qt::Key_Q, Qt::Key_E})
    {
        EXPECT_TRUE(key(QEvent::KeyPress, value));
        EXPECT_TRUE(key(QEvent::KeyRelease, value));
    }
    for (const auto value : {Qt::Key_1, Qt::Key_2, Qt::Key_3})
        EXPECT_TRUE(key(QEvent::KeyPress, value));
    EXPECT_TRUE(key(QEvent::KeyPress, Qt::Key_W));
    QFocusEvent focusOut(QEvent::FocusOut);
    QApplication::sendEvent(surface, &focusOut);
    EXPECT_FALSE(key(QEvent::KeyRelease, Qt::Key_W));
    viewport.SetViewportMode(SagaEditor::ViewportMode::Front);
    EXPECT_FALSE(key(QEvent::KeyPress, Qt::Key_D));
    viewport.OnShutdown();
}

TEST(QtAuthoringPanelsTests, ViewportFlightStartsUnderPointerAndStopsOnFocusLoss)
{
    (void)Application();
    QWidget owner;
    owner.resize(640, 460);
    QPushButton sidebar(&owner);
    QLineEdit search(&owner);
    search.move(180, 0);
    SagaEditor::WorldViewportPanel viewport;
    viewport.OnInit();
    auto* surface = viewport.Widget();
    auto* frame = viewport.DockWidget();
    frame->setParent(&owner);
    frame->setGeometry(0, 50, 640, 400);
    owner.show();
    owner.activateWindow();
    const auto pump = [](int milliseconds)
    {
        QElapsedTimer clock;
        clock.start();
        do
        {
            QApplication::processEvents();
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        } while (clock.elapsed() < milliseconds);
    };
    pump(30);
    const auto sendKey = [](QObject* target, QEvent::Type type, Qt::Key code,
                            Qt::KeyboardModifiers modifiers = Qt::NoModifier)
    {
        QKeyEvent event(type, code, modifiers, code == Qt::Key_W ? QStringLiteral("w") : QString());
        QApplication::sendEvent(target, &event);
    };
    const auto initial = viewport.GetCameraPose().pivot;
    // Simulate hover without moving the test machine's cursor.
    search.setFocus();
    ASSERT_TRUE(search.hasFocus());
    surface->setAttribute(Qt::WA_UnderMouse, true);
    sendKey(&search, QEvent::KeyPress, Qt::Key_W);
    sendKey(&search, QEvent::KeyRelease, Qt::Key_W);
    EXPECT_EQ(search.text(), QStringLiteral("w"));
    EXPECT_TRUE(search.hasFocus());
    sidebar.setFocus();
    surface->setAttribute(Qt::WA_UnderMouse, false);
    sendKey(&sidebar, QEvent::KeyPress, Qt::Key_W);
    sendKey(&sidebar, QEvent::KeyRelease, Qt::Key_W);
    EXPECT_TRUE(sidebar.hasFocus());
    surface->setAttribute(Qt::WA_UnderMouse, true);
    sendKey(&sidebar, QEvent::KeyPress, Qt::Key_S, Qt::ControlModifier);
    sendKey(&sidebar, QEvent::KeyRelease, Qt::Key_S, Qt::ControlModifier);
    EXPECT_TRUE(sidebar.hasFocus());
    EXPECT_EQ(viewport.GetCameraPose().pivot, initial);

    sendKey(&sidebar, QEvent::KeyPress, Qt::Key_W);
    ASSERT_TRUE(surface->hasFocus());
    pump(80);
    EXPECT_LT(viewport.GetCameraPose().pivot[2], initial[2]);
    sendKey(surface, QEvent::KeyRelease, Qt::Key_W);
    const auto stopped = viewport.GetCameraPose().pivot;
    pump(45);
    EXPECT_EQ(viewport.GetCameraPose().pivot, stopped);

    sendKey(surface, QEvent::KeyPress, Qt::Key_D);
    pump(80);
    EXPECT_GT(viewport.GetCameraPose().pivot[0], stopped[0]);
    search.setFocus();
    const auto blurred = viewport.GetCameraPose().pivot;
    pump(45);
    EXPECT_EQ(viewport.GetCameraPose().pivot, blurred);
    sendKey(&search, QEvent::KeyRelease, Qt::Key_D);

    frame->setFocus();
    ASSERT_TRUE(surface->hasFocus());
    search.setFocus();
    const QPointF at(40, 40);
    for (auto type : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease})
    {
        QMouseEvent mouse(type, at, surface->mapToGlobal(at), Qt::LeftButton,
            type == QEvent::MouseButtonPress ? Qt::LeftButton : Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(surface, &mouse);
    }
    ASSERT_TRUE(surface->hasFocus());
    auto* window = owner.windowHandle();
    ASSERT_NE(window, nullptr);
    for (auto key : {Qt::Key_W, Qt::Key_A, Qt::Key_S, Qt::Key_D})
    {
        const auto before = viewport.GetCameraPose().pivot;
        sendKey(window, QEvent::KeyPress, key);
        pump(80);
        sendKey(window, QEvent::KeyRelease, key);
        const auto after = viewport.GetCameraPose().pivot;
        const int axis = key == Qt::Key_A || key == Qt::Key_D ? 0 : 2;
        const float sign = key == Qt::Key_W || key == Qt::Key_A ? -1.f : 1.f;
        EXPECT_GT(sign * (after[axis] - before[axis]), 0.f);
        pump(45);
        EXPECT_EQ(viewport.GetCameraPose().pivot, after);
    }

    viewport.SetViewportMode(SagaEditor::ViewportMode::Front);
    sidebar.setFocus();
    surface->setAttribute(Qt::WA_UnderMouse, true);
    sendKey(&sidebar, QEvent::KeyPress, Qt::Key_D);
    sendKey(&sidebar, QEvent::KeyRelease, Qt::Key_D);
    EXPECT_TRUE(sidebar.hasFocus());
    owner.hide();
    viewport.OnShutdown();
}

TEST(QtAuthoringPanelsTests, ViewportFramesSelectionAndSceneWithoutEditing)
{
    (void)Application();
    Fixture fixture;
    auto* scene = fixture.workspace.ActiveScene();
    ASSERT_NE(scene, nullptr);
    SagaEditor::SceneTransformReadModel local;
    local.position[0] = 10;
    ASSERT_TRUE(scene->SetTransform("root", local));
    local.position[0] = 6;
    ASSERT_TRUE(scene->SetTransform("door", local));
    const auto revision = scene->Snapshot().inMemoryRevision;
    SagaEditor::SelectionManager selection;
    SagaEditor::WorldViewportPanel viewport;
    viewport.SetDocumentWorkspace(&fixture.workspace);
    viewport.SetSelectionManager(&selection);
    viewport.OnInit();
    auto* surface = viewport.Widget();
    surface->resize(360, 720);
    const auto key = [&](Qt::Key code, Qt::KeyboardModifiers modifiers = Qt::NoModifier)
    {
        QKeyEvent event(QEvent::KeyPress, code, modifiers);
        QApplication::sendEvent(surface, &event);
        return viewport.GetCameraPose().pivot[0];
    };
    const auto initial = viewport.GetCameraPose().pivot[0];
    EXPECT_FLOAT_EQ(key(Qt::Key_F), initial);
    selection.SetSelection(SagaEditor::SceneSelectionId("main", "door"));
    EXPECT_FLOAT_EQ(key(Qt::Key_F, Qt::ControlModifier), initial);
    EXPECT_FLOAT_EQ(key(Qt::Key_F), 16.f);
    selection.AddToSelection(SagaEditor::SceneSelectionId("main", "root"));
    EXPECT_FLOAT_EQ(key(Qt::Key_F), 13.f);
    EXPECT_EQ(selection.Count(), 2u);
    selection.SetSelection(SagaEditor::SceneSelectionId("main", "root"));
    EXPECT_FLOAT_EQ(key(Qt::Key_F), 13.f);
    selection.SetSelection(SagaEditor::SceneSelectionId("main", "door"));
    EXPECT_FLOAT_EQ(key(Qt::Key_F), 16.f);
    EXPECT_FLOAT_EQ(key(Qt::Key_Home), 13.f);
    EXPECT_EQ(selection.GetPrimary(), SagaEditor::SceneSelectionId("main", "door"));
    EXPECT_EQ(scene->Snapshot().inMemoryRevision, revision);
    viewport.OnShutdown();
}

TEST(QtAuthoringPanelsTests, ViewportBookmarksRestoreTheCameraAcrossReopeningWithoutSceneEdits)
{
    (void)Application();
    Fixture fixture;
    auto* scene = fixture.workspace.ActiveScene();
    ASSERT_NE(scene, nullptr);
    const auto revision = scene->Snapshot().inMemoryRevision;
    SagaEditor::SelectionManager selection;
    const auto door = SagaEditor::SceneSelectionId("main", "door");
    const auto send = [](SagaEditor::WorldViewportPanel& viewport, Qt::Key key,
                         Qt::KeyboardModifiers modifiers = Qt::NoModifier, bool repeat = false)
    {
        QKeyEvent event(QEvent::KeyPress, key, modifiers, QString{}, repeat);
        QApplication::sendEvent(viewport.Widget(), &event);
    };
    SagaEditor::ViewportCameraPose saved;
    {
        SagaEditor::WorldViewportPanel viewport;
        viewport.SetDocumentWorkspace(&fixture.workspace);
        viewport.SetSelectionManager(&selection);
        viewport.OnInit();
        selection.SetSelection(door);
        viewport.SetViewportMode(SagaEditor::ViewportMode::Right);
        saved = viewport.GetCameraPose();
        send(viewport, Qt::Key_4, Qt::ControlModifier);
        viewport.SetViewportMode(SagaEditor::ViewportMode::Front);
        send(viewport, Qt::Key_4, Qt::ControlModifier, true);
        send(viewport, Qt::Key_5);
        EXPECT_EQ(viewport.GetViewportMode(), SagaEditor::ViewportMode::Front);
        send(viewport, Qt::Key_4);
        EXPECT_EQ(viewport.GetViewportMode(), SagaEditor::ViewportMode::Right);
        EXPECT_EQ(viewport.GetCameraPose(), saved);
        EXPECT_EQ(selection.GetPrimary(), door);
        viewport.SetViewportMode(SagaEditor::ViewportMode::Front);
        viewport.OnShutdown();
    }
    const auto disk = SagaEditor::LoadCameraBookmarks(fixture.root, scene->SceneId(), false);
    ASSERT_EQ(disk.size(), 1u);
    EXPECT_EQ(disk.at(4).pose, saved);
    SagaEditor::WorldViewportPanel reopened;
    reopened.SetDocumentWorkspace(&fixture.workspace);
    reopened.SetSelectionManager(&selection);
    reopened.OnInit();
    reopened.SetViewportMode(SagaEditor::ViewportMode::Front);
    send(reopened, Qt::Key_4, Qt::AltModifier);
    EXPECT_EQ(reopened.GetViewportMode(), SagaEditor::ViewportMode::Front);
    send(reopened, Qt::Key_4);
    EXPECT_EQ(reopened.GetViewportMode(), SagaEditor::ViewportMode::Right);
    EXPECT_EQ(reopened.GetCameraPose(), saved);
    EXPECT_EQ(scene->Snapshot().inMemoryRevision, revision);
    reopened.OnShutdown();
}

TEST(QtAuthoringPanelsTests, ViewportBoxUsesPhysicalPixelsAndCameraClipPlanes)
{
    using Box = SagaEditor::ViewportBoxSelection;
    using SagaEngine::Math::Aabb3;
    SagaEditor::ViewportCamera camera;
    camera.pivot = {};
    camera.orbitRadius = 5.f;
    camera.orthoHalfHeight = 5.f;
    camera.nearPlane = .1f;
    camera.farPlane = 10.f;
    const Box inside({150, 100}, {250, 200}, 2, 800, 600);
    const Box crossing({250, 200}, {150, 100}, 2, 800, 600);
    EXPECT_EQ(inside.pixels, crossing.pixels);
    const auto lines = inside.Overlay(2);
    ASSERT_EQ(lines.size(), 8u);
    EXPECT_FLOAT_EQ(lines.front().from[0], 300.f);
    EXPECT_FLOAT_EQ(lines.front().from[1], 200.f);
    EXPECT_FLOAT_EQ(lines.front().to[0], 500.f);
    EXPECT_NE(lines.back().colorRgba8, crossing.Overlay(2).back().colorRgba8);
    for (const auto projection : {SagaEditor::ProjectionMode::Perspective,
                                  SagaEditor::ProjectionMode::Orthographic})
    {
        camera.mode = projection;
        const Box::Query full(inside, camera, 800, 600);
        const Box::Query touch(crossing, camera, 800, 600);
        const Aabb3 centre{{-.1f,-.1f,-.1f}, {.1f,.1f,.1f}};
        const Aabb3 partial{{.5f,0,0}, {3,1,1}};
        EXPECT_TRUE(full.Matches(centre));
        EXPECT_TRUE(touch.Matches(centre));
        EXPECT_FALSE(full.Matches(partial));
        EXPECT_TRUE(touch.Matches(partial));
        EXPECT_FALSE(touch.Matches({{-4,0,0}, {-3,1,1}}));
        EXPECT_FALSE(touch.Matches({{0,3,0}, {1,4,1}}));
        EXPECT_FALSE(touch.Matches({{0,0,6}, {1,1,7}}));
        EXPECT_FALSE(touch.Matches({{0,0,-9}, {1,1,-8}}));
        EXPECT_FALSE(full.Matches({{0,0,4}, {1,1,6}}));
        EXPECT_TRUE(touch.Matches({{0,0,4}, {1,1,6}}));
    }
    camera.mode = SagaEditor::ProjectionMode::Perspective;
    camera.yawRadians = .8;
    camera.pitchRadians = -.35;
    const Box offCentre({40, 30}, {140, 130}, 1, 800, 600);
    const Box::Query rotated(offCentre, camera, 800, 600);
    const auto sample = SagaEditor::ScreenToWorldRay(camera, 90, 80, 800, 600).PointAt(3.f);
    EXPECT_TRUE(rotated.Matches({sample, sample}));
    EXPECT_FALSE(rotated.Matches({camera.pivot, camera.pivot}));
    const Box clipped({20, 40}, {-60, -40}, 2, 800, 600);
    EXPECT_EQ(clipped.pixels, QRectF(0, 0, 40, 80));
    const Box empty({25, 25}, {25, 90}, 1, 800, 600);
    EXPECT_TRUE(empty.Overlay(1).empty());
    EXPECT_FALSE(Box::Query(empty, camera, 800, 600).Matches({{0,0,0}, {1,1,1}}));
}

TEST(QtAuthoringPanelsTests, ViewportBoxPublishesOneOrderedSelection)
{
    using Box = SagaEditor::ViewportBoxSelection;
    using Op = Box::Operation;
    using Ids = std::vector<SagaEditor::SelectableId>;
    SagaEditor::SelectionManager selection;
    int changes = 0;
    const auto subscription = selection.Subscribe([&](const auto&) { ++changes; });
    Box::Apply(selection, Op::Replace, {8, 2, 8, SagaEditor::kInvalidSelectableId});
    EXPECT_EQ(selection.GetAll(), (Ids{8, 2}));
    EXPECT_EQ(changes, 1);
    Box::Apply(selection, Op::Add, {2, 6, 4});
    EXPECT_EQ(selection.GetAll(), (Ids{8, 2, 6, 4}));
    EXPECT_EQ(selection.GetPrimary(), 8u);
    EXPECT_EQ(changes, 2);
    Box::Apply(selection, Op::Remove, {2, 8});
    EXPECT_EQ(selection.GetAll(), (Ids{6, 4}));
    EXPECT_EQ(changes, 3);
    Box::Apply(selection, Op::Add, {4});
    Box::Apply(selection, Op::Remove, {});
    EXPECT_EQ(changes, 3);
    Box::Apply(selection, Op::Replace, {});
    EXPECT_TRUE(selection.IsEmpty());
    EXPECT_EQ(changes, 4);
    selection.Unsubscribe(subscription);
}

TEST(QtAuthoringPanelsTests, ViewportBoxCancelsWithoutChangingSelectionOrScene)
{
    (void)Application();
    Fixture fixture;
    SagaEditor::SelectionManager selection;
    SagaEditor::WorldViewportPanel viewport;
    viewport.SetDocumentWorkspace(&fixture.workspace);
    viewport.SetSelectionManager(&selection);
    viewport.OnInit();
    auto* surface = viewport.Widget();
    surface->resize(800, 600);
    const auto door = SagaEditor::SceneSelectionId("main", "door");
    selection.SetSelection(door);
    auto* scene = fixture.workspace.ActiveScene();
    ASSERT_NE(scene, nullptr);
    const auto revision = scene->Snapshot().inMemoryRevision;
    const auto before = viewport.GetCameraPose().pivot;
    const auto send = [&](QEvent::Type type, QPointF at, Qt::MouseButtons buttons)
    {
        QMouseEvent event(type, at, surface->mapToGlobal(at),
            type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton,
            buttons, Qt::ControlModifier);
        QApplication::sendEvent(surface, &event);
    };
    send(QEvent::MouseButtonPress, {20, 20}, Qt::LeftButton);
    send(QEvent::MouseMove, {600, 400}, Qt::LeftButton);
    QKeyEvent cancel(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
    QApplication::sendEvent(surface, &cancel);
    send(QEvent::MouseMove, {700, 500}, Qt::LeftButton);
    send(QEvent::MouseButtonRelease, {20, 20}, Qt::NoButton);
    EXPECT_EQ(selection.GetPrimary(), door);
    send(QEvent::MouseButtonPress, {20, 20}, Qt::LeftButton);
    send(QEvent::MouseMove, {500, 200}, Qt::LeftButton);
    QFocusEvent lost(QEvent::FocusOut);
    QApplication::sendEvent(surface, &lost);
    send(QEvent::MouseButtonRelease, {500, 200}, Qt::NoButton);
    EXPECT_EQ(selection.GetPrimary(), door);
    EXPECT_EQ(viewport.GetCameraPose().pivot, before);
    EXPECT_EQ(scene->Snapshot().inMemoryRevision, revision);
    QKeyEvent clear(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
    QApplication::sendEvent(surface, &clear);
    EXPECT_TRUE(selection.IsEmpty());
    viewport.OnShutdown();
}

TEST(QtAuthoringPanelsTests, ViewportGizmoDragIsOneUndoableMove)
{
    (void)Application();
    Fixture fixture;
    SagaEditor::SelectionManager selection;
    SagaEditor::UndoRedoStack journal;
    SagaEditor::WorldViewportPanel viewport;
    viewport.SetDocumentWorkspace(&fixture.workspace);
    viewport.SetSelectionManager(&selection);
    viewport.SetUndoRedoStack(&journal);
    viewport.OnInit();
    auto* surface = viewport.Widget();
    surface->resize(800, 600);
    selection.SetSelection(SagaEditor::SceneSelectionId("main", "door"));

    // The viewport's starting camera.
    SagaEditor::ViewportCamera camera;
    camera.pivot = {0.0f, 1.0f, 0.0f};
    camera.orbitRadius = 10.0f;
    camera.yawRadians = 0.0;
    camera.pitchRadians = -0.25;
    const auto config = SagaEditor::TransformGizmo::ConfigFor(camera, {}, 600.0f);
    const auto pixel = [&](float x)
    {
        const auto at = SagaEditor::WorldToScreen(camera, {x, 0.0f, 0.0f}, 800.0f, 600.0f);
        EXPECT_TRUE(at.has_value());
        return QPointF((*at)[0], (*at)[1]);
    };
    const float grab = config.axisLength * 0.7f;
    const auto send = [&](QEvent::Type type, QPointF at, Qt::MouseButtons buttons)
    {
        QMouseEvent event(type, at, surface->mapToGlobal(at), Qt::LeftButton, buttons, Qt::NoModifier);
        QApplication::sendEvent(surface, &event);
    };
    send(QEvent::MouseButtonPress, pixel(grab), Qt::LeftButton);
    send(QEvent::MouseMove, pixel(grab + 1.0f), Qt::LeftButton);
    // A hierarchy refresh may temporarily lose the highlighted row. The
    // captured drag must keep following the original entity until release.
    selection.ClearSelection();
    send(QEvent::MouseMove, pixel(grab + 2.0f), Qt::LeftButton);
    send(QEvent::MouseButtonRelease, pixel(grab + 2.0f), Qt::NoButton);

    const auto* door = fixture.workspace.ActiveScene()->FindEntity("door");
    EXPECT_NEAR(door->transform->position[0], 2.0, 0.01);
    EXPECT_NEAR(door->transform->position[1], 0.0, 1.0e-4);
    EXPECT_EQ(journal.GetUndoLabel(), "Edit Transform");
    journal.Undo();
    EXPECT_DOUBLE_EQ(fixture.workspace.ActiveScene()->FindEntity("door")->transform->position[0], 0.0);
    EXPECT_FALSE(journal.CanUndo()) << "the drag was a single step";
    EXPECT_EQ(selection.GetPrimary(), SagaEditor::SceneSelectionId("main", "door"))
        << "releasing a drag does not pick another entity";

    send(QEvent::MouseButtonPress, pixel(grab), Qt::LeftButton);
    send(QEvent::MouseMove, pixel(grab + 1.0f), Qt::LeftButton);
    QKeyEvent escape(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
    QApplication::sendEvent(surface, &escape);
    send(QEvent::MouseButtonRelease, pixel(grab), Qt::NoButton);
    EXPECT_EQ(selection.GetPrimary(), SagaEditor::SceneSelectionId("main", "door"));
    EXPECT_DOUBLE_EQ(fixture.workspace.ActiveScene()->FindEntity("door")->transform->position[0], 0.0);
    EXPECT_FALSE(journal.CanUndo());

    selection.AddToSelection(SagaEditor::SceneSelectionId("main", "root"));
    send(QEvent::MouseButtonPress, pixel(grab), Qt::LeftButton);
    send(QEvent::MouseMove, pixel(grab + 1.0f), Qt::LeftButton);
    send(QEvent::MouseButtonRelease, pixel(grab + 1.0f), Qt::NoButton);
    EXPECT_EQ(selection.Count(), 2U);
    EXPECT_DOUBLE_EQ(fixture.workspace.ActiveScene()->FindEntity("door")->transform->position[0], 0.0);
    auto& scene = *fixture.workspace.ActiveScene();
    EXPECT_NEAR(scene.FindEntity("root")->transform->position[0], 1.0, 0.01);
    ASSERT_TRUE(journal.CanUndo());
    journal.Undo();
    EXPECT_DOUBLE_EQ(scene.FindEntity("root")->transform->position[0], 0.0);
    EXPECT_FALSE(journal.CanUndo());

    // A document change during the preview invalidates the captured values.
    send(QEvent::MouseButtonPress, pixel(grab), Qt::LeftButton);
    send(QEvent::MouseMove, pixel(grab + 1.0f), Qt::LeftButton);
    EXPECT_DOUBLE_EQ(scene.FindEntity("root")->transform->position[0], 0.0);
    SagaEditor::SceneDocumentTransaction edit(scene, journal);
    ASSERT_TRUE(edit.RenameEntity("door", "Changed"));
    send(QEvent::MouseButtonRelease, pixel(grab + 1.0f), Qt::NoButton);
    EXPECT_DOUBLE_EQ(scene.FindEntity("root")->transform->position[0], 0.0);
    EXPECT_EQ(journal.GetUndoLabel(), "Rename Entity");
    journal.Undo();
    EXPECT_FALSE(journal.CanUndo());
    viewport.OnShutdown();
}

TEST(QtAuthoringPanelsTests, InspectorShowsIdentifiersOnlyWithTechnicalDetails)
{
    (void)Application();
    Fixture fixture;
    SagaEditor::SelectionManager selection;
    SagaEditor::InspectorPanel inspector;
    inspector.SetDocumentWorkspace(&fixture.workspace);
    inspector.SetSelectionManager(&selection);
    selection.SetSelection(SagaEditor::SceneSelectionId("main", "door"));
    auto* widget = inspector.Widget();
    EXPECT_EQ(widget->findChild<QLabel*>("SagaInspectorEntityId"), nullptr) << "Saga Studio hides identifiers";
    EXPECT_NE(widget->findChild<QDoubleSpinBox*>("SagaInspectorPositionX"), nullptr)
        << "the transform stays editable";
    inspector.SetDetail(SagaEditor::InspectorDetail::Complete);
    EXPECT_NE(widget->findChild<QLabel*>("SagaInspectorEntityId"), nullptr) << "technical details show them";
    inspector.SetDetail(SagaEditor::InspectorDetail::Standard);
    EXPECT_EQ(widget->findChild<QLabel*>("SagaInspectorEntityId"), nullptr);
    inspector.OnShutdown();
}

TEST(QtAuthoringPanelsTests, NewScriptGivesTheObjectAnotherCSharpFileEachTime)
{
    (void)Application();
    Fixture fixture;
    SagaEditor::SelectionManager selection;
    SagaEditor::UndoRedoStack journal;
    SagaEditor::InspectorPanel inspector;
    inspector.SetDocumentWorkspace(&fixture.workspace);
    inspector.SetSelectionManager(&selection);
    inspector.SetUndoRedoStack(&journal);
    inspector.OnInit();
    std::vector<std::vector<SagaEditor::CSharpSourceDocument*>> told;
    inspector.SetObjectScriptsHandler([&told](std::vector<SagaEditor::CSharpSourceDocument*> scripts)
    { told.push_back(std::move(scripts)); });
    EXPECT_NE(inspector.AddNewScript(), "") << "a new script needs an object";
    selection.SetSelection(SagaEditor::SceneSelectionId("main", "door"));
    ASSERT_EQ(inspector.AddNewScript(), "");
    ASSERT_EQ(inspector.AddNewScript(), "") << "a second script is a second file";
    QApplication::processEvents();

    std::vector<std::string> files;
    for (const auto& script : fixture.workspace.Scripts())
        files.push_back(script->Snapshot().canonicalSourcePath.filename().string());
    EXPECT_NE(std::find(files.begin(), files.end(), "DoorScript.cs"), files.end());
    EXPECT_NE(std::find(files.begin(), files.end(), "DoorScript2.cs"), files.end());
    const auto* door = fixture.workspace.ActiveScene()->FindEntity("door");
    ASSERT_NE(door, nullptr);
    EXPECT_EQ(std::count_if(door->components.begin(), door->components.end(),
                  [](const auto& component) { return component.type == "BehaviorAttachment"; }), 2)
        << "the object runs both scripts";
    ASSERT_FALSE(told.empty());
    EXPECT_EQ(told.back().size(), 2u) << "the blocks are told both scripts, to list them";
    inspector.OnShutdown();
}

TEST(QtAuthoringPanelsTests, DeletingAScriptTakesItOffEveryObjectThatRunsIt)
{
    (void)Application();
    Fixture fixture;
    SagaEditor::SelectionManager selection;
    SagaEditor::UndoRedoStack journal;
    SagaEditor::InspectorPanel inspector;
    inspector.SetDocumentWorkspace(&fixture.workspace);
    inspector.SetSelectionManager(&selection);
    inspector.SetUndoRedoStack(&journal);
    inspector.OnInit();
    selection.SetSelection(SagaEditor::SceneSelectionId("main", "door"));
    ASSERT_EQ(inspector.AddNewScript(), "");
    QApplication::processEvents();
    SagaEditor::CSharpSourceDocument* made = nullptr;
    for (const auto& script : fixture.workspace.Scripts())
        if (script->Snapshot().canonicalSourcePath.filename() == "DoorScript.cs") made = script.get();
    ASSERT_NE(made, nullptr);

    int objects = 0;
    ASSERT_EQ(inspector.RemoveScriptEverywhere(*made, &objects), "");
    EXPECT_EQ(objects, 1);
    const auto* door = fixture.workspace.ActiveScene()->FindEntity("door");
    ASSERT_NE(door, nullptr);
    EXPECT_EQ(std::count_if(door->components.begin(), door->components.end(),
                  [](const auto& component) { return component.type == "BehaviorAttachment"; }), 0)
        << "nothing runs a script that is about to go";
    EXPECT_EQ(fixture.workspace.DeleteScript(*made), "");
    EXPECT_FALSE(fs::exists(fixture.root / "Scripts/DoorScript.cs"));
    inspector.OnShutdown();
}

TEST(QtAuthoringPanelsTests, InspectorNamesTheScriptAndShowsOnlyWords)
{
    (void)Application();
    Fixture fixture;
    SagaEditor::SelectionManager selection;
    SagaEditor::UndoRedoStack journal;
    SagaEditor::InspectorPanel inspector;
    inspector.SetDocumentWorkspace(&fixture.workspace);
    inspector.SetSelectionManager(&selection);
    inspector.SetUndoRedoStack(&journal);
    inspector.OnInit();
    selection.SetSelection(SagaEditor::SceneSelectionId("main", "door"));
    auto* widget = inspector.Widget();
    widget->findChild<QToolButton*>("SagaInspectorAddComponent")->menu()
        ->findChild<QAction*>("saga.inspector.add.MeshRenderer")->trigger();
    ASSERT_EQ(inspector.AddBehavior("door opener"), "");
    QApplication::processEvents();

    inspector.SetDetail(SagaEditor::InspectorDetail::Standard);
    auto* script = widget->findChild<QLabel*>("SagaInspectorTitleBehaviorAttachment");
    ASSERT_NE(script, nullptr);
    EXPECT_EQ(script->text(), QStringLiteral("Door Opener")) << "the section is titled with the script";
    EXPECT_EQ(widget->findChild<QLabel*>("SagaInspectorBehaviorAttachment.behaviorModuleId"), nullptr)
        << "the script is named once, in the title";
    auto* running = widget->findChild<QCheckBox*>("SagaInspectorBehaviorAttachment.enabled");
    ASSERT_NE(running, nullptr) << "on and off sit beside the title";
    EXPECT_TRUE(running->isChecked());
    // The header names the object and where it sits; Settings and Blocks follow.
    auto* header = widget->findChild<QWidget*>("SagaInspectorHeader");
    ASSERT_NE(header, nullptr);
    EXPECT_TRUE(header->isVisibleTo(widget));
    EXPECT_EQ(widget->findChild<QLineEdit*>("SagaInspectorHeaderName")->text(), QStringLiteral("Door"));
    EXPECT_EQ(widget->findChild<QLabel*>("SagaInspectorPath")->text(), QStringLiteral("Scene  /  Root  /  Door"));
    EXPECT_TRUE(widget->findChild<QToolButton*>("SagaInspectorSettingsTab")->isChecked());
    EXPECT_NE(widget->findChild<QToolButton*>("SagaInspectorBlocksTab"), nullptr);
    // Position, rotation and size wait under one line.
    auto* fold = widget->findChild<QAbstractButton*>("SagaInspectorTransformToggle");
    auto* positionX = widget->findChild<QDoubleSpinBox*>("SagaInspectorPositionX");
    ASSERT_NE(fold, nullptr);
    ASSERT_NE(positionX, nullptr);
    EXPECT_FALSE(positionX->isVisibleTo(widget));
    fold->click();
    EXPECT_TRUE(positionX->isVisibleTo(widget));
    auto* shape = widget->findChild<QLabel*>("SagaInspectorMeshRenderer.meshAssetId");
    ASSERT_NE(shape, nullptr);
    EXPECT_EQ(shape->text(), QStringLiteral("Cube"));
    EXPECT_EQ(shape->toolTip(), QStringLiteral("saga.primitive.cube.mesh"));
    EXPECT_EQ(widget->findChild<QLineEdit*>("SagaInspectorMeshRenderer.meshAssetId"), nullptr)
        << "Saga Studio does not ask for an asset id";
    EXPECT_EQ(widget->findChild<QLabel*>("SagaInspectorBehaviorAttachment.attachmentId"), nullptr)
        << "the script is named once";
    for (auto* label : widget->findChildren<QLabel*>())
        EXPECT_FALSE(label->text().contains(QStringLiteral("://")) || label->text().startsWith(QLatin1Char('[')) ||
                     label->text().startsWith(QLatin1Char('{')))
            << label->text().toStdString() << " is engine wording";
    EXPECT_EQ(widget->findChild<QToolButton*>("SagaInspectorAddComponent")->text(), QStringLiteral("Add to Object"));
    // Renaming in the header renames the object.
    auto* name = widget->findChild<QLineEdit*>("SagaInspectorHeaderName");
    name->setText(QStringLiteral("Front Door"));
    Q_EMIT name->editingFinished();
    EXPECT_EQ(fixture.workspace.ActiveScene()->FindEntity("door")->name, "Front Door");
    journal.Undo();
    QApplication::processEvents();

    inspector.SetDetail(SagaEditor::InspectorDetail::Complete);
    EXPECT_EQ(widget->findChild<QToolButton*>("SagaInspectorAddComponent")->text(), QStringLiteral("Add Component"));
    EXPECT_NE(widget->findChild<QLineEdit*>("SagaInspectorBehaviorAttachment.behaviorModuleId"), nullptr);
    inspector.OnShutdown();
}

TEST(QtAuthoringPanelsTests, CoopDoorLinksTwoDistinctScenePlatesAndUndoesOneLink)
{
    (void)Application();
    Fixture fixture;
    SagaEditor::SelectionManager selection;
    SagaEditor::UndoRedoStack journal;
    const auto items = SagaEditor::SagaKitItems();
    const auto plate = std::find_if(items.begin(), items.end(),
        [](const auto& item) { return item.key == "saga/coop-plate"; });
    const auto door = std::find_if(items.begin(), items.end(),
        [](const auto& item) { return item.key == "saga/coop-door"; });
    ASSERT_NE(plate, items.end());
    ASSERT_NE(door, items.end());
    const auto a = SagaEditor::PlaceKitItem(fixture.workspace, journal, *plate, std::nullopt);
    const auto b = SagaEditor::PlaceKitItem(fixture.workspace, journal, *plate, std::nullopt);
    const auto gate = SagaEditor::PlaceKitItem(fixture.workspace, journal, *door, std::nullopt);
    ASSERT_TRUE(a.entityId) << a.failure;
    ASSERT_TRUE(b.entityId) << b.failure;
    ASSERT_TRUE(gate.entityId) << gate.failure;
    SagaEditor::InspectorPanel inspector;
    inspector.SetDocumentWorkspace(&fixture.workspace);
    inspector.SetSelectionManager(&selection);
    inspector.SetUndoRedoStack(&journal);
    inspector.OnInit();
    selection.SetSelection(SagaEditor::SceneSelectionId("main", *gate.entityId));
    inspector.SetDetail(SagaEditor::InspectorDetail::Standard);
    QApplication::processEvents();
    auto* widget = inspector.Widget();
    auto* rule = widget->findChild<QComboBox*>("SagaInspectorSetting.PlayersRequired");
    auto* first = widget->findChild<QComboBox*>("SagaInspectorSetting.FirstPlate");
    auto* second = widget->findChild<QComboBox*>("SagaInspectorSetting.SecondPlate");
    auto* hint = widget->findChild<QLabel*>("SagaInspectorCoopHint");
    ASSERT_TRUE(rule && first && second && hint);
    const auto idA = QString::fromStdString(*a.entityId);
    const auto idB = QString::fromStdString(*b.entityId);
    EXPECT_EQ(rule->currentData().toInt(), 2);
    EXPECT_EQ(first->count(), 3); // Two plates and the empty choice.
    ASSERT_GT(first->findData(idA), 0);
    first->setCurrentIndex(first->findData(idA));
    QApplication::processEvents();
    EXPECT_EQ(second->findData(idA), -1);
    ASSERT_GT(second->findData(idB), 0);
    second->setCurrentIndex(second->findData(idB));
    QApplication::processEvents();
    EXPECT_TRUE(hint->text().contains("One player on each plate"));
    ASSERT_TRUE(fixture.workspace.SaveAll());
    const auto& components = fixture.workspace.ActiveScene()->FindEntity(*gate.entityId)->components;
    const auto behavior = std::find_if(components.begin(), components.end(),
        [](const auto& item) { return item.type == "BehaviorAttachment"; });
    ASSERT_NE(behavior, components.end());
    EXPECT_NE(behavior->canonicalProperties.find("\"FirstPlate\":\"" + *a.entityId + "\""), std::string::npos);
    EXPECT_NE(behavior->canonicalProperties.find("\"SecondPlate\":\"" + *b.entityId + "\""), std::string::npos);
    journal.Undo();
    QApplication::processEvents();
    EXPECT_EQ(first->currentData().toString(), idA);
    EXPECT_TRUE(second->currentData().toString().isEmpty());
    rule->setCurrentIndex(rule->findData(1));
    QApplication::processEvents();
    EXPECT_TRUE(hint->text().contains("One player on either plate"));
    inspector.OnShutdown();
}

TEST(QtAuthoringPanelsTests, CoopLinksFollowCopiesAndTravelWithThePart)
{
    (void)Application();
    using namespace SagaEditor;
    Fixture fixture;
    UndoRedoStack journal;
    auto* scene = fixture.workspace.ActiveScene();
    const auto items = SagaKitItems();
    const auto plate = std::find_if(items.begin(), items.end(),
        [](const auto& item) { return item.key == "saga/coop-plate"; });
    const auto door = std::find_if(items.begin(), items.end(),
        [](const auto& item) { return item.key == "saga/coop-door"; });
    ASSERT_NE(plate, items.end());
    ASSERT_NE(door, items.end());
    // Forward references and repeated names are intentional.
    const auto d = PlaceKitItem(fixture.workspace, journal, *door, std::nullopt, KitPlacementAt{{3, 0, 6}});
    const auto a = PlaceKitItem(fixture.workspace, journal, *plate, std::nullopt, KitPlacementAt{{1, 0, 0}});
    const auto b = PlaceKitItem(fixture.workspace, journal, *plate, std::nullopt, KitPlacementAt{{5, 0, 0}});
    ASSERT_TRUE(d.entityId && a.entityId && b.entityId);
    const std::vector<std::string> original{*d.entityId, *a.entityId, *b.entityId};
    ASSERT_TRUE(scene->SetComponentProperty(*d.entityId, "BehaviorAttachment", "instanceConfiguration",
        "{\"FirstPlate\":\"" + *a.entityId + "\",\"SecondPlate\":\"" + *b.entityId +
        "\",\"Note\":\"" + *a.entityId + "\"}"));
    const auto check = [&](const SceneDocument& doc, const std::vector<std::string>& ids)
    {
        ASSERT_EQ(ids.size(), 3u);
        const auto* gate = doc.FindEntity(ids[0]);
        ASSERT_NE(gate, nullptr);
        const auto part = std::find_if(gate->components.begin(), gate->components.end(),
            [](const auto& component) { return component.type == "BehaviorAttachment"; });
        ASSERT_NE(part, gate->components.end());
        const auto& json = part->canonicalProperties;
        EXPECT_NE(json.find("\"FirstPlate\":\"" + ids[1] + "\""), std::string::npos) << json;
        EXPECT_NE(json.find("\"SecondPlate\":\"" + ids[2] + "\""), std::string::npos) << json;
        EXPECT_NE(json.find("\"Note\":\"" + *a.entityId + "\""), std::string::npos);
        EXPECT_EQ(json.find("kitObject"), std::string::npos);
    };
    SelectionManager selection;
    const std::vector<SelectableId> selected{SceneSelectionId("main", *d.entityId),
        SceneSelectionId("main", *a.entityId), SceneSelectionId("main", *b.entityId)};
    HierarchyPanel hierarchy;
    hierarchy.SetDocumentWorkspace(&fixture.workspace);
    hierarchy.SetSelectionManager(&selection);
    hierarchy.SetUndoRedoStack(&journal);
    hierarchy.OnInit();
    selection.SetSelection(selected);
    auto* duplicate = hierarchy.Widget()->findChild<QAction*>("saga.hierarchy.duplicate");
    ASSERT_NE(duplicate, nullptr);
    duplicate->trigger();
    QApplication::processEvents();
    std::vector<std::string> copies;
    for (const auto id : selection.GetAll())
        for (const auto& entity : scene->Entities())
            if (SceneSelectionId("main", entity.entityId) == id) copies.push_back(entity.entityId);
    hierarchy.OnShutdown();
    ASSERT_EQ(copies.size(), 3u);
    EXPECT_NE(copies.front(), original.front());
    check(*scene, copies);
    check(*scene, original);
    journal.Undo();
    for (const auto& id : copies) EXPECT_EQ(scene->FindEntity(id), nullptr);
    journal.Redo();
    check(*scene, copies);
    SceneDocumentTransaction edit(*scene, journal);
    const auto partial = edit.DuplicateEntities({*d.entityId, *b.entityId});
    ASSERT_EQ(partial.size(), 2u);
    check(*scene, {partial[0], *a.entityId, partial[1]});

    const auto bag = fixture.root / "MyKit";
    EXPECT_NE(SaveToBackpack(fixture.workspace, *d.entityId, "Alone", bag).find(*a.entityId), std::string::npos);
    EXPECT_FALSE(fs::exists(bag));
    KitPanel kit;
    kit.SetDocumentWorkspace(&fixture.workspace);
    kit.SetUndoRedoStack(&journal);
    kit.SetSelectionManager(&selection);
    kit.SetBackpackFolder(bag);
    kit.SetSagaAssetsFolder(fixture.root / "Assets");
    kit.OnInit();
    selection.SetSelection(selected);
    auto* save = kit.Widget()->findChild<QToolButton*>("SagaKitSave");
    ASSERT_NE(save, nullptr);
    save->click();
    kit.OnShutdown();
    const auto parts = LoadBackpack(bag);
    ASSERT_EQ(parts.size(), 1u);
    const auto shared = fixture.root / "Room.sagapart";
    ASSERT_EQ(ExportSavedPart(parts.front(), shared), "");

    Fixture other;
    UndoRedoStack history;
    auto* destination = other.workspace.ActiveScene();
    // Create a collision with the source id before importing into a second project.
    ASSERT_TRUE(PlaceKitItem(other.workspace, history, *plate, std::nullopt).entityId);
    const auto imported = other.root / "MyKit";
    std::ifstream stream(shared, std::ios::binary);
    std::string broken{std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>()};
    const auto target = broken.find("\"kitObject\"");
    ASSERT_NE(target, std::string::npos);
    broken.replace(target, 11, "\"notALink\"");
    Write(other.root / "Bad.sagapart", broken);
    EXPECT_FALSE(ImportPartFile(other.root / "Bad.sagapart", imported).empty());
    EXPECT_FALSE(fs::exists(imported));
    ASSERT_EQ(ImportPartFile(shared, imported), "");
    const auto rooms = LoadBackpack(imported);
    ASSERT_EQ(rooms.size(), 1u);
    const auto placed = PlaceKitItem(other.workspace, history, rooms.front(), std::nullopt, KitPlacementAt{{10, 0, 0}});
    ASSERT_TRUE(placed.entityId) << placed.failure;
    const auto children = [&](const std::string& id)
    {
        std::vector<std::string> ids;
        for (const auto& entity : destination->Entities())
            if (entity.parentEntityId == id) ids.push_back(entity.entityId);
        return ids;
    };
    const auto first = children(*placed.entityId);
    ASSERT_EQ(first.size(), 3u);
    EXPECT_NE(first[1], *a.entityId);
    check(*destination, first);
    EXPECT_DOUBLE_EQ(destination->FindEntity(first[2])->transform->position[0] -
                     destination->FindEntity(first[1])->transform->position[0], 4.0);
    SceneDocumentTransaction second(*destination, history);
    const auto copy = second.DuplicateEntity(*placed.entityId);
    ASSERT_TRUE(copy);
    const auto next = children(*copy);
    ASSERT_TRUE(other.workspace.SaveAll());
    ASSERT_TRUE(destination->Reload());
    check(*destination, first);
    check(*destination, next);
}

TEST(QtAuthoringPanelsTests, InspectorShowsABehaviorsSettingsForThisObject)
{
    (void)Application();
    Fixture fixture;
    SagaEditor::SelectionManager selection;
    SagaEditor::UndoRedoStack journal;
    SagaEditor::InspectorPanel inspector;
    inspector.SetDocumentWorkspace(&fixture.workspace);
    inspector.SetSelectionManager(&selection);
    inspector.SetUndoRedoStack(&journal);
    inspector.OnInit();
    selection.SetSelection(SagaEditor::SceneSelectionId("main", "door"));
    ASSERT_EQ(inspector.AddBehavior("door opener"), "");
    SagaEditor::CSharpSourceDocument* script = nullptr;
    for (const auto& candidate : fixture.workspace.Scripts())
        if (candidate->Snapshot().canonicalSourcePath.stem() == "DoorOpener") script = candidate.get();
    ASSERT_NE(script, nullptr);
    ASSERT_TRUE(script->ReplaceText(R"cs(using SagaEngine.Scripting;

public sealed class DoorOpener : SagaBehavior
{
    /// <summary>Measured from where the door stands closed.</summary>
    [SagaSetting("m", Min = 0, Max = 10)]
    public float OpeningDistance = 3;
}
)cs"));
    inspector.SetDetail(SagaEditor::InspectorDetail::Standard);
    QApplication::processEvents();
    auto* widget = inspector.Widget();
    auto* distance = widget->findChild<QDoubleSpinBox*>("SagaInspectorSetting.OpeningDistance");
    ASSERT_NE(distance, nullptr) << "the setting shows under its behavior";
    EXPECT_EQ(widget->findChild<QLabel*>("SagaInspectorSetting.OpeningDistanceLabel")->text(),
              QStringLiteral("Opening distance"));
    EXPECT_DOUBLE_EQ(distance->value(), 3.0);
    EXPECT_EQ(distance->suffix(), QStringLiteral(" m"));
    EXPECT_NE(widget->findChild<QSlider*>("SagaInspectorSetting.OpeningDistanceSlider"), nullptr);
    auto* reset = widget->findChild<QToolButton*>("SagaInspectorSetting.OpeningDistanceReset");
    ASSERT_NE(reset, nullptr);
    EXPECT_FALSE(reset->isVisibleTo(widget)) << "nothing to reset while the default is used";
    EXPECT_FALSE(widget->findChild<QLabel*>("SagaInspectorSetting.OpeningDistanceDefault")->isVisibleTo(widget));

    // A changed value is this object's own; the script keeps its default.
    distance->setValue(2.0);
    QApplication::processEvents();
    const auto own = [&]
    {
        const auto& components = fixture.workspace.ActiveScene()->FindEntity("door")->components;
        return std::find_if(components.begin(), components.end(),
            [](const auto& component) { return component.type == "BehaviorAttachment"; })->canonicalProperties;
    };
    EXPECT_NE(own().find("\"OpeningDistance\":2"), std::string::npos) << own();
    EXPECT_NE(script->Text().find("OpeningDistance = 3;"), std::string::npos);
    EXPECT_TRUE(reset->isVisibleTo(widget));
    EXPECT_EQ(widget->findChild<QLabel*>("SagaInspectorSetting.OpeningDistanceDefault")->text(),
              QStringLiteral("Default 3 m"));
    reset->click();
    QApplication::processEvents();
    EXPECT_EQ(own().find("OpeningDistance"), std::string::npos) << own();
    EXPECT_DOUBLE_EQ(distance->value(), 3.0);
    inspector.OnShutdown();
}

TEST(QtAuthoringPanelsTests, TwoObjectsWithOneBehaviorShowEachTheirOwnValue)
{
    (void)Application();
    Fixture fixture;
    SagaEditor::SelectionManager selection;
    SagaEditor::UndoRedoStack journal;
    SagaEditor::InspectorPanel inspector;
    inspector.SetDocumentWorkspace(&fixture.workspace);
    inspector.SetSelectionManager(&selection);
    inspector.SetUndoRedoStack(&journal);
    inspector.OnInit();
    selection.SetSelection(SagaEditor::SceneSelectionId("main", "door"));
    ASSERT_EQ(inspector.AddBehavior("door opener"), "");
    SagaEditor::CSharpSourceDocument* script = nullptr;
    for (const auto& candidate : fixture.workspace.Scripts())
        if (candidate->Snapshot().canonicalSourcePath.stem() == "DoorOpener") script = candidate.get();
    ASSERT_NE(script, nullptr);
    ASSERT_TRUE(script->ReplaceText(R"cs(using SagaEngine.Scripting;

public sealed class DoorOpener : SagaBehavior
{
    [SagaSetting("m", Min = 0, Max = 10)]
    public float OpeningDistance = 3;
}
)cs"));
    std::optional<std::string> second;
    {
        SagaEditor::SceneDocumentTransaction edit(*fixture.workspace.ActiveScene(), journal);
        ASSERT_TRUE(edit.RenameEntity("door", "Door A"));
        second = edit.DuplicateEntity("door");
        ASSERT_TRUE(second.has_value());
        ASSERT_TRUE(edit.RenameEntity(*second, "Door B"));
    }
    inspector.SetDetail(SagaEditor::InspectorDetail::Standard);
    selection.SetSelection(SagaEditor::SceneSelectionId("main", "door"));
    QApplication::processEvents();
    auto* widget = inspector.Widget();
    ASSERT_NE(widget->findChild<QLabel*>("SagaInspectorSettingUsers"), nullptr);
    auto* table = widget->findChild<QWidget*>("SagaInspectorSettingsByObject");
    auto* note = widget->findChild<QLabel*>("SagaInspectorSettingScopeText");
    ASSERT_TRUE(table && note);
    EXPECT_FALSE(table->isVisibleTo(widget)) << "nothing to compare while both keep the default";
    EXPECT_EQ(note->text(), QStringLiteral("The shared behavior stays unchanged."));

    auto* distance = widget->findChild<QDoubleSpinBox*>("SagaInspectorSetting.OpeningDistance");
    ASSERT_NE(distance, nullptr);
    distance->setValue(2.0);
    QApplication::processEvents();
    table = widget->findChild<QWidget*>("SagaInspectorSettingsByObject");
    ASSERT_NE(table, nullptr);
    EXPECT_TRUE(table->isVisibleTo(widget));
    auto* title = table->findChild<QLabel*>("SagaInspectorByObjectTitle.OpeningDistance");
    ASSERT_NE(title, nullptr);
    EXPECT_EQ(title->text(), QStringLiteral("OPENING DISTANCE BY OBJECT"));
    QStringList rows;
    for (auto* row : table->findChildren<QFrame*>("SagaInspectorByObjectRow"))
        rows << row->findChild<QToolButton*>("SagaInspectorByObjectName")->text() + QLatin1Char(' ') +
                    row->findChild<QLabel*>("SagaInspectorByObjectSource")->text() + QLatin1Char(' ') +
                    row->findChild<QLabel*>("SagaInspectorByObjectValue")->text();
    EXPECT_EQ(rows, (QStringList{"Door A Custom 2 m", "Door B Default 3 m"}));

    auto* scope = widget->findChild<QComboBox*>("SagaInspectorSettingScope");
    ASSERT_NE(scope, nullptr);
    scope->setCurrentIndex(1);
    note = widget->findChild<QLabel*>("SagaInspectorSettingScopeText");
    EXPECT_TRUE(note->text().startsWith("Changes go into the script"));

    // A name selects that object.
    for (auto* row : table->findChildren<QFrame*>("SagaInspectorByObjectRow"))
        if (row->property("sagaEntity").toString().toStdString() == *second)
            row->findChild<QToolButton*>("SagaInspectorByObjectName")->click();
    QApplication::processEvents();
    ASSERT_EQ(selection.GetAll().size(), 1u);
    EXPECT_EQ(selection.GetAll().front(), SagaEditor::SceneSelectionId("main", *second));
    inspector.OnShutdown();
}

TEST(QtAuthoringPanelsTests, ABehaviorsSettingsLinkToTheirLineOfCSharp)
{
    (void)Application();
    Fixture fixture;
    SagaEditor::SelectionManager selection;
    SagaEditor::UndoRedoStack journal;
    SagaEditor::InspectorPanel inspector;
    const SagaEditor::CSharpSourceDocument* opened = nullptr;
    std::uint32_t openedLine = 0;
    inspector.SetOpenScriptHandler([&](SagaEditor::CSharpSourceDocument& script) { opened = &script; openedLine = 0; });
    inspector.SetOpenScriptLineHandler([&](SagaEditor::CSharpSourceDocument& script, std::uint32_t line)
    {
        opened = &script;
        openedLine = line;
    });
    inspector.SetDocumentWorkspace(&fixture.workspace);
    inspector.SetSelectionManager(&selection);
    inspector.SetUndoRedoStack(&journal);
    inspector.OnInit();
    selection.SetSelection(SagaEditor::SceneSelectionId("main", "door"));
    ASSERT_EQ(inspector.AddBehavior("door opener"), "");
    SagaEditor::CSharpSourceDocument* script = nullptr;
    for (const auto& candidate : fixture.workspace.Scripts())
        if (candidate->Snapshot().canonicalSourcePath.stem() == "DoorOpener") script = candidate.get();
    ASSERT_NE(script, nullptr);
    ASSERT_TRUE(script->ReplaceText(R"cs(using SagaEngine.Scripting;

public sealed class DoorOpener : SagaBehavior
{
    [SagaSetting("m", Min = 0, Max = 10)]
    public float OpeningDistance = 3;
    [SagaSetting("m/s", Min = 0, Max = 10)]
    public float Speed = 3;
}
)cs"));
    inspector.SetDetail(SagaEditor::InspectorDetail::Standard);
    QApplication::processEvents();
    auto* widget = inspector.Widget();
    auto* file = widget->findChild<QToolButton*>("SagaInspectorSourceFile");
    auto* line = widget->findChild<QToolButton*>("SagaInspectorSourceLine");
    ASSERT_NE(file, nullptr);
    ASSERT_NE(line, nullptr);
    EXPECT_EQ(file->text(), QStringLiteral("DoorOpener.cs"));
    EXPECT_EQ(line->text(), QStringLiteral("Line 6")) << "the first setting's field";

    // The line follows the setting being worked on.
    widget->resize(320, 600);
    widget->show();
    widget->activateWindow();
    auto* speed = widget->findChild<QDoubleSpinBox*>("SagaInspectorSetting.Speed");
    ASSERT_NE(speed, nullptr);
    speed->setFocus();
    QApplication::processEvents();
    EXPECT_EQ(line->text(), QStringLiteral("Line 8"));
    line->click();
    EXPECT_EQ(opened, script);
    EXPECT_EQ(openedLine, 8u) << "the line opens the C# there";
    file->click();
    EXPECT_EQ(opened, script);
    EXPECT_EQ(openedLine, 0u) << "the file opens the C# as it is";
    inspector.OnShutdown();
}

TEST(QtAuthoringPanelsTests, TechnicalDetailsListTheScriptsSymbolsBesideItsCode)
{
    (void)Application();
    Fixture fixture;
    SagaEditor::SelectionManager selection;
    SagaEditor::UndoRedoStack journal;
    SagaEditor::InspectorPanel inspector;
    inspector.SetOpenScriptHandler([](SagaEditor::CSharpSourceDocument&) {});
    inspector.SetDocumentWorkspace(&fixture.workspace);
    inspector.SetSelectionManager(&selection);
    inspector.SetUndoRedoStack(&journal);
    inspector.OnInit();
    selection.SetSelection(SagaEditor::SceneSelectionId("main", "door"));
    ASSERT_EQ(inspector.AddBehavior("door opener"), "");
    SagaEditor::CSharpSourceDocument* script = nullptr;
    for (const auto& candidate : fixture.workspace.Scripts())
        if (candidate->Snapshot().canonicalSourcePath.stem() == "DoorOpener") script = candidate.get();
    ASSERT_NE(script, nullptr);
    ASSERT_TRUE(script->ReplaceText(R"cs(using SagaEngine.Scripting;

public sealed class DoorOpener : SagaBehavior
{
    private bool closed = true;

    public void OnStart()
    {
    }

    public override void OnUpdate(float deltaTime)
    {
        Self.Rotate(0, 90 * deltaTime, 0);
    }
}
)cs"));
    SagaEditor::CodeBoxPanel codeBox;
    codeBox.SetUndoRedoStack(&journal);
    codeBox.SetDocumentWorkspace(&fixture.workspace);
    codeBox.OnInit();
    codeBox.OpenScript(*script);
    auto* widget = codeBox.Widget();
    widget->resize(900, 420);
    widget->show();
    widget->activateWindow();
    auto* symbols = widget->findChild<QWidget*>("CodeBoxSymbols");
    auto* list = widget->findChild<QListWidget*>("CodeBoxSymbolList");
    auto* filter = widget->findChild<QLineEdit*>("CodeBoxSymbolFilter");
    auto* editor = widget->findChild<QPlainTextEdit*>("CodeBoxCSharpEditor");
    ASSERT_NE(symbols, nullptr);
    ASSERT_NE(list, nullptr);
    ASSERT_NE(filter, nullptr);
    ASSERT_NE(editor, nullptr);

    codeBox.SetPresentation("code", "low", false);
    QApplication::processEvents();
    EXPECT_TRUE(symbols->isHidden()) << "Saga Studio keeps the code alone";

    codeBox.SetPresentation("code", "low", true);
    QApplication::processEvents();
    ASSERT_FALSE(symbols->isHidden()) << "technical details list the symbols";
    QStringList rows;
    for (int row = 0; row < list->count(); ++row)
        rows << QStringLiteral("%1 %2").arg(list->item(row)->text()).arg(list->item(row)->data(Qt::UserRole + 1).toInt());
    EXPECT_EQ(rows, (QStringList{"DoorOpener 3", "closed 5", "OnStart() 7", "OnUpdate(float) 11"}));

    // A row takes the code to its line.
    list->setFocus();
    list->setCurrentRow(3);
    Q_EMIT list->itemActivated(list->item(3));
    QApplication::processEvents();
    EXPECT_EQ(editor->textCursor().blockNumber() + 1, 11);
    EXPECT_TRUE(editor->hasFocus());
    // The list follows the caret.
    editor->setTextCursor(QTextCursor(editor->document()->findBlockByNumber(6)));
    QApplication::processEvents();
    ASSERT_NE(list->currentItem(), nullptr);
    EXPECT_EQ(list->currentItem()->text(), QStringLiteral("OnStart()"));

    // Ctrl+T (and Go to Symbol in File) puts the keyboard in the filter.
    codeBox.RequestSymbols();
    EXPECT_TRUE(filter->hasFocus());
    filter->setText(QStringLiteral("upd"));
    int shown = 0;
    for (int row = 0; row < list->count(); ++row) shown += list->item(row)->isHidden() ? 0 : 1;
    EXPECT_EQ(shown, 1);
    Q_EMIT filter->returnPressed();
    EXPECT_EQ(editor->textCursor().blockNumber() + 1, 11) << "Enter goes to the first match";

    // Typing reads the list again.
    editor->moveCursor(QTextCursor::End);
    editor->insertPlainText("// end\n");
    auto text = editor->toPlainText();
    text.replace(QStringLiteral("public void OnStart()"), QStringLiteral("public void OnBegin()"));
    editor->setPlainText(text);
    for (int wait = 0; wait < 40; ++wait)
    {
        QApplication::processEvents(QEventLoop::AllEvents, 10);
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    bool renamed = false;
    for (int row = 0; row < list->count(); ++row) renamed = renamed || list->item(row)->text() == QStringLiteral("OnBegin()");
    EXPECT_TRUE(renamed);
    codeBox.OnShutdown();
    inspector.OnShutdown();
}

TEST(QtAuthoringPanelsTests, TechnicalDetailsSayWhereABehaviorsCodeComesFrom)
{
    (void)Application();
    Fixture fixture;
    SagaEditor::SelectionManager selection;
    SagaEditor::UndoRedoStack journal;
    SagaEditor::InspectorPanel inspector;
    SagaEditor::CSharpSourceDocument* asked = nullptr;
    std::string askedSymbol;
    inspector.SetOpenScriptHandler([](SagaEditor::CSharpSourceDocument&) {});
    inspector.SetFindReferencesHandler([&](SagaEditor::CSharpSourceDocument& script, const std::string& symbol)
    {
        asked = &script;
        askedSymbol = symbol;
    });
    inspector.SetDocumentWorkspace(&fixture.workspace);
    inspector.SetSelectionManager(&selection);
    inspector.SetUndoRedoStack(&journal);
    inspector.OnInit();
    selection.SetSelection(SagaEditor::SceneSelectionId("main", "door"));
    ASSERT_EQ(inspector.AddBehavior("door opener"), "");
    SagaEditor::CSharpSourceDocument* script = nullptr;
    for (const auto& candidate : fixture.workspace.Scripts())
        if (candidate->Snapshot().canonicalSourcePath.stem() == "DoorOpener") script = candidate.get();
    ASSERT_NE(script, nullptr);
    ASSERT_TRUE(script->ReplaceText("using SagaEngine.Scripting;\n\npublic sealed class DoorOpener : SagaBehavior\n{\n}\n"));
    auto* widget = inspector.Widget();

    inspector.SetDetail(SagaEditor::InspectorDetail::Standard);
    QApplication::processEvents();
    EXPECT_EQ(widget->findChild<QWidget*>("SagaInspectorSource"), nullptr) << "Saga Studio keeps its own link";

    inspector.SetDetail(SagaEditor::InspectorDetail::Complete);
    QApplication::processEvents();
    auto* origin = widget->findChild<QLabel*>("SagaInspectorSourceOrigin");
    auto* users = widget->findChild<QLabel*>("SagaInspectorSourceUsers");
    auto* references = widget->findChild<QToolButton*>("SagaInspectorFindReferences");
    ASSERT_TRUE(origin && users && references);
    EXPECT_EQ(origin->text(), QStringLiteral("C#  /  Project"));
    EXPECT_EQ(users->text(), QStringLiteral("Attached to 1 object"));
    references->click();
    EXPECT_EQ(asked, script);
    EXPECT_EQ(askedSymbol, "DoorOpener");
    inspector.OnShutdown();

    // The Code Box puts the caret on the type; without code help it says so.
    SagaEditor::CodeBoxPanel codeBox;
    codeBox.SetUndoRedoStack(&journal);
    codeBox.SetDocumentWorkspace(&fixture.workspace);
    codeBox.OnInit();
    codeBox.OpenScript(*script);
    EXPECT_FALSE(codeBox.FindReferences("DoorOpener"));
    auto* editor = codeBox.Widget()->findChild<QPlainTextEdit*>("CodeBoxCSharpEditor");
    auto* state = codeBox.Widget()->findChild<QLabel*>("CodeBoxState");
    ASSERT_TRUE(editor && state);
    EXPECT_EQ(editor->textCursor().blockNumber() + 1, 3);
    EXPECT_EQ(editor->textCursor().positionInBlock(), static_cast<int>(std::string("public sealed class ").size()));
    EXPECT_EQ(state->text(), QStringLiteral("Find references waits for code help to start"));
    codeBox.OnShutdown();
}

TEST(QtAuthoringPanelsTests, ADistanceSettingShowsItsRangeInTheScene)
{
    (void)Application();
    Fixture fixture;
    SagaEditor::SelectionManager selection;
    SagaEditor::UndoRedoStack journal;
    SagaEditor::InspectorPanel inspector;
    std::string ringEntity;
    std::optional<float> ringMeters;
    inspector.SetShowRangeHandler([&](const std::string& entity, std::optional<float> meters)
    {
        ringEntity = entity;
        ringMeters = meters;
    });
    inspector.SetDocumentWorkspace(&fixture.workspace);
    inspector.SetSelectionManager(&selection);
    inspector.SetUndoRedoStack(&journal);
    inspector.OnInit();
    selection.SetSelection(SagaEditor::SceneSelectionId("main", "door"));
    ASSERT_EQ(inspector.AddBehavior("door opener"), "");
    SagaEditor::CSharpSourceDocument* script = nullptr;
    for (const auto& candidate : fixture.workspace.Scripts())
        if (candidate->Snapshot().canonicalSourcePath.stem() == "DoorOpener") script = candidate.get();
    ASSERT_NE(script, nullptr);
    ASSERT_TRUE(script->ReplaceText(R"cs(using SagaEngine.Scripting;

public sealed class DoorOpener : SagaBehavior
{
    [SagaSetting("m", Min = 0, Max = 10)]
    public float OpeningDistance = 3;
    [SagaSetting("m/s", Min = 0, Max = 10)]
    public float Speed = 3;
}
)cs"));
    inspector.SetDetail(SagaEditor::InspectorDetail::Standard);
    QApplication::processEvents();
    auto* widget = inspector.Widget();
    auto* shown = widget->findChild<QCheckBox*>("SagaInspectorSetting.OpeningDistanceRange");
    ASSERT_NE(shown, nullptr) << "a distance can be seen in the scene";
    EXPECT_EQ(widget->findChild<QCheckBox*>("SagaInspectorSetting.SpeedRange"), nullptr)
        << "a speed is not a distance";
    EXPECT_TRUE(shown->isChecked()) << "the first distance shows at first";
    EXPECT_EQ(ringEntity, "door");
    ASSERT_TRUE(ringMeters.has_value());
    EXPECT_FLOAT_EQ(*ringMeters, 3.0f);

    widget->findChild<QDoubleSpinBox*>("SagaInspectorSetting.OpeningDistance")->setValue(4.5);
    QApplication::processEvents();
    ASSERT_TRUE(ringMeters.has_value());
    EXPECT_FLOAT_EQ(*ringMeters, 4.5f) << "the ring follows the value";

    shown->click();
    EXPECT_FALSE(ringMeters.has_value()) << "turned off, the ring goes";
    shown->click();
    ASSERT_TRUE(ringMeters.has_value());

    selection.ClearSelection();
    QApplication::processEvents();
    EXPECT_FALSE(ringMeters.has_value()) << "nothing selected, nothing drawn";
    inspector.OnShutdown();
}

TEST(QtAuthoringPanelsTests, InspectorReadsAddressesAsWords)
{
    (void)Application();
    Fixture fixture;
    SagaEditor::SelectionManager selection;
    SagaEditor::UndoRedoStack journal;
    SagaEditor::InspectorPanel inspector;
    inspector.SetDocumentWorkspace(&fixture.workspace);
    inspector.SetSelectionManager(&selection);
    inspector.SetUndoRedoStack(&journal);
    inspector.OnInit();
    selection.SetSelection(SagaEditor::SceneSelectionId("main", "door"));
    ASSERT_EQ(inspector.AddBehavior("door opener"), "");
    ASSERT_TRUE(journal.CanUndo());
    {
        SagaEditor::SceneDocumentTransaction transaction(*fixture.workspace.ActiveScene(), journal);
        ASSERT_TRUE(transaction.SetComponentProperty("door", "BehaviorAttachment", "requiredCapabilities",
            R"(["Gameplay.State.ReadWrite","World.Transform.ReadWrite","Gameplay.Input.Read"])"));
    }
    QApplication::processEvents();
    auto* widget = inspector.Widget();

    inspector.SetDetail(SagaEditor::InspectorDetail::Standard);
    auto* script = widget->findChild<QLabel*>("SagaInspectorTitleBehaviorAttachment");
    ASSERT_NE(script, nullptr);
    EXPECT_EQ(script->text(), QStringLiteral("Door Opener"));
    EXPECT_EQ(script->toolTip(), QStringLiteral("behavior://project/door-opener"))
        << "the address stays one hover away";
    EXPECT_EQ(widget->findChild<QWidget*>("SagaInspectorBehaviorAttachment.attachmentId"), nullptr)
        << "the behavior is not named a third time";
    auto* uses = widget->findChild<QLabel*>("SagaInspectorBehaviorAttachment.requiredCapabilities");
    ASSERT_NE(uses, nullptr);
    EXPECT_EQ(uses->text(), QStringLiteral("Changes game state and object positions; reads player input"));
    EXPECT_EQ(widget->findChild<QLabel*>("SagaInspectorBehaviorAttachment.instanceConfigurationLabel"), nullptr)
        << "empty settings show nothing";
    for (auto* label : widget->findChildren<QLabel*>())
        EXPECT_FALSE(label->text().contains(QStringLiteral("://")) || label->text().startsWith(QLatin1Char('[')))
            << label->text().toStdString() << " is engine wording";

    inspector.SetDetail(SagaEditor::InspectorDetail::Complete);
    auto* address = widget->findChild<QLineEdit*>("SagaInspectorBehaviorAttachment.behaviorModuleId");
    ASSERT_NE(address, nullptr) << "technical details edit the address itself";
    EXPECT_EQ(address->text(), QStringLiteral("behavior://project/door-opener"));
    inspector.OnShutdown();
}

TEST(QtAuthoringPanelsTests, InspectorAddsEditsAndRemovesComponents)
{
    (void)Application();
    Fixture fixture;
    SagaEditor::SelectionManager selection;
    SagaEditor::UndoRedoStack journal;
    SagaEditor::InspectorPanel inspector;
    inspector.SetDocumentWorkspace(&fixture.workspace);
    inspector.SetSelectionManager(&selection);
    inspector.SetUndoRedoStack(&journal);
    inspector.OnInit();
    selection.SetSelection(SagaEditor::SceneSelectionId("main", "door"));
    auto* widget = inspector.Widget();
    const auto hasLight = [&]
    {
        const auto& components = fixture.workspace.ActiveScene()->FindEntity("door")->components;
        return std::any_of(components.begin(), components.end(),
            [](const auto& component) { return component.type == "DirectionalLight"; });
    };
    auto* add = widget->findChild<QToolButton*>("SagaInspectorAddComponent");
    ASSERT_NE(add, nullptr);
    ASSERT_NE(add->menu(), nullptr);
    auto* addLight = add->menu()->findChild<QAction*>("saga.inspector.add.DirectionalLight");
    ASSERT_NE(addLight, nullptr);
    addLight->trigger();
    QApplication::processEvents();
    ASSERT_TRUE(hasLight());
    EXPECT_EQ(journal.GetUndoLabel(), "Add Component");

    auto* intensity = widget->findChild<QDoubleSpinBox*>("SagaInspectorDirectionalLight.intensity");
    auto* shadows = widget->findChild<QCheckBox*>("SagaInspectorDirectionalLight.castsShadows");
    auto* colorRed = widget->findChild<QDoubleSpinBox*>("SagaInspectorDirectionalLight.color0");
    ASSERT_NE(intensity, nullptr);
    ASSERT_NE(shadows, nullptr);
    ASSERT_NE(colorRed, nullptr);
    EXPECT_DOUBLE_EQ(intensity->value(), 1.0);
    EXPECT_TRUE(shadows->isChecked());

    intensity->setValue(3.0);
    QApplication::processEvents();
    EXPECT_EQ(journal.GetUndoLabel(), "Edit Light") << "Edit menu speaks the creator's words";
    EXPECT_EQ(widget->findChild<QDoubleSpinBox*>("SagaInspectorDirectionalLight.intensity"), intensity)
        << "a value edit keeps the editors in place";
    shadows->setChecked(false);
    colorRed->setValue(0.5);
    QApplication::processEvents();
    const auto light = [&]
    {
        const auto& components = fixture.workspace.ActiveScene()->FindEntity("door")->components;
        return std::find_if(components.begin(), components.end(),
            [](const auto& component) { return component.type == "DirectionalLight"; })->canonicalProperties;
    };
    EXPECT_NE(light().find("\"castsShadows\":false"), std::string::npos) << light();
    EXPECT_NE(light().find("0.5"), std::string::npos) << light();

    journal.Undo();
    QApplication::processEvents();
    EXPECT_DOUBLE_EQ(colorRed->value(), 1.0) << "undo shows the stored value";

    // Remove is in the section's menu, beside its title.
    auto* remove = widget->findChild<QAction*>("saga.inspector.remove.DirectionalLight");
    ASSERT_NE(remove, nullptr);
    remove->trigger();
    QApplication::processEvents();
    EXPECT_FALSE(hasLight());
    EXPECT_EQ(widget->findChild<QDoubleSpinBox*>("SagaInspectorDirectionalLight.intensity"), nullptr);
    inspector.OnShutdown();
}

TEST(QtAuthoringPanelsTests, InspectorNamesComponentsInGameWords)
{
    (void)Application();
    EXPECT_EQ(SagaEditor::ComponentDisplayName("DirectionalLight"), "Light");
    EXPECT_EQ(SagaEditor::ComponentDisplayName("MeshRenderer"), "Shape");
    EXPECT_EQ(SagaEditor::ComponentDisplayName("BehaviorAttachment"), "Behavior");
    EXPECT_EQ(SagaEditor::ComponentDisplayName("ScriptActionBinding"), "Input action");
    EXPECT_EQ(SagaEditor::ComponentDisplayName("SwingDoor"), "Swing door");
    EXPECT_EQ(SagaEditor::ComponentFieldDisplayName("Camera", "nearClip"), "Near clip");
    EXPECT_EQ(SagaEditor::ComponentFieldDisplayName("Pickup", "spawnPointId"), "Spawn point");

    Fixture fixture;
    SagaEditor::SelectionManager selection;
    SagaEditor::UndoRedoStack journal;
    SagaEditor::InspectorPanel inspector;
    inspector.SetDocumentWorkspace(&fixture.workspace);
    inspector.SetSelectionManager(&selection);
    inspector.SetUndoRedoStack(&journal);
    inspector.OnInit();
    selection.SetSelection(SagaEditor::SceneSelectionId("main", "door"));
    auto* widget = inspector.Widget();
    widget->findChild<QToolButton*>("SagaInspectorAddComponent")->menu()
        ->findChild<QAction*>("saga.inspector.add.DirectionalLight")->trigger();
    ASSERT_EQ(inspector.AddBehavior("door opener"), "");
    QApplication::processEvents();

    auto* light = widget->findChild<QLabel*>("SagaInspectorTitleDirectionalLight");
    ASSERT_NE(light, nullptr);
    EXPECT_EQ(light->text(), QStringLiteral("Light")) << "same word as the Add Component menu";
    EXPECT_TRUE(light->toolTip().contains(QStringLiteral("DirectionalLight")))
        << "the engine type is one hover away for script writers";
    auto* behavior = widget->findChild<QLabel*>("SagaInspectorTitleBehaviorAttachment");
    ASSERT_NE(behavior, nullptr);
    EXPECT_EQ(behavior->text(), QStringLiteral("Door Opener")) << "titled with the script it runs";
    auto* brightness = widget->findChild<QLabel*>("SagaInspectorDirectionalLight.intensityLabel");
    ASSERT_NE(brightness, nullptr);
    EXPECT_EQ(brightness->text(), QStringLiteral("Brightness"));
    EXPECT_EQ(brightness->toolTip(), QStringLiteral("intensity"));
    auto* shadows = widget->findChild<QLabel*>("SagaInspectorDirectionalLight.castsShadowsLabel");
    ASSERT_NE(shadows, nullptr);
    EXPECT_EQ(shadows->text(), QStringLiteral("Casts shadows"));
    for (auto* label : widget->findChildren<QLabel*>())
        EXPECT_FALSE(label->text() == QStringLiteral("BehaviorAttachment") ||
                     label->text() == QStringLiteral("DirectionalLight") ||
                     label->text() == QStringLiteral("castsShadows"))
            << label->text().toStdString() << " is engine wording";
    inspector.OnShutdown();
}

TEST(QtAuthoringPanelsTests, InspectorFitsANarrowPanelSoEditStaysInReach)
{
    (void)Application();
    Fixture fixture;
    SagaEditor::SelectionManager selection;
    SagaEditor::UndoRedoStack journal;
    SagaEditor::InspectorPanel inspector;
    inspector.SetDocumentWorkspace(&fixture.workspace);
    inspector.SetSelectionManager(&selection);
    inspector.SetUndoRedoStack(&journal);
    inspector.SetOpenScriptHandler([](SagaEditor::CSharpSourceDocument&) {});
    inspector.OnInit();
    // The editor's own look and font, whose padded fields made rows wide.
    const QFont oldFont = QApplication::font();
    SagaEditor::ThemeRegistry themes;
    themes.RegisterBuiltinThemes();
    inspector.Widget()->resize(280, 600);
    inspector.Widget()->show();
    selection.SetSelection(SagaEditor::SceneSelectionId("main", "door"));
    QApplication::processEvents();
    ASSERT_EQ(inspector.AddBehavior("door opener"), "");
    for (int pass = 0; pass < 3; ++pass)
    {
        QApplication::sendPostedEvents();
        QApplication::processEvents();
    }

    // The default side panel is narrow. Every row has to fit it, or the
    // behavior's menu, with Show as blocks and Remove, slides out of sight
    // to the right.
    auto* scroll = inspector.Widget()->findChild<QScrollArea*>();
    ASSERT_NE(scroll, nullptr);
    EXPECT_EQ(scroll->horizontalScrollBar()->maximum(), 0) << "no sideways scrolling in the Inspector";
    auto* more = inspector.Widget()->findChild<QToolButton*>("SagaInspectorSectionMoreBehaviorAttachment");
    ASSERT_NE(more, nullptr);
    EXPECT_TRUE(more->isEnabled());
    const QPoint rightEdge = more->mapTo(scroll->viewport(), QPoint(more->width(), 0));
    EXPECT_LE(rightEdge.x(), scroll->viewport()->width()) << "the menu is visible without scrolling";
    auto* hint = inspector.Widget()->findChild<QLabel*>("SagaInspectorHint");
    ASSERT_NE(hint, nullptr);
    EXPECT_FALSE(hint->isVisible()) << "no 'select an object' hint under a selected object";

    selection.ClearSelection();
    QApplication::processEvents();
    EXPECT_TRUE(hint->isVisible()) << "the hint comes back when nothing is selected";
    inspector.Widget()->hide();
    inspector.OnShutdown();
    qApp->setStyleSheet({});
    QApplication::setFont(oldFont);
}

TEST(QtAuthoringPanelsTests, EachBehaviorChoosesHowDeepItIsWorkedOn)
{
    (void)Application();
    Fixture fixture;
    SagaEditor::SelectionManager selection;
    SagaEditor::UndoRedoStack journal;
    SagaEditor::InspectorPanel inspector;
    inspector.SetDocumentWorkspace(&fixture.workspace);
    inspector.SetSelectionManager(&selection);
    inspector.SetUndoRedoStack(&journal);
    inspector.SetOpenScriptHandler([](SagaEditor::CSharpSourceDocument&) {});
    std::map<std::string, std::string> kept;
    std::vector<std::pair<std::string, bool>> chosen;
    inspector.SetBehaviorDepthHandlers(
        [&kept](const std::string& moduleId) { return kept.contains(moduleId) ? kept[moduleId] : std::string("settings"); },
        [&](SagaEditor::CSharpSourceDocument* script, const std::string& moduleId, const std::string& depth)
        {
            kept[moduleId] = depth;
            chosen.emplace_back(depth, script != nullptr);
        });
    inspector.OnInit();
    selection.SetSelection(SagaEditor::SceneSelectionId("main", "door"));
    QApplication::processEvents();
    ASSERT_EQ(inspector.AddBehavior("door opener"), "");
    QApplication::processEvents();

    auto* root = inspector.Widget();
    EXPECT_EQ(root->findChild<QToolButton*>("SagaInspectorEditBehavior"), nullptr)
        << "the depth choice takes the place of Edit";
    const auto depth = [root](const char* id)
    { return root->findChild<QToolButton*>(QStringLiteral("SagaInspectorBehaviorDepth.%1").arg(QString::fromLatin1(id))); };
    ASSERT_TRUE(depth("settings") && depth("blocks") && depth("code"));
    EXPECT_EQ(depth("code")->text(), QStringLiteral("C#"));
    EXPECT_TRUE(depth("settings")->isChecked()) << "a new behavior starts with its settings";
    EXPECT_TRUE(depth("blocks")->isEnabled()) << "its script is there to open";
    depth("blocks")->click();
    ASSERT_EQ(chosen.size(), 1u);
    EXPECT_EQ(chosen[0], (std::pair<std::string, bool>{"blocks", true}));
    EXPECT_EQ(kept["behavior://project/door-opener"], "blocks");

    // The choice belongs to the behavior: the next look shows it again.
    selection.ClearSelection();
    QApplication::processEvents();
    selection.SetSelection(SagaEditor::SceneSelectionId("main", "door"));
    QApplication::processEvents();
    ASSERT_NE(depth("blocks"), nullptr);
    EXPECT_TRUE(depth("blocks")->isChecked());
    depth("settings")->click();
    EXPECT_EQ(chosen.back().first, "settings");
    inspector.OnShutdown();
}

TEST(QtAuthoringPanelsTests, InspectorNewBehaviorWritesAttachesAndOpensTheScript)
{
    (void)Application();
    Fixture fixture;
    SagaEditor::SelectionManager selection;
    SagaEditor::UndoRedoStack journal;
    SagaEditor::InspectorPanel inspector;
    SagaEditor::CodeBoxPanel codeBox;
    codeBox.SetUndoRedoStack(&journal);
    codeBox.SetDocumentWorkspace(&fixture.workspace);
    codeBox.OnInit();
    inspector.SetDocumentWorkspace(&fixture.workspace);
    inspector.SetSelectionManager(&selection);
    inspector.SetUndoRedoStack(&journal);
    int opened = 0;
    inspector.SetOpenScriptHandler([&](SagaEditor::CSharpSourceDocument& script)
    { ++opened; codeBox.OpenScript(script); });
    inspector.OnInit();
    selection.SetSelection(SagaEditor::SceneSelectionId("main", "door"));
    QApplication::processEvents();

    auto* add = inspector.Widget()->findChild<QToolButton*>("SagaInspectorAddComponent");
    ASSERT_NE(add, nullptr);
    auto* newBehavior = add->menu()->findChild<QAction*>("saga.inspector.add.behavior");
    ASSERT_NE(newBehavior, nullptr);
    EXPECT_TRUE(newBehavior->isEnabled());

    EXPECT_EQ(inspector.AddBehavior("door opener"), "");
    QApplication::processEvents();
    std::ifstream file(fixture.root / "Scripts/DoorOpener.cs", std::ios::binary);
    const std::string source{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
    EXPECT_NE(source.find("public sealed class DoorOpener : SagaBehavior"), std::string::npos) << source;
    const auto& components = fixture.workspace.ActiveScene()->FindEntity("door")->components;
    const auto attachment = std::find_if(components.begin(), components.end(),
        [](const auto& component) { return component.type == "BehaviorAttachment"; });
    ASSERT_NE(attachment, components.end());
    EXPECT_NE(attachment->canonicalProperties.find("behavior://project/door-opener"), std::string::npos);
    EXPECT_NE(attachment->canonicalProperties.find("attachment://door/door-opener"), std::string::npos);
    EXPECT_EQ(journal.GetUndoLabel(), "Add Component");
    EXPECT_EQ(opened, 1);
    auto* selector = codeBox.Widget()->findChild<QTabBar*>(QStringLiteral("CodeBoxScriptTabs"));
    ASSERT_NE(selector, nullptr);
    EXPECT_EQ(selector->tabText(selector->currentIndex()), QStringLiteral("DoorOpener.cs"));

    // An object runs several behaviors: the entry stays on, the same script
    // twice is refused, and a second script gets its own section.
    add = inspector.Widget()->findChild<QToolButton*>("SagaInspectorAddComponent");
    EXPECT_TRUE(add->menu()->findChild<QAction*>("saga.inspector.add.behavior")->isEnabled());
    EXPECT_FALSE(inspector.AddBehavior("door opener").empty());
    EXPECT_FALSE(inspector.AddBehavior("??").empty());
    EXPECT_EQ(inspector.AddBehavior("key holder"), "");
    QApplication::processEvents();
    const auto behaviorCount = [&]
    {
        const auto& now = fixture.workspace.ActiveScene()->FindEntity("door")->components;
        return std::count_if(now.begin(), now.end(),
            [](const auto& component) { return component.type == "BehaviorAttachment"; });
    };
    EXPECT_EQ(behaviorCount(), 2);
    const auto titles = inspector.Widget()->findChildren<QLabel*>("SagaInspectorTitleBehaviorAttachment");
    ASSERT_EQ(titles.size(), 2);
    EXPECT_EQ(titles[0]->text(), QStringLiteral("Door Opener"));
    EXPECT_EQ(titles[1]->text(), QStringLiteral("Key Holder"));

    // Remove takes away that one script and leaves the other.
    const auto removes = inspector.Widget()->findChildren<QAction*>("saga.inspector.remove.BehaviorAttachment");
    ASSERT_EQ(removes.size(), 2);
    removes[1]->trigger();
    QApplication::processEvents();
    EXPECT_EQ(behaviorCount(), 1);
    const auto& left = fixture.workspace.ActiveScene()->FindEntity("door")->components;
    const auto kept = std::find_if(left.begin(), left.end(),
        [](const auto& component) { return component.type == "BehaviorAttachment"; });
    ASSERT_NE(kept, left.end());
    EXPECT_NE(kept->canonicalProperties.find("attachment://door/door-opener"), std::string::npos);
    inspector.OnShutdown();
    codeBox.OnShutdown();
}

TEST(QtAuthoringPanelsTests, HierarchyCardsShowEveryObjectAndFollowTheSelection)
{
    (void)Application();
    Fixture fixture;
    SagaEditor::SelectionManager selection;
    SagaEditor::UndoRedoStack journal;
    SagaEditor::HierarchyPanel hierarchy;
    hierarchy.SetDocumentWorkspace(&fixture.workspace);
    hierarchy.SetSelectionManager(&selection);
    hierarchy.SetUndoRedoStack(&journal);
    hierarchy.OnInit();
    auto* cards = hierarchy.Widget()->findChild<QListWidget*>("SagaHierarchyCards");
    auto* tree = hierarchy.Widget()->findChild<QTreeWidget*>("SagaHierarchyTree");
    ASSERT_NE(cards, nullptr);
    ASSERT_NE(tree, nullptr);
    EXPECT_FALSE(hierarchy.CardView()) << "the tree is the default";
    EXPECT_FALSE(cards->isVisibleTo(hierarchy.Widget()));

    hierarchy.SetCardView(true);
    EXPECT_TRUE(cards->isVisibleTo(hierarchy.Widget()));
    EXPECT_FALSE(tree->isVisibleTo(hierarchy.Widget()));
    ASSERT_EQ(cards->count(), 2) << "nested objects are cards too";
    // Every card is wide enough for a name such as MainCamera; cards used
    // to take the first card's size and cut the rest to "Grou...".
    EXPECT_FALSE(cards->uniformItemSizes());
    EXPECT_GE(cards->gridSize().width(),
        QFontMetrics(cards->font()).horizontalAdvance(QStringLiteral("MainCamera")));
    EXPECT_GE(cards->iconSize().width(), 40);
    const auto door = cards->findItems(QStringLiteral("Door"), Qt::MatchExactly);
    ASSERT_EQ(door.size(), 1);
    EXPECT_FALSE(door.front()->icon().isNull());
    EXPECT_TRUE(door.front()->toolTip().contains(QStringLiteral("inside Root")));

    // A click on a card selects the object everywhere, and back.
    cards->setCurrentItem(door.front());
    EXPECT_EQ(selection.GetPrimary(), SagaEditor::SceneSelectionId("main", "door"));
    selection.SetSelection(SagaEditor::SceneSelectionId("main", "root"));
    ASSERT_EQ(cards->selectedItems().size(), 1);
    EXPECT_EQ(cards->selectedItems().front()->text(), QStringLiteral("Root"));

    // The same Duplicate works on the selected card, and the new card appears.
    auto* duplicate = cards->findChild<QAction*>("saga.hierarchy.duplicate");
    if (!duplicate) duplicate = tree->findChild<QAction*>("saga.hierarchy.duplicate");
    ASSERT_NE(duplicate, nullptr);
    EXPECT_TRUE(cards->actions().contains(duplicate)) << "shortcuts work while the cards have focus";
    cards->setCurrentItem(cards->findItems(QStringLiteral("Door"), Qt::MatchExactly).front());
    duplicate->trigger();
    EXPECT_EQ(cards->count(), 3);
    EXPECT_EQ(cards->findItems(QStringLiteral("Door (1)"), Qt::MatchExactly).size(), 1);

    auto* search = hierarchy.Widget()->findChild<QLineEdit*>();
    ASSERT_NE(search, nullptr);
    search->setText(QStringLiteral("root"));
    EXPECT_FALSE(cards->findItems(QStringLiteral("Root"), Qt::MatchExactly).front()->isHidden());
    EXPECT_TRUE(cards->findItems(QStringLiteral("Door"), Qt::MatchExactly).front()->isHidden());
    search->clear();

    hierarchy.SetCardView(false);
    EXPECT_TRUE(tree->isVisibleTo(hierarchy.Widget()));
    EXPECT_FALSE(cards->isVisibleTo(hierarchy.Widget()));
    hierarchy.OnShutdown();
}

TEST(QtAuthoringPanelsTests, SagaStudioGroupsTheSceneObjectsByWhereTheyLive)
{
    (void)Application();
    Fixture fixture;
    SagaEditor::SelectionManager selection;
    SagaEditor::UndoRedoStack journal;
    auto* scene = fixture.workspace.ActiveScene();
    ASSERT_NE(scene, nullptr);
    {
        SagaEditor::SceneDocumentTransaction edit(*scene, journal);
        const auto preset = [](const char* id) { return SagaEditor::FindSceneObjectPreset(id)->componentsJson; };
        ASSERT_TRUE(edit.CreateEntity("MainCamera", std::nullopt, preset("camera")));
        ASSERT_TRUE(edit.CreateEntity("Sun", std::nullopt, preset("light")));
        ASSERT_TRUE(edit.CreateEntity("Player", std::nullopt, preset("empty")));
    }
    SagaEditor::HierarchyPanel hierarchy;
    hierarchy.SetDocumentWorkspace(&fixture.workspace);
    hierarchy.SetSelectionManager(&selection);
    hierarchy.SetUndoRedoStack(&journal);
    hierarchy.OnInit();
    auto* tree = hierarchy.Widget()->findChild<QTreeWidget*>("SagaHierarchyTree");
    ASSERT_NE(tree, nullptr);
    EXPECT_FALSE(hierarchy.KindGroups()) << "one tree is the default";
    EXPECT_EQ(tree->topLevelItemCount(), 4);

    // The three places show, empty ones too, so an object can go in.
    hierarchy.SetKindGroups(true);
    ASSERT_EQ(tree->topLevelItemCount(), 3);
    const auto group = [&](int index) { return tree->topLevelItem(index); };
    EXPECT_EQ(group(0)->text(0), QStringLiteral("WORLD"));
    EXPECT_EQ(group(1)->text(0), QStringLiteral("SERVER STORAGE"));
    EXPECT_EQ(group(2)->text(0), QStringLiteral("PLAYER TEMPLATE"));
    ASSERT_EQ(group(0)->childCount(), 4) << "an older scene has everything in the world";
    EXPECT_EQ(group(0)->child(0)->text(0), QStringLiteral("Root"));
    EXPECT_EQ(group(0)->child(0)->childCount(), 1) << "Door stays inside Root";
    EXPECT_EQ(group(1)->childCount(), 0);
    EXPECT_EQ(group(2)->childCount(), 0);
    EXPECT_FALSE(group(0)->flags().testFlag(Qt::ItemIsSelectable)) << "a group is a heading, not an object";
    EXPECT_FALSE(group(0)->flags().testFlag(Qt::ItemIsDragEnabled));
    auto* search = hierarchy.Widget()->findChild<QLineEdit*>();
    ASSERT_NE(search, nullptr);
    EXPECT_EQ(search->placeholderText(), QStringLiteral("Find in Main"));

    // The player goes to the template every player gets a copy of.
    {
        SagaEditor::SceneDocumentTransaction edit(*scene, journal);
        ASSERT_TRUE(edit.SetPlace("player", "PlayerTemplate"));
    }
    EXPECT_EQ(journal.GetUndoLabel(), "Move to Player template");
    QApplication::processEvents();
    ASSERT_EQ(tree->topLevelItemCount(), 3);
    EXPECT_EQ(group(0)->childCount(), 3);
    ASSERT_EQ(group(2)->childCount(), 1);
    EXPECT_EQ(group(2)->child(0)->text(0), QStringLiteral("Player"));

    // Choosing an object anywhere still chooses its row.
    selection.SetSelection(SagaEditor::SceneSelectionId("main", "door"));
    ASSERT_EQ(tree->selectedItems().size(), 1);
    EXPECT_EQ(tree->selectedItems().front()->text(0), QStringLiteral("Door"));

    // The search keeps a group only while one of its objects shows.
    search->setText(QStringLiteral("player"));
    EXPECT_TRUE(group(0)->isHidden());
    EXPECT_FALSE(group(2)->isHidden());
    search->setText(QStringLiteral("world"));
    EXPECT_TRUE(group(0)->isHidden()) << "a group's own name finds nothing";
    search->clear();
    EXPECT_FALSE(group(0)->isHidden());

    // One click on a heading shuts its group, and it stays shut when the rows are made again.
    Q_EMIT tree->itemClicked(group(2), 0);
    EXPECT_FALSE(group(2)->isExpanded());
    {
        SagaEditor::SceneDocumentTransaction edit(*scene, journal);
        ASSERT_TRUE(edit.RenameEntity("door", "Front Door"));
    }
    ASSERT_EQ(tree->topLevelItemCount(), 3);
    EXPECT_FALSE(group(2)->isExpanded());
    EXPECT_TRUE(group(0)->isExpanded());
    Q_EMIT tree->itemClicked(group(2), 0);
    EXPECT_TRUE(group(2)->isExpanded());

    // Undo puts the player back in the world.
    journal.Undo();
    journal.Undo();
    QApplication::processEvents();
    EXPECT_EQ(scene->FindEntity("player")->place, "World");

    hierarchy.SetKindGroups(false);
    EXPECT_EQ(tree->topLevelItemCount(), 4);
    EXPECT_EQ(search->placeholderText(), QStringLiteral("Search"));
    hierarchy.OnShutdown();
}

TEST(QtAuthoringPanelsTests, HierarchyRetainsRowsAndCollapsedBranchesDuringTransformEdits)
{
    (void)Application();
    Fixture fixture;
    SagaEditor::SelectionManager selection;
    SagaEditor::HierarchyPanel hierarchy;
    hierarchy.SetDocumentWorkspace(&fixture.workspace);
    hierarchy.SetSelectionManager(&selection);
    hierarchy.OnInit();
    auto* tree = hierarchy.Widget()->findChild<QTreeWidget*>("SagaHierarchyTree");
    auto* cards = hierarchy.Widget()->findChild<QListWidget*>("SagaHierarchyCards");
    ASSERT_NE(tree, nullptr);
    ASSERT_NE(cards, nullptr);
    auto* scene = fixture.workspace.ActiveScene();
    ASSERT_NE(scene, nullptr);
    const auto root = SagaEditor::SceneSelectionId("main", "root");
    selection.SetSelection(root);
    ASSERT_NE(tree->topLevelItem(0), nullptr);
    ASSERT_EQ(cards->count(), 2);
    tree->topLevelItem(0)->setExpanded(false);
    const QPersistentModelIndex branch(tree->model()->index(0, 0));
    const QPersistentModelIndex card(cards->model()->index(0, 0));
    ASSERT_TRUE(branch.isValid());
    ASSERT_TRUE(card.isValid());
    SagaEditor::SceneTransformReadModel pose;
    for (int i = 1; i <= 12; ++i)
    {
        pose.position[0] = i;
        ASSERT_TRUE(scene->SetTransform("door", pose));
    }
    EXPECT_TRUE(branch.isValid());
    EXPECT_TRUE(card.isValid());
    ASSERT_NE(tree->topLevelItem(0), nullptr);
    EXPECT_FALSE(tree->topLevelItem(0)->isExpanded());
    EXPECT_EQ(selection.GetPrimary(), root);
    EXPECT_EQ(tree->selectedItems().size(), 1);
    EXPECT_EQ(cards->selectedItems().size(), 1);

    ASSERT_TRUE(scene->RenameEntity("root", "Entrance"));
    ASSERT_NE(tree->topLevelItem(0), nullptr);
    EXPECT_EQ(tree->topLevelItem(0)->text(0), QStringLiteral("Entrance"));
    const auto doors = cards->findItems(QStringLiteral("Door"), Qt::MatchExactly);
    ASSERT_EQ(doors.size(), 1);
    EXPECT_TRUE(doors.front()->toolTip().contains(QStringLiteral("Entrance")));
    EXPECT_EQ(selection.GetPrimary(), root);
    hierarchy.OnShutdown();
}

TEST(QtAuthoringPanelsTests, HierarchyKeepsThePrimaryAcrossViewsAndRowRebuilds)
{
    (void)Application();
    Fixture fixture;
    SagaEditor::SelectionManager selection;
    SagaEditor::UndoRedoStack journal;
    SagaEditor::HierarchyPanel hierarchy;
    hierarchy.SetDocumentWorkspace(&fixture.workspace);
    hierarchy.SetSelectionManager(&selection);
    hierarchy.SetUndoRedoStack(&journal);
    hierarchy.OnInit();
    auto* tree = hierarchy.Widget()->findChild<QTreeWidget*>("SagaHierarchyTree");
    auto* cards = hierarchy.Widget()->findChild<QListWidget*>("SagaHierarchyCards");
    ASSERT_NE(tree, nullptr);
    ASSERT_NE(cards, nullptr);
    EXPECT_EQ(tree->selectionMode(), QAbstractItemView::ExtendedSelection);
    EXPECT_EQ(cards->selectionMode(), QAbstractItemView::ExtendedSelection);
    const auto root = SagaEditor::SceneSelectionId("main", "root");
    const auto door = SagaEditor::SceneSelectionId("main", "door");
    auto* top = tree->topLevelItem(0);
    ASSERT_NE(top, nullptr);
    ASSERT_NE(top->child(0), nullptr);
    top->child(0)->setSelected(true);
    top->setSelected(true);
    EXPECT_EQ(selection.GetAll(), (std::vector<SagaEditor::SelectableId>{door, root}));
    EXPECT_EQ(cards->selectedItems().size(), 2);
    EXPECT_FALSE(fixture.workspace.ActiveScene()->Snapshot().dirty);

    hierarchy.SetCardView(true);
    auto* duplicate = tree->findChild<QAction*>("saga.hierarchy.duplicate");
    ASSERT_NE(duplicate, nullptr);
    duplicate->trigger();
    EXPECT_FALSE(journal.CanUndo());
    ASSERT_TRUE(fixture.workspace.ActiveScene()->RenameEntity("door", "Gate"));
    EXPECT_EQ(selection.GetPrimary(), door);
    EXPECT_EQ(tree->selectedItems().size(), 2);
    ASSERT_EQ(cards->selectedItems().size(), 2);
    const auto gates = cards->findItems(QStringLiteral("Gate"), Qt::MatchExactly);
    ASSERT_EQ(gates.size(), 1);
    gates.front()->setSelected(false);
    EXPECT_EQ(selection.GetAll(), (std::vector<SagaEditor::SelectableId>{root}));
    EXPECT_EQ(tree->selectedItems().size(), 1);
    selection.ClearSelection();
    EXPECT_TRUE(tree->selectedItems().empty());
    EXPECT_TRUE(cards->selectedItems().empty());
    hierarchy.OnShutdown();
}

TEST(QtAuthoringPanelsTests, HierarchyDeletesOnlyMatchesInOneUndoStepAndPersistsTheResult)
{
    (void)Application();
    Fixture fixture;
    auto* scene = fixture.workspace.ActiveScene();
    ASSERT_NE(scene, nullptr);
    const auto second = scene->DuplicateEntity("door");
    ASSERT_TRUE(second.has_value());
    SagaEditor::SelectionManager selection;
    SagaEditor::UndoRedoStack journal;
    SagaEditor::HierarchyPanel hierarchy;
    hierarchy.SetDocumentWorkspace(&fixture.workspace);
    hierarchy.SetSelectionManager(&selection);
    hierarchy.SetUndoRedoStack(&journal);
    hierarchy.OnInit();
    auto* tree = hierarchy.Widget()->findChild<QTreeWidget*>("SagaHierarchyTree");
    auto* search = hierarchy.Widget()->findChild<QLineEdit*>();
    ASSERT_NE(tree, nullptr);
    ASSERT_NE(search, nullptr);
    auto* selectAll = tree->findChild<QAction*>("saga.hierarchy.select-all");
    auto* remove = tree->findChild<QAction*>("saga.hierarchy.delete");
    ASSERT_NE(selectAll, nullptr);
    ASSERT_NE(remove, nullptr);
    EXPECT_EQ(selectAll->shortcut(), QKeySequence(QKeySequence::SelectAll));
    search->setText(QStringLiteral("dOOr"));
    selectAll->trigger();
    ASSERT_EQ(selection.Count(), 2U);
    EXPECT_FALSE(selection.IsSelected(SagaEditor::SceneSelectionId("main", "root")));
    remove->trigger();
    EXPECT_TRUE(selection.IsEmpty());
    ASSERT_EQ(scene->Entities().size(), 1U);
    EXPECT_NE(scene->FindEntity("root"), nullptr);
    EXPECT_EQ(journal.GetUndoLabel(), "Delete Entities");
    journal.Undo();
    EXPECT_FALSE(journal.CanUndo());
    EXPECT_NE(scene->FindEntity("door"), nullptr);
    EXPECT_NE(scene->FindEntity(*second), nullptr);

    search->setText(QStringLiteral("Root"));
    selectAll->trigger();
    remove->trigger();
    EXPECT_EQ(scene->Entities().size(), 3U) << "a hidden child would be lost";
    EXPECT_FALSE(journal.CanUndo());
    ASSERT_TRUE(journal.CanRedo());
    journal.Redo();
    ASSERT_EQ(scene->Save(), SagaEditor::DocumentSaveStatus::Saved);
    SagaEditor::SceneDocument reopened(fixture.root / "Scene.sagascene");
    ASSERT_TRUE(reopened.Load());
    ASSERT_EQ(reopened.Entities().size(), 1U);
    EXPECT_NE(reopened.FindEntity("root"), nullptr);
    hierarchy.OnShutdown();
}

TEST(QtAuthoringPanelsTests, HierarchySelectsHundredsWithOneNotification)
{
    (void)Application();
    Fixture fixture;
    std::string objects = "[";
    for (int i = 0; i < 512; ++i)
    {
        if (i) objects += ',';
        objects += R"({"name":"Lamp )" + std::to_string(i) + R"(","components":[]})";
    }
    objects += ']';
    ASSERT_TRUE(fixture.workspace.ActiveScene()->CreateEntityTree("root", objects).has_value());
    SagaEditor::SelectionManager selection;
    SagaEditor::HierarchyPanel hierarchy;
    hierarchy.SetDocumentWorkspace(&fixture.workspace);
    hierarchy.SetSelectionManager(&selection);
    hierarchy.OnInit();
    auto* tree = hierarchy.Widget()->findChild<QTreeWidget*>("SagaHierarchyTree");
    auto* cards = hierarchy.Widget()->findChild<QListWidget*>("SagaHierarchyCards");
    auto* search = hierarchy.Widget()->findChild<QLineEdit*>();
    ASSERT_NE(tree, nullptr);
    ASSERT_NE(cards, nullptr);
    ASSERT_NE(search, nullptr);
    hierarchy.SetCardView(true);
    int calls = 0;
    const auto sub = selection.Subscribe([&](const auto&) { ++calls; });
    search->setText(QStringLiteral("Lamp"));
    Q_EMIT search->returnPressed();
    EXPECT_EQ(selection.Count(), 512U);
    EXPECT_EQ(tree->selectedItems().size(), 512);
    EXPECT_EQ(cards->selectedItems().size(), 512);
    Q_EMIT search->returnPressed();
    EXPECT_EQ(calls, 1);
    search->setText(QStringLiteral("no matching object"));
    Q_EMIT search->returnPressed();
    EXPECT_TRUE(selection.IsEmpty());
    EXPECT_EQ(calls, 2);
    selection.Unsubscribe(sub);
    hierarchy.OnShutdown();
}

TEST(QtAuthoringPanelsTests, HierarchyEditsAreUndoableSceneSteps)
{
    (void)Application();
    Fixture fixture;
    SagaEditor::SelectionManager selection;
    SagaEditor::UndoRedoStack journal;
    SagaEditor::HierarchyPanel hierarchy;
    hierarchy.SetDocumentWorkspace(&fixture.workspace);
    hierarchy.SetSelectionManager(&selection);
    hierarchy.SetUndoRedoStack(&journal);
    hierarchy.OnInit();
    auto* tree = hierarchy.Widget()->findChild<QTreeWidget*>("SagaHierarchyTree");
    ASSERT_NE(tree, nullptr);
    const auto action = [&](const char* name)
    {
        auto* found = tree->findChild<QAction*>(name);
        EXPECT_NE(found, nullptr) << name;
        return found;
    };
    const auto select = [&](const char* name)
    {
        const auto items = tree->findItems(name, Qt::MatchExactly | Qt::MatchRecursive);
        ASSERT_EQ(items.size(), 1) << name;
        tree->setCurrentItem(items.front());
    };
    const auto count = [&] { return fixture.workspace.ActiveScene()->Entities().size(); };

    EXPECT_EQ(action("saga.hierarchy.duplicate")->shortcut(), QKeySequence(QStringLiteral("Ctrl+D")));
    EXPECT_EQ(action("saga.hierarchy.delete")->shortcut(), QKeySequence(QKeySequence::Delete));

    select("Door");
    action("saga.hierarchy.duplicate")->trigger();
    ASSERT_EQ(count(), 3U);
    EXPECT_EQ(tree->findItems("Door (1)", Qt::MatchExactly | Qt::MatchRecursive).size(), 1);
    EXPECT_EQ(selection.GetPrimary(), SagaEditor::SceneSelectionId("main", "door-2"))
        << "the copy is selected";

    action("saga.hierarchy.unparent")->trigger();
    EXPECT_FALSE(fixture.workspace.ActiveScene()->FindEntity("door-2")->parentEntityId.has_value());
    EXPECT_EQ(tree->indexOfTopLevelItem(
        tree->findItems("Door (1)", Qt::MatchExactly | Qt::MatchRecursive).front()), 1);

    select("Root");
    action("saga.hierarchy.delete")->trigger();
    EXPECT_EQ(count(), 1U) << "deleting Root takes Door with it";
    EXPECT_EQ(journal.GetUndoLabel(), "Delete Entity");
    journal.Undo();
    EXPECT_EQ(count(), 3U);
    EXPECT_EQ(tree->findItems("Door", Qt::MatchExactly | Qt::MatchRecursive).size(), 1);

    select("Door");
    action("saga.hierarchy.create-empty")->trigger();
    const auto* created = fixture.workspace.ActiveScene()->FindEntity("empty");
    ASSERT_NE(created, nullptr);
    EXPECT_EQ(created->parentEntityId, std::optional<std::string>("door"))
        << "a new object goes under the selected one";
    EXPECT_TRUE(fixture.workspace.ActiveScene()->Snapshot().dirty);

    tree->clearSelection();
    action("saga.hierarchy.create.camera")->trigger();
    const auto* camera = fixture.workspace.ActiveScene()->FindEntity("camera");
    ASSERT_NE(camera, nullptr);
    EXPECT_FALSE(camera->parentEntityId.has_value()) << "nothing selected: added at the top level";
    EXPECT_TRUE(std::any_of(camera->components.begin(), camera->components.end(),
        [](const auto& component) { return component.type == "Camera"; }));
    EXPECT_EQ(selection.GetPrimary(), SagaEditor::SceneSelectionId("main", "camera"));
    EXPECT_NE(action("saga.hierarchy.create.light"), nullptr);
    hierarchy.OnShutdown();
}

TEST(QtAuthoringPanelsTests, HierarchyGamePiecesComeWithTheirBehavior)
{
    (void)Application();
    Fixture fixture;
    // A second project with controls, for the player.
    const auto controlled = fixture.root / "Controlled";
    Write(controlled / "Project.sagaproj", "{}\n");
    Write(controlled / "Scene.sagascene", R"({"schemaVersion":1,"sceneId":"main","entities":[]})");
    Write(controlled / "Input/Input.saga.json",
        R"({"actions":[{"actionId":"Interact","bindings":[{"control":"E","device":"Keyboard","displayName":"Keyboard E"}],"displayName":"Interact","runtimeRole":"Gameplay"}],"inputMapId":"controlled.input","schemaVersion":1})");
    fs::create_directories(controlled / "Scripts");
    auto client = std::make_shared<FakeClient>();
    client->result = fixture.client->result;
    client->result.project.projectRoot = controlled;
    client->result.project.manifestPath = controlled / "Project.sagaproj";
    client->result.project.sources = {
        {"scene", "main", "scene", "Scene.sagascene", controlled / "Scene.sagascene"},
        {"inputMap", "input", "input-map", "Input/Input.saga.json", controlled / "Input/Input.saga.json"},
        {"scriptFolder", "scripts", "csharp", "Scripts", controlled / "Scripts"}};
    SagaEditor::EditorDocumentWorkspace withControls{client};
    ASSERT_TRUE(withControls.OpenProject(controlled));

    for (auto* workspace : {&fixture.workspace, &withControls})
    {
        SagaEditor::SelectionManager selection;
        SagaEditor::UndoRedoStack journal;
        SagaEditor::HierarchyPanel hierarchy;
        hierarchy.SetDocumentWorkspace(workspace);
        hierarchy.SetSelectionManager(&selection);
        hierarchy.SetUndoRedoStack(&journal);
        hierarchy.OnInit();
        auto* tree = hierarchy.Widget()->findChild<QTreeWidget*>("SagaHierarchyTree");
        auto* add = hierarchy.Widget()->findChild<QToolButton*>("SagaHierarchyAddButton");
        auto* notice = hierarchy.Widget()->findChild<QLabel*>("SagaHierarchyNotice");
        ASSERT_NE(tree, nullptr);
        ASSERT_NE(add, nullptr);
        ASSERT_NE(notice, nullptr);
        // The pieces come first in + Add, each saying what it does.
        const auto menuActions = add->menu()->actions();
        ASSERT_FALSE(menuActions.empty());
        EXPECT_TRUE(menuActions.front()->isSeparator()) << "a \"Game pieces\" heading";
        EXPECT_EQ(menuActions.front()->text(), QStringLiteral("Game pieces"));
        auto* coin = tree->findChild<QAction*>("saga.hierarchy.create-piece.coin");
        auto* player = tree->findChild<QAction*>("saga.hierarchy.create-piece.player");
        ASSERT_NE(coin, nullptr);
        ASSERT_NE(player, nullptr);
        EXPECT_TRUE(menuActions.contains(coin));
        EXPECT_FALSE(coin->toolTip().isEmpty());

        tree->clearSelection();
        coin->trigger();
        tree->clearSelection();
        coin->trigger();
        auto& scene = *workspace->ActiveScene();
        ASSERT_NE(scene.FindEntity("coin"), nullptr);
        ASSERT_NE(scene.FindEntity("coin-2"), nullptr);
        EXPECT_EQ(journal.GetUndoLabel(), "Create Entity");
        for (const char* id : {"coin", "coin-2"})
        {
            const auto& components = scene.FindEntity(id)->components;
            const auto behavior = std::find_if(components.begin(), components.end(),
                [](const auto& component) { return component.type == "BehaviorAttachment"; });
            ASSERT_NE(behavior, components.end()) << id;
            EXPECT_NE(behavior->canonicalProperties.find("behavior://project/collectible-coin"), std::string::npos);
        }
        // Both coins share one script, which is in the project to change.
        const auto coinScripts = std::count_if(workspace->Scripts().begin(), workspace->Scripts().end(),
            [](const auto& script) { return script->Snapshot().canonicalSourcePath.filename() == "CollectibleCoin.cs"; });
        EXPECT_EQ(coinScripts, 1);
        EXPECT_TRUE(notice->isVisibleTo(hierarchy.Widget()));
        EXPECT_TRUE(notice->text().startsWith(QStringLiteral("Coin: "))) << notice->text().toStdString();

        tree->clearSelection();
        player->trigger();
        ASSERT_NE(scene.FindEntity("player"), nullptr) << "coins and doors look for this id";
        // A project without a controls file gets one, so the player can be steered.
        ASSERT_FALSE(workspace->InputMaps().empty()) << notice->text().toStdString();
        const auto map = workspace->InputMaps().front()->Text();
        EXPECT_NE(map.find("\"Move\""), std::string::npos) << map;
        if (workspace != &fixture.workspace)
            EXPECT_NE(map.find("\"Interact\""), std::string::npos);
        EXPECT_TRUE(notice->text().contains(QStringLiteral("W A S D"))) << notice->text().toStdString();
        player->trigger();
        EXPECT_EQ(workspace->InputMaps().front()->Text(), map) << "Move is added once";
        hierarchy.OnShutdown();
    }
}

TEST(QtAuthoringPanelsTests, RestoredFloatingDockIsClampedToReachableScreen)
{
    (void)Application();
    QMainWindow owner;
    auto* stack = new QStackedWidget(&owner);
    owner.setCentralWidget(stack);
    SagaEditor::QtUIMainWindow window(owner, *stack);
    window.DockPanel(new QWidget(), "test.floating", "Floating",
        SagaEditor::UIDockArea::Right);
    owner.show();
    QApplication::processEvents();
    auto* dock = owner.findChild<QDockWidget*>("test.floating");
    ASSERT_NE(dock, nullptr);
    const QRect available = QGuiApplication::primaryScreen()->availableGeometry();
    dock->setFloating(true);
    dock->setGeometry(available.right() + 500, available.bottom() + 500,
        320, 240);
    const auto state = window.SaveState();
    dock->setGeometry(available.topLeft().x(), available.topLeft().y(), 320, 240);
    ASSERT_TRUE(window.RestoreState(state));
    EXPECT_TRUE(available.intersects(dock->frameGeometry()));
}

TEST(QtAuthoringPanelsTests, TheCodeBoxSwitchesBetweenHighAndLowBlocks)
{
    (void)Application();
    SagaEditor::CodeBoxPanel panel;
    panel.OnInit();
    QWidget* root = panel.Widget();
    std::vector<std::string> chosen;
    panel.SetOnBlockDepthChosen([&chosen](const std::string& depth) { chosen.push_back(depth); });
    panel.SetPresentation("blocks", "high", false);
    auto* level = root->findChild<QWidget*>(QStringLiteral("CodeBoxLevel"));
    ASSERT_NE(level, nullptr);
    EXPECT_FALSE(level->isVisibleTo(root)) << "blocks first keeps the level under the more menu";
    const auto button = [root](const char* name)
    { return root->findChild<QToolButton*>(QString::fromLatin1(name)); };
    const auto menuLevel = [root](const char* depth)
    { return root->findChild<QAction*>(QStringLiteral("CodeBoxMenuLevel.%1").arg(QString::fromLatin1(depth))); };
    ASSERT_TRUE(menuLevel("high") && menuLevel("low"));
    EXPECT_TRUE(menuLevel("high")->isChecked()) << "and still offers the low level there";
    menuLevel("low")->trigger();
    EXPECT_EQ(chosen, (std::vector<std::string>{"low"}));
    EXPECT_TRUE(button("CodeBoxLevel.low")->isChecked());
    EXPECT_TRUE(menuLevel("low")->isChecked());
    panel.SetPresentation("code", "low", true);
    EXPECT_FALSE(level->isVisibleTo(root)) << "the C# view has no block level";
    EXPECT_TRUE(button("CodeBoxLevel.low")->isChecked());
    EXPECT_EQ(chosen.size(), 1u) << "a level the editor shows is not a choice the creator made";
}

TEST(QtAuthoringPanelsTests, BlocksFirstKeepsTheBlockListOpenAndCSharpOneSwitchAway)
{
    (void)Application();
    SagaEditor::CodeBoxPanel panel;
    panel.OnInit();
    QWidget* root = panel.Widget();
    root->resize(1000, 360);
    root->show();
    panel.SetPresentation("blocks", "high", false);
    QApplication::processEvents();
    const auto view = [root](const char* name)
    { return root->findChild<QToolButton*>(QStringLiteral("CodeBoxView.%1").arg(QString::fromLatin1(name))); };
    ASSERT_TRUE(view("blocks") && view("split") && view("code"));
    EXPECT_TRUE(view("blocks")->isVisibleTo(root));
    EXPECT_TRUE(view("code")->isVisibleTo(root));
    EXPECT_EQ(view("code")->text(), QStringLiteral("C#"));
    EXPECT_FALSE(view("split")->isVisibleTo(root)) << "Blocks and C#, nothing in between";
    EXPECT_TRUE(view("blocks")->isChecked());
    auto* list = root->findChild<QWidget*>(QStringLiteral("SagaBlocksCategoryList"));
    ASSERT_NE(list, nullptr);
    EXPECT_TRUE(list->isVisibleTo(root)) << "the block list is always open beside the blocks";
    auto* toggle = root->findChild<QToolButton*>(QStringLiteral("SagaBlocksPaletteToggle"));
    ASSERT_NE(toggle, nullptr);
    EXPECT_FALSE(toggle->isVisibleTo(root)) << "no Add a block button hides the list";

    view("code")->click();
    auto* tabs = root->findChild<QTabWidget*>();
    ASSERT_NE(tabs, nullptr);
    EXPECT_EQ(tabs->tabText(tabs->currentIndex()), QStringLiteral("C#"));
    // A new look at the same presentation keeps the creator's view.
    panel.SetPresentation("blocks", "high", false);
    EXPECT_EQ(tabs->tabText(tabs->currentIndex()), QStringLiteral("C#"));
    view("blocks")->click();
    EXPECT_EQ(tabs->tabText(tabs->currentIndex()), QStringLiteral("Blocks"));
    root->hide();
}

TEST(QtAuthoringPanelsTests, OpeningBlocksGivesAShortDockedCodeBoxRoom)
{
    (void)Application();
    SagaEditor::CodeBoxPanel panel;
    panel.OnInit();
    // As Saga Studio opens it: blocks first, with their list beside them.
    panel.SetPresentation("blocks", "high", false);
    QMainWindow window;
    window.resize(1200, 900);
    window.setCentralWidget(new QWidget(&window));
    auto* dock = new QDockWidget(QStringLiteral("Code Box"), &window);
    dock->setWidget(panel.Widget());
    window.addDockWidget(Qt::BottomDockWidgetArea, dock);
    // The panel owns its widget: hand it back before the window goes.
    struct GiveBack
    {
        QDockWidget* dock;
        QWidget* widget;
        ~GiveBack() { dock->setWidget(nullptr); widget->setParent(nullptr); }
    } giveBack{dock, panel.Widget()};
    auto* tabs = panel.Widget()->findChild<QTabWidget*>();
    ASSERT_NE(tabs, nullptr);
    int blocksTab = -1;
    for (int index = 0; index < tabs->count(); ++index)
        if (tabs->tabText(index) == QStringLiteral("Blocks")) blocksTab = index;
    ASSERT_GE(blocksTab, 0);
    // Start on the C#, which can be short.
    tabs->setCurrentIndex(blocksTab == 0 ? 1 : 0);
    window.resizeDocks({dock}, {160}, Qt::Vertical);
    window.show();
    QApplication::processEvents();
    // The panel's own minimum keeps it from going very short; it is still
    // shorter than the room blocks want: two fifths of the window.
    const int room = window.height() * 2 / 5;
    const int before = dock->height();
    ASSERT_LT(before, room);

    tabs->setCurrentIndex(blocksTab);
    QApplication::processEvents();
    EXPECT_GE(dock->height(), room) << "was " << before;
    EXPECT_LE(dock->height(), room + 16) << "the scene keeps the rest";

    // A size the creator chose by floating the box is left alone.
    tabs->setCurrentIndex(blocksTab == 0 ? 1 : 0);
    dock->setFloating(true);
    dock->resize(600, 200);
    QApplication::processEvents();
    const int floating = dock->height();
    tabs->setCurrentIndex(blocksTab);
    QApplication::processEvents();
    EXPECT_EQ(dock->height(), floating);
}

TEST(QtAuthoringPanelsTests, CodeBoxColorsAreReadableOnLightAndDarkThemes)
{
    (void)Application();
    Fixture fixture;
    SagaEditor::UndoRedoStack journal;
    SagaEditor::CodeBoxPanel panel;
    panel.SetDocumentWorkspace(&fixture.workspace);
    panel.SetUndoRedoStack(&journal);
    panel.OnInit();
    auto* editor = panel.Widget()->findChild<QPlainTextEdit*>("CodeBoxCSharpEditor");
    ASSERT_NE(editor, nullptr);
    const auto luminance = [](const QColor& color)
    {
        const auto channel = [](double value)
        { return value <= 0.03928 ? value / 12.92 : std::pow((value + 0.055) / 1.055, 2.4); };
        return 0.2126 * channel(color.redF()) + 0.7152 * channel(color.greenF()) +
               0.0722 * channel(color.blueF());
    };
    const auto contrast = [&](const QColor& a, const QColor& b)
    {
        const auto first = luminance(a), second = luminance(b);
        return (std::max(first, second) + 0.05) / (std::min(first, second) + 0.05);
    };
    const auto keywordColor = [&]
    {
        for (const auto& range : editor->document()->firstBlock().layout()->formats())
            if (range.start == 0) return range.format.foreground().color();
        return QColor();
    };
    for (const auto* background : {"#ffffff", "#1e1e1e"})
    {
        QPalette palette = editor->palette();
        palette.setColor(QPalette::Base, QColor(background));
        editor->setPalette(palette);
        QApplication::processEvents();
        ASSERT_TRUE(editor->document()->firstBlock().text().startsWith(QStringLiteral("public")));
        const auto keyword = keywordColor();
        ASSERT_TRUE(keyword.isValid()) << background;
        EXPECT_GE(contrast(keyword, QColor(background)), 4.5)
            << "keywords on " << background << " are " << keyword.name().toStdString();
    }
}

TEST(QtAuthoringPanelsTests, CodeBoxProblemListLeavesTheCodeMostOfTheRoom)
{
    (void)Application();
    Fixture fixture;
    SagaEditor::UndoRedoStack journal;
    SagaEditor::CodeBoxPanel panel;
    panel.SetDocumentWorkspace(&fixture.workspace);
    panel.SetUndoRedoStack(&journal);
    panel.OnInit();
    QListWidget* problems = nullptr;
    for (auto* list : panel.Widget()->findChildren<QListWidget*>())
        if (list->accessibleName() == QStringLiteral("SagaScript diagnostics")) problems = list;
    ASSERT_NE(problems, nullptr);
    auto* editor = panel.Widget()->findChild<QPlainTextEdit*>("CodeBoxCSharpEditor");
    ASSERT_NE(editor, nullptr);
    for (int index = 0; index < 12; ++index)
        problems->addItem(QStringLiteral("CS0246: a long compiler message number %1").arg(index));
    problems->setVisible(true);
    // However tall the Code Box is, the list stays a few lines high.
    panel.Widget()->resize(900, 700);
    panel.Widget()->show();
    for (int pass = 0; pass < 3; ++pass)
    {
        QApplication::sendPostedEvents();
        QApplication::processEvents();
    }
    EXPECT_GE(editor->height(), 4 * problems->height())
        << "code " << editor->height() << "px, problems " << problems->height() << "px";
    panel.Widget()->hide();
}

TEST(QtAuthoringPanelsTests, CodeBoxMutationUsesTransactionAndDoesNotWriteDisk)
{
    (void)Application();
    Fixture fixture;
    SagaEditor::UndoRedoStack journal;
    SagaEditor::CommandRegistry registry;
    SagaEditor::CommandDispatcher dispatcher(registry);
    SagaEditor::CodeBoxPanel panel;
    panel.SetDocumentWorkspace(&fixture.workspace);
    panel.SetUndoRedoStack(&journal);
    panel.SetCommandDispatcher(&dispatcher);
    panel.OnInit();

    auto* tabs = panel.Widget()->findChild<QTabWidget*>();
    ASSERT_NE(tabs, nullptr);
    ASSERT_EQ(tabs->count(), 3);
    EXPECT_EQ(tabs->tabText(0), "C#");
    EXPECT_EQ(tabs->tabText(1), QStringLiteral("Blocks"));
    EXPECT_EQ(tabs->tabText(2), QStringLiteral("Values"));
    auto* blocks = panel.Widget()->findChild<QTreeWidget*>();
    ASSERT_NE(blocks, nullptr);
    EXPECT_EQ(blocks->accessibleName(), "Controlled script blocks");

    auto* editor = panel.Widget()->findChild<QPlainTextEdit*>(QStringLiteral("CodeBoxCSharpEditor"));
    ASSERT_NE(editor, nullptr);
    editor->setPlainText("public class Door { public void Open() {} }\n");
    QApplication::processEvents();
    EXPECT_TRUE(fixture.workspace.Scripts().front()->Snapshot().dirty);
    EXPECT_TRUE(journal.CanUndo());
    std::ifstream disk(fixture.root / "Scripts/Door.cs", std::ios::binary);
    EXPECT_EQ(std::string(std::istreambuf_iterator<char>(disk),
                          std::istreambuf_iterator<char>()), "public class Door {}\n");
    panel.OnShutdown();
}

TEST(QtAuthoringPanelsTests, TypingInTheCodeBoxDoesNotReloadTheWholeScript)
{
    (void)Application();
    Fixture fixture;
    SagaEditor::UndoRedoStack journal;
    SagaEditor::CodeBoxPanel panel;
    panel.SetDocumentWorkspace(&fixture.workspace);
    panel.SetUndoRedoStack(&journal);
    panel.OnInit();
    auto* editor = panel.Widget()->findChild<QPlainTextEdit*>(QStringLiteral("CodeBoxCSharpEditor"));
    ASSERT_NE(editor, nullptr);
    auto* selector = panel.Widget()->findChild<QTabBar*>(QStringLiteral("CodeBoxScriptTabs"));
    ASSERT_NE(selector, nullptr);
    ASSERT_EQ(editor->toPlainText(), QStringLiteral("public class Door {}\n"));

    // Count every edit Qt applies to the editor's text. A key press is one
    // small edit; putting the whole script back after each key is what made
    // typing in a long script slow.
    int wholeReloads = 0;
    int selectorResets = 0;
    QObject::connect(editor->document(), &QTextDocument::contentsChange,
        [&](int, int removed, int added) { if (removed > 1 || added > 1) ++wholeReloads; });
    QObject::connect(selector, &QTabBar::currentChanged, [&](int) { ++selectorResets; });
    editor->moveCursor(QTextCursor::End);
    for (const char* key : {"/", "/", " ", "h", "i"})
    {
        QKeyEvent press(QEvent::KeyPress, 0, Qt::NoModifier, QString::fromLatin1(key));
        QApplication::sendEvent(editor, &press);
    }
    QApplication::processEvents();

    EXPECT_EQ(fixture.workspace.Scripts().front()->Text(), "public class Door {}\n// hi");
    EXPECT_TRUE(fixture.workspace.Scripts().front()->Snapshot().dirty);
    EXPECT_EQ(editor->toPlainText(), QStringLiteral("public class Door {}\n// hi"));
    EXPECT_EQ(wholeReloads, 0) << "the Code Box keeps the text it is editing";
    EXPECT_EQ(selectorResets, 0) << "the script list is left alone while typing";
    auto* unsaved = selector->tabButton(selector->currentIndex(), QTabBar::RightSide);
    ASSERT_NE(unsaved, nullptr) << "the tab of a changed script carries a dot";
    EXPECT_FALSE(unsaved->isHidden());
    EXPECT_EQ(selector->tabText(selector->currentIndex()), QStringLiteral("Door.cs"))
        << "the dot sits beside the name, which stays the file name";
    EXPECT_TRUE(journal.CanUndo()) << "each key is still one Saga undo step";
    EXPECT_EQ(editor->textCursor().position(), editor->toPlainText().size());

    // A change from elsewhere, such as Undo, still reaches the editor.
    journal.Undo();
    QApplication::processEvents();
    EXPECT_EQ(editor->toPlainText(),
        QString::fromStdString(fixture.workspace.Scripts().front()->Text()));
    panel.OnShutdown();
}

TEST(QtAuthoringPanelsTests, ClosingTheCodeBoxTakesItsTimersAlong)
{
    (void)Application();
    Fixture fixture;
    SagaEditor::UndoRedoStack journal;
    QPointer<QWidget> view;
    {
        SagaEditor::CodeBoxPanel panel;
        panel.SetDocumentWorkspace(&fixture.workspace);
        panel.SetUndoRedoStack(&journal);
        panel.OnInit();
        view = panel.Widget();
        panel.OnShutdown();
    }
    // The Code Box checks the language service four times a second. Once
    // the panel is gone, nothing of it may keep running, or the next tick
    // reaches a panel that no longer exists.
    EXPECT_TRUE(view.isNull()) << "the Code Box's screen goes with the panel";
    QElapsedTimer wait;
    wait.start();
    while (wait.elapsed() < 400) QApplication::processEvents();
}

TEST(QtAuthoringPanelsTests, CodeBoxSelectsEachCanonicalSourceDocument)
{
    (void)Application();
    Fixture fixture;
    Write(fixture.root / "Scripts/Second.cs", "public class Second {}\n");
    fixture.workspace.Close();
    ASSERT_TRUE(fixture.workspace.OpenProject(fixture.root / "Project.sagaproj"));
    ASSERT_EQ(fixture.workspace.Scripts().size(), 2u);

    SagaEditor::UndoRedoStack journal;
    SagaEditor::CodeBoxPanel panel;
    panel.SetUndoRedoStack(&journal);
    panel.SetDocumentWorkspace(&fixture.workspace);
    panel.OnInit();
    auto* selector = panel.Widget()->findChild<QTabBar*>(QStringLiteral("CodeBoxScriptTabs"));
    auto* editor = panel.Widget()->findChild<QPlainTextEdit*>(QStringLiteral("CodeBoxCSharpEditor"));
    ASSERT_NE(selector, nullptr);
    ASSERT_NE(editor, nullptr);
    ASSERT_EQ(selector->count(), 2);
    selector->setCurrentIndex(1);
    QApplication::processEvents();
    EXPECT_EQ(editor->toPlainText(), QStringLiteral("public class Second {}\n"));
    panel.OnShutdown();
}

TEST(QtAuthoringPanelsTests, UnchangedPackageRefreshKeepsTheLiveRow)
{
    (void)Application();
    SagaEditor::PackageStateCatalog catalog;
    SagaEditor::ProjectReadinessSession readiness;
    std::string diagnostic;
    const char* inspection = R"({
      "schemaVersion":1,"status":"Passed","offline":true,
      "graphHash":"sha256:graph","generationId":"generation",
      "modules":[
        {"packageId":"challenge","version":"1","module":"core","enabled":true,
         "runtimeReadiness":"Ready","artifactKinds":["apiSurface"],
         "apiSurfaces":["challenge/core"],"blocksSurfaces":["challenge/core"],
         "capabilities":["Gameplay"],"license":"MPL-2.0",
         "trust":"TrustedEngineDistribution","origin":"built-in","offline":true}
      ]})";
    ASSERT_TRUE(catalog.LoadInspection(inspection, diagnostic)) << diagnostic;
    SagaEditor::PackagesPanel panel;
    panel.SetCatalog(&catalog);
    panel.SetReadiness(&readiness);
    panel.OnInit();
    auto* widget = panel.Widget();
    ASSERT_NE(widget, nullptr);
    // The modules are rows of one list beside their details.
    auto* browser = widget->findChild<QListWidget*>(QStringLiteral("PackageBrowser"));
    ASSERT_NE(browser, nullptr);
    ASSERT_EQ(browser->count(), 1);
    auto* row = browser->item(0);
    row->setData(Qt::UserRole + 7, QStringLiteral("retained"));
    for (int i = 0; i < 10; ++i) panel.Refresh();
    ASSERT_EQ(browser->count(), 1);
    EXPECT_EQ(browser->item(0), row);
    EXPECT_EQ(browser->item(0)->data(Qt::UserRole + 7).toString(), QStringLiteral("retained"));
    panel.OnShutdown();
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

/// Shows every category of the Kit's Library instead of its first page.
void ShowWholeLibrary(QWidget* kit)
{
    auto* category = kit->findChild<QComboBox*>(QStringLiteral("SagaKitCategory"));
    ASSERT_NE(category, nullptr);
    const int everything = category->findData(QString());
    ASSERT_GE(everything, 0);
    category->setCurrentIndex(everything);
}

TEST(QtAuthoringPanelsTests, CanvasEditsOnlyTheVisibleChildAndKeepsTheParentSelected)
{
    (void)Application();
    Fixture fixture;
    SagaEditor::SelectionManager selection;
    SagaEditor::UndoRedoStack journal;
    SagaEditor::KitPanel kit;
    kit.SetDocumentWorkspace(&fixture.workspace);
    kit.SetUndoRedoStack(&journal);
    kit.SetSelectionManager(&selection);
    kit.SetBackpackFolder(fixture.root / "Backpack");
    kit.OnInit();
    SagaEditor::InspectorPanel inspector;
    inspector.SetDocumentWorkspace(&fixture.workspace);
    inspector.SetSelectionManager(&selection);
    inspector.SetUndoRedoStack(&journal);
    inspector.SetEditAppearanceHandler([&](const std::string& id) { kit.EditAppearance(id); });
    inspector.OnInit();

    // Exercise the actual Kit action. Never leave a modal loop open on failure.
    auto* create = kit.Widget()->findChild<QAction*>("SagaKitBuild3D");
    ASSERT_TRUE(create);
    const auto respond = [](bool cancel, bool edit)
    {
        QTimer::singleShot(0, [cancel, edit]
        {
            auto* window = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            ASSERT_TRUE(window);
            auto* save = window->findChild<QPushButton*>(edit ? "DrawingSave" : "AssemblySave");
            if (!save) { window->done(0); FAIL() << "Expected Canvas"; }
            if (cancel) { window->reject(); return; }
            if (!edit)
            {
                auto* cube = window->findChild<QToolButton*>("CanvasCube");
                if (!cube) { window->done(0); FAIL() << "Expected Cube"; }
                cube->click();
            }
            else
            {
                EXPECT_FALSE(save->isEnabled());
                auto* inset = window->findChild<QPushButton*>("FaceInset");
                auto* apply = window->findChild<QPushButton*>("FaceApply");
                if (!inset || !apply) { window->done(0); FAIL() << "Expected face editing controls"; }
                inset->click();
                apply->click();
            }
            save->click();
            if (window->isVisible())
            {
                window->done(0);
                FAIL() << "The drawing was not applied";
            }
        });
    };
    respond(false, false);
    create->trigger();
    ASSERT_TRUE(journal.CanUndo());
    journal.Undo(); // Keep the reusable model, remove the placement before editing the door.
    const auto box = fixture.workspace.OpenDrawing("drawing.box");
    ASSERT_TRUE(box);
    auto* scene = fixture.workspace.ActiveScene();
    ASSERT_TRUE(scene->SetAppearance("door", "drawing.box.mesh", "drawing.box.material"));
    const auto selected = SagaEditor::SceneSelectionId(scene->SceneId(), "root");
    selection.SetSelection(selected);
    QApplication::processEvents();
    auto* edit = inspector.Widget()->findChild<QToolButton*>("SagaInspectorEditAppearance");
    ASSERT_TRUE(edit && edit->isEnabled() && !edit->isHidden());
    respond(true, true);
    edit->click();
    EXPECT_FALSE(fixture.workspace.OpenDrawing("drawing.box-copy"));
    EXPECT_FALSE(journal.CanUndo());
    respond(false, true);
    edit->click();
    ASSERT_TRUE(fixture.workspace.OpenDrawing("drawing.box-copy"));
    EXPECT_EQ(scene->FindEntity("root")->components.size(), 1u);
    EXPECT_EQ(selection.GetPrimary(), selected);
    EXPECT_NE(scene->FindEntity("door")->components.back().canonicalProperties.find("drawing.box-copy.mesh"),
              std::string::npos);
    journal.Undo();
    EXPECT_FALSE(fixture.workspace.OpenDrawing("drawing.box-copy"));
    EXPECT_EQ(fixture.workspace.OpenDrawing("drawing.box")->source, box->source);
    journal.Redo();
    EXPECT_TRUE(fixture.workspace.OpenDrawing("drawing.box-copy"));
    EXPECT_EQ(selection.GetPrimary(), selected);
    inspector.OnShutdown();
    kit.OnShutdown();
}

TEST(QtAuthoringPanelsTests, TheKitFitsAColumnBesideTheScene)
{
    (void)Application();
    Fixture fixture;
    SagaEditor::UndoRedoStack journal;
    SagaEditor::SelectionManager selection;
    SagaEditor::KitPanel kit;
    kit.SetDocumentWorkspace(&fixture.workspace);
    kit.SetUndoRedoStack(&journal);
    kit.SetSelectionManager(&selection);
    kit.SetBackpackFolder(fixture.root / "Backpack");
    kit.SetSagaAssetsFolder(fs::path(SAGA_SOURCE_ROOT) / "Engine" / "Content" / "Editor" / "SagaAssets");
    kit.OnInit();
    auto* widget = kit.Widget();
    ShowWholeLibrary(widget);
    auto* sections = widget->findChild<QTabBar*>(QStringLiteral("SagaKitSections"));
    auto* search = widget->findChild<QLineEdit*>(QStringLiteral("SagaKitSearch"));
    auto* packages = widget->findChild<QToolButton*>(QStringLiteral("SagaKitPackages"));
    auto* caption = widget->findChild<QLabel*>(QStringLiteral("SagaKitCaption"));
    ASSERT_TRUE(sections && search && packages && caption);

    widget->resize(300, 760);
    widget->show();
    QApplication::processEvents();
    EXPECT_LE(widget->minimumSizeHint().width(), 320) << "the Kit fits a narrow side";
    EXPECT_GE(search->geometry().top(), sections->geometry().bottom()) << "the search gets a row of its own";
    EXPECT_TRUE(widget->rect().contains(sections->geometry()));
    EXPECT_TRUE(widget->rect().contains(packages->geometry()));
    EXPECT_EQ(packages->toolButtonStyle(), Qt::ToolButtonIconOnly);
    EXPECT_FALSE(caption->isVisible()) << "the sections already say what they hold";
    auto* cards = widget->findChild<QListWidget*>(QStringLiteral("SagaKitCards"));
    ASSERT_NE(cards, nullptr);
    EXPECT_GE(cards->viewport()->width(), 3 * SagaEditor::KitCardDelegate::CompactCardSize().width())
        << "three cards to a row";
    QString cubeTag, playerTag;
    for (int row = 0; row < cards->count(); ++row)
    {
        const auto* item = cards->item(row);
        if (item->text() == QStringLiteral("Cube")) cubeTag = item->data(SagaEditor::kKitCardTagRole).toString();
        if (item->text() == QStringLiteral("Player")) playerTag = item->data(SagaEditor::kKitCardTagRole).toString();
    }
    EXPECT_EQ(cubeTag, QStringLiteral("PART")) << "a plain object is a part";
    EXPECT_TRUE(playerTag == QStringLiteral("READY") || playerTag == QStringLiteral("SETTINGS"))
        << "a piece with a behavior says what it comes with";

    widget->resize(1200, 180);
    QApplication::processEvents();
    EXPECT_LT(search->geometry().top(), sections->geometry().bottom()) << "a strip keeps one header row";
    EXPECT_EQ(packages->toolButtonStyle(), Qt::ToolButtonTextBesideIcon);
    EXPECT_TRUE(caption->isVisible());
    kit.OnShutdown();
}

TEST(QtAuthoringPanelsTests, TechnicalDetailsSourceCardCountsTheObjectsThatRunTheScript)
{
    (void)Application();
    Fixture fixture;
    // The door runs the script by its class and the root by its file name.
    const std::string behavior = R"(,{"type":"BehaviorAttachment","attachmentId":"attachment://%1","behaviorModuleId":"%2","instanceConfiguration":{},"requiredCapabilities":[],"enabled":true})";
    const auto attach = [&](const std::string& entity, const std::string& module)
    {
        auto text = behavior;
        text.replace(text.find("%1"), 2, entity);
        text.replace(text.find("%2"), 2, module);
        return text;
    };
    const std::string transform = R"({"type":"Transform","position":[0,0,0],"rotation":[0,0,0,1],"scale":[1,1,1]})";
    Write(fixture.root / "Scene.sagascene",
        R"({"schemaVersion":1,"sceneId":"main","entities":[{"entityId":"root","name":"Root","components":[)" + transform +
        attach("root/door", "behavior://project/door") +
        R"(]},{"entityId":"door","parentEntityId":"root","name":"Door","components":[)" + transform +
        attach("door/opening-door", "behavior://project/opening-door") +
        R"(]},{"entityId":"lamp","name":"Lamp","components":[)" + transform + R"(]}]})");
    Write(fixture.root / "Scripts/Door.cs",
        "using SagaEngine.Scripting;\n\npublic sealed class OpeningDoor : SagaBehavior\n{\n}\n");
    ASSERT_TRUE(fixture.workspace.OpenProject(fixture.root));
    ASSERT_NE(fixture.workspace.ActiveScene(), nullptr);
    ASSERT_EQ(fixture.workspace.Scripts().size(), 1U);

    SagaEditor::CodeBoxPanel codeBox;
    codeBox.SetDocumentWorkspace(&fixture.workspace);
    codeBox.OnInit();
    codeBox.SetPresentation("code", "low", true);
    codeBox.OpenScript(*fixture.workspace.Scripts().front());
    auto* widget = codeBox.Widget();
    widget->resize(900, 480);
    widget->show();
    QApplication::processEvents();
    auto* card = widget->findChild<QWidget*>(QStringLiteral("CodeBoxSource"));
    auto* kind = widget->findChild<QLabel*>(QStringLiteral("CodeBoxSourceKind"));
    auto* users = widget->findChild<QLabel*>(QStringLiteral("CodeBoxSourceUsers"));
    auto* references = widget->findChild<QPushButton*>(QStringLiteral("CodeBoxSourceFindReferences"));
    auto* editor = widget->findChild<QPlainTextEdit*>(QStringLiteral("CodeBoxCSharpEditor"));
    ASSERT_TRUE(card && kind && users && references && editor);
    EXPECT_TRUE(card->isVisible()) << "technical details show it under the Symbols";
    EXPECT_EQ(kind->text(), QStringLiteral("C#  /  Project"));
    EXPECT_EQ(users->text(), QStringLiteral("Attached to 2 objects"));
    EXPECT_TRUE(users->toolTip().contains(QStringLiteral("Door")));
    EXPECT_TRUE(users->toolTip().contains(QStringLiteral("Root")));
    EXPECT_FALSE(users->toolTip().contains(QStringLiteral("Lamp")));

    ASSERT_TRUE(references->isEnabled());
    references->click();
    QApplication::processEvents();
    EXPECT_EQ(editor->textCursor().blockNumber(), 2) << "the class it looks for";
    codeBox.OnShutdown();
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

TEST(QtAuthoringPanelsTests, HierarchyShowsWhatEachObjectReallySendsInPlay)
{
    (void)Application();
    Fixture fixture;
    SagaEditor::HierarchyPanel hierarchy;
    hierarchy.SetDocumentWorkspace(&fixture.workspace);
    hierarchy.OnInit();
    auto* tree = hierarchy.Widget()->findChild<QTreeWidget*>("SagaHierarchyTree");
    auto* box = hierarchy.Widget()->findChild<QWidget*>("SagaHierarchyNetwork");
    auto* summary = hierarchy.Widget()->findChild<QLabel*>("SagaHierarchyNetworkSummary");
    auto* more = hierarchy.Widget()->findChild<QToolButton*>("SagaHierarchyNetworkMore");
    auto* list = hierarchy.Widget()->findChild<QTreeWidget*>("SagaHierarchyNetworkList");
    ASSERT_TRUE(tree && box && summary && more && list);
    const auto row = [&](const char* name)
    {
        const auto items = tree->findItems(name, Qt::MatchExactly | Qt::MatchRecursive);
        return items.size() == 1 ? items.front() : nullptr;
    };
    EXPECT_TRUE(tree->isColumnHidden(1)) << "nothing is shown before a server Play";
    EXPECT_FALSE(box->isVisibleTo(hierarchy.Widget()));

    // The door's behavior calls an RPC every frame for both players; the root
    // moves twice a second.
    SagaEditor::NetworkCostReport report;
    report.role = "server";
    report.players = 2;
    report.sendRateHz = 30;
    report.wireBytesPerSecond = 2048.0;
    SagaEditor::NetworkCostLine door;
    door.kind = "rpc";
    door.entityId = "door";
    door.name = "Door";
    door.behavior = "Door";
    door.bytesPerSecond = 1536.0;
    door.sendsPerSecond = 60.0;
    door.recipients = 2;
    SagaEditor::NetworkCostLine root;
    root.kind = "world";
    root.entityId = "root";
    root.name = "Root";
    root.detail = "position";
    root.bytesPerSecond = 200.0;
    root.sendsPerSecond = 2.0;
    root.recipients = 2;
    report.lines = {door, root};
    hierarchy.ShowNetworkCost(SagaEditor::DescribeNetworkCost({report}), true);

    // Saga Studio: only the expensive one is marked.
    ASSERT_NE(row("Door"), nullptr);
    EXPECT_FALSE(tree->isColumnHidden(1));
    EXPECT_EQ(row("Door")->text(1), QStringLiteral("1.5 KB/s"));
    EXPECT_TRUE(row("Door")->toolTip(1).contains(QStringLiteral("every player")));
    EXPECT_TRUE(row("Root")->text(1).isEmpty());
    EXPECT_TRUE(box->isVisibleTo(hierarchy.Widget()));
    EXPECT_TRUE(summary->text().startsWith(QStringLiteral("Network now: 2.0 KB/s")));
    EXPECT_TRUE(summary->text().contains(QStringLiteral("1 thing to look at")));
    EXPECT_FALSE(list->isVisibleTo(hierarchy.Widget())) << "the detail waits behind Show more";
    more->click();
    EXPECT_TRUE(list->isVisibleTo(hierarchy.Widget()));
    ASSERT_EQ(list->topLevelItemCount(), 1);
    const auto* warning = list->topLevelItem(0);
    EXPECT_TRUE(warning->text(0).startsWith(QStringLiteral("Door")));
    EXPECT_EQ(warning->text(1), QStringLiteral("1.5 KB/s to 2 players"));
    ASSERT_EQ(warning->childCount(), 3) << "why, then the two ways out";
    EXPECT_TRUE(warning->child(1)->text(0).contains(QStringLiteral("less often")));
    EXPECT_TRUE(warning->child(2)->text(0).contains(QStringLiteral("low level")));

    // Technical details: every sender, with its cost.
    hierarchy.SetNetworkCostVisibility(SagaEditor::NetworkCostVisibility::Always);
    EXPECT_EQ(row("Root")->text(1), QStringLiteral("200 B/s"));
    EXPECT_EQ(list->topLevelItemCount(), 2);

    // Never: nothing at all.
    hierarchy.SetNetworkCostVisibility(SagaEditor::NetworkCostVisibility::Off);
    EXPECT_TRUE(tree->isColumnHidden(1));
    EXPECT_FALSE(box->isVisibleTo(hierarchy.Widget()));

    // During Play the panel reads the game's own report by itself.
    hierarchy.SetNetworkCostVisibility(SagaEditor::NetworkCostVisibility::Expensive);
    const auto reportPath = fixture.root / "play" / "net-cost.json";
    Write(reportPath, R"({"format":"saga.net-cost/1","role":"server","players":2,"sendRateHz":30,
"wireBytesPerSecond":5000.0,"lines":[{"kind":"world","entity":"root","name":"Root","behavior":"",
"detail":"rotation","bytesPerSecond":1300.0,"sendsPerSecond":21.0,"recipients":2}]})");
    hierarchy.SetNetworkCostSource([&]
    {
        SagaEditor::HierarchyNetworkCostSource source;
        source.playing = true;
        source.playSessionId = "second-play";
        source.reports = {reportPath};
        return source;
    });
    QElapsedTimer waited;
    waited.start();
    while (row("Root")->text(1).isEmpty() && waited.elapsed() < 5000)
        QApplication::processEvents(QEventLoop::AllEvents, 50);
    EXPECT_EQ(row("Root")->text(1), QStringLiteral("1.3 KB/s"));
    EXPECT_TRUE(row("Door")->text(1).isEmpty()) << "a new Play starts from its own numbers";
    hierarchy.OnShutdown();
}

TEST(QtAuthoringPanelsTests, AServerPlayListsTheServerAndEachPlayerAboveTheScene)
{
    (void)Application();
    Fixture fixture;
    SagaEditor::SelectionManager selection;
    SagaEditor::HierarchyPanel hierarchy;
    hierarchy.SetDocumentWorkspace(&fixture.workspace);
    hierarchy.SetSelectionManager(&selection);
    hierarchy.OnInit();
    auto* session = hierarchy.Widget()->findChild<QWidget*>("SagaHierarchySession");
    ASSERT_NE(session, nullptr);
    EXPECT_TRUE(session->isHidden());
    SagaEditor::HierarchyNetworkCostSource state;
    hierarchy.SetNetworkCostSource([&] { return state; });
    const auto rows = [&]
    {
        QStringList shown;
        for (auto* row : session->findChildren<QWidget*>("SagaHierarchySessionRow"))
            shown << row->findChild<QLabel*>("SagaHierarchySessionName")->text() + ": " +
                         row->findChild<QLabel*>("SagaHierarchySessionState")->text();
        return shown.join(", ");
    };
    const auto waitFor = [&](const QString& expected)
    {
        QElapsedTimer waited;
        waited.start();
        while (rows() != expected && waited.elapsed() < 5000)
            QApplication::processEvents(QEventLoop::AllEvents, 50);
        return rows();
    };

    // A single-player Play has no session to list.
    state.playing = true;
    state.playSessionId = "alone";
    QElapsedTimer waited;
    waited.start();
    while (waited.elapsed() < 1300) QApplication::processEvents(QEventLoop::AllEvents, 50);
    EXPECT_TRUE(session->isHidden());

    state.playing = false;
    state.starting = true;
    state.playSessionId = "two";
    state.players = 2;
    EXPECT_EQ(waitFor("Server: Starting, Player 1: Joining, Player 2: Joining"),
              "Server: Starting, Player 1: Joining, Player 2: Joining");
    EXPECT_FALSE(session->isHidden());
    state.starting = false;
    state.playing = true;
    state.playersJoined = 2;
    EXPECT_EQ(waitFor("Server: Running, Player 1: Connected, Player 2: Connected"),
              "Server: Running, Player 1: Connected, Player 2: Connected");

    // Stop: the list goes with the session.
    state.playing = false;
    waited.restart();
    while (!session->isHidden() && waited.elapsed() < 5000) QApplication::processEvents(QEventLoop::AllEvents, 50);
    EXPECT_TRUE(session->isHidden());
    hierarchy.OnShutdown();
}

TEST(QtAuthoringPanelsTests, KitPlacesPearlAsReusableUndoableGeometry)
{
    (void)Application();
    Fixture fixture;
    SagaEditor::SelectionManager selection;
    SagaEditor::UndoRedoStack journal;
    SagaEditor::KitPanel kit;
    kit.SetDocumentWorkspace(&fixture.workspace);
    kit.SetUndoRedoStack(&journal);
    kit.SetSelectionManager(&selection);
    kit.SetBackpackFolder(fixture.root / "Backpack");
    kit.SetSagaAssetsFolder(fs::path(SAGA_SOURCE_ROOT) / "Engine" / "Content" / "Editor" / "SagaAssets");
    kit.OnInit();
    auto* cards = kit.Widget()->findChild<QListWidget*>("SagaKitCards");
    auto* tabs = kit.Widget()->findChild<QTabBar*>("SagaKitSections");
    auto* preview = kit.Widget()->findChild<QFrame*>("SagaKitAssetPreview");
    auto* add = kit.Widget()->findChild<QToolButton*>("SagaKitPlaceModel");
    auto* notice = kit.Widget()->findChild<QLabel*>("SagaKitNotice");
    ASSERT_TRUE(cards && tabs && preview && add && notice);
    EXPECT_TRUE(preview->isHidden());
    ShowWholeLibrary(kit.Widget());
    const auto pearl = cards->findItems(QStringLiteral("Pearl"), Qt::MatchExactly);
    ASSERT_EQ(pearl.size(), 1);
    cards->setCurrentItem(pearl.front());
    ASSERT_FALSE(preview->isHidden());
    EXPECT_EQ(add->text(), QStringLiteral("Place Pearl"));
    auto* scene = fixture.workspace.ActiveScene();
    ASSERT_TRUE(scene);
    const auto count = scene->Entities().size();
    const auto sources = fixture.workspace.Project()->sources.size();
    const auto path = fixture.root / "Content" / "Models" / "saga.pearl" / "model.asset.json";
    ASSERT_TRUE(scene->SetDimension(SagaEditor::SceneDimension::TwoD));
    EXPECT_FALSE(add->isEnabled()) << "a 2D scene uses pictures";
    add->click();
    EXPECT_FALSE(fs::exists(path));
    EXPECT_EQ(scene->Entities().size(), count);
    ASSERT_TRUE(scene->SetDimension(SagaEditor::SceneDimension::ThreeD));
    EXPECT_TRUE(add->isEnabled());
    add->click();
    ASSERT_EQ(scene->Entities().size(), count + 1) << notice->text().toStdString();
    EXPECT_TRUE(notice->text().contains(QStringLiteral("CC BY 4.0")));
    ASSERT_TRUE(fs::is_regular_file(path));
    const auto id = scene->Entities().back().entityId;
    EXPECT_EQ(selection.GetPrimary(), SagaEditor::SceneSelectionId("main", id));
    ASSERT_EQ(fixture.workspace.Project()->sources.size(), sources + 1);
    EXPECT_EQ(fixture.workspace.Project()->sources.back().kind, "static-model");
    EXPECT_NE(fixture.workspace.ProjectSource()->Text().find("saga.pearl"), std::string::npos);
    journal.Undo();
    EXPECT_EQ(scene->Entities().size(), count);
    EXPECT_TRUE(fs::exists(path));
    journal.Redo();
    add->click();
    ASSERT_EQ(scene->Entities().size(), count + 2) << notice->text().toStdString();
    EXPECT_EQ(fixture.workspace.Project()->sources.size(), sources + 1);
    ASSERT_TRUE(fixture.workspace.SaveAll());
    ASSERT_TRUE(scene->Reload());
    const auto* entity = scene->FindEntity(id);
    ASSERT_TRUE(entity);
    ASSERT_EQ(entity->components.size(), 2u);
    EXPECT_EQ(entity->components.back().type, "MeshRenderer");
    const auto& properties = entity->components.back().canonicalProperties;
    EXPECT_NE(properties.find("saga.pearl.mesh"), std::string::npos);
    EXPECT_NE(properties.find("saga.pearl.material"), std::string::npos);

    Write(path, "edited");
    add->click();
    EXPECT_EQ(scene->Entities().size(), count + 2);
    EXPECT_EQ(fs::file_size(path), 6u);
    EXPECT_TRUE(notice->text().contains(QStringLiteral("changed")));
    kit.OnShutdown();
}

TEST(QtAuthoringPanelsTests, KitAssetPreviewGivesTheSelectedObjectAModelsLook)
{
    (void)Application();
    Fixture fixture;
    auto* scene = fixture.workspace.ActiveScene();
    ASSERT_TRUE(scene);
    ASSERT_TRUE(scene->AddComponent("door",
        R"({"type":"MeshRenderer","meshAssetId":"saga.primitive.cube.mesh","materialAssetId":"saga.primitive.cube.material"})"));
    ASSERT_TRUE(scene->AddComponent("door", R"({"type":"BehaviorAttachment","attachmentId":"attachment://door/door-controller",)"
        R"("behaviorModuleId":"behavior://project/starter-arena.door-controller","enabled":true,)"
        R"("instanceConfiguration":{},"requiredCapabilities":["World.Transform.ReadWrite"]})"));
    ASSERT_TRUE(fixture.workspace.SaveAll());
    SagaEditor::SelectionManager selection;
    SagaEditor::UndoRedoStack journal;
    SagaEditor::KitPanel kit;
    kit.SetDocumentWorkspace(&fixture.workspace);
    kit.SetUndoRedoStack(&journal);
    kit.SetSelectionManager(&selection);
    kit.SetBackpackFolder(fixture.root / "Backpack");
    kit.SetSagaAssetsFolder(fs::path(SAGA_SOURCE_ROOT) / "Engine" / "Content" / "Editor" / "SagaAssets");
    kit.OnInit();
    auto* widget = kit.Widget();
    auto* cards = widget->findChild<QListWidget*>("SagaKitCards");
    auto* tabs = widget->findChild<QTabBar*>("SagaKitSections");
    auto* preview = widget->findChild<QFrame*>("SagaKitAssetPreview");
    auto* title = widget->findChild<QLabel*>("SagaKitPreviewTitle");
    auto* kind = widget->findChild<QLabel*>("SagaKitPreviewKind");
    auto* credit = widget->findChild<QLabel*>("SagaKitPreviewCredit");
    auto* addNew = widget->findChild<QRadioButton*>("SagaKitPreviewNew");
    auto* replace = widget->findChild<QRadioButton*>("SagaKitPreviewReplace");
    auto* replaceText = widget->findChild<QLabel*>("SagaKitPreviewReplaceText");
    auto* place = widget->findChild<QToolButton*>("SagaKitPlaceModel");
    auto* notice = widget->findChild<QLabel*>("SagaKitNotice");
    ASSERT_TRUE(cards && tabs && preview && title && kind && credit && addNew && replace && replaceText && place &&
                notice);
    ShowWholeLibrary(widget);
    const auto barrel = cards->findItems(QStringLiteral("Barrel"), Qt::MatchExactly);
    ASSERT_EQ(barrel.size(), 1);
    cards->setCurrentItem(barrel.front());
    ASSERT_FALSE(preview->isHidden());
    EXPECT_EQ(title->text(), QStringLiteral("Barrel"));
    EXPECT_EQ(kind->text(), QStringLiteral("KayKit  /  3D model"));
    EXPECT_EQ(credit->text(), QStringLiteral("Kay Lousberg  /  CC0 1.0"));
    EXPECT_TRUE(credit->toolTip().contains(QStringLiteral("KayKit Prototype Bits")));
    EXPECT_TRUE(addNew->isChecked());
    EXPECT_FALSE(replace->isEnabled()) << "nothing is selected";
    EXPECT_EQ(place->text(), QStringLiteral("Place Barrel"));

    selection.SetSelection(SagaEditor::SceneSelectionId("main", "door"));
    ASSERT_TRUE(replace->isEnabled());
    EXPECT_EQ(replace->text(), QStringLiteral("Replace Door's appearance"));
    EXPECT_EQ(replaceText->text(), QStringLiteral("Keep its door controller behavior."));
    replace->setChecked(true);
    EXPECT_FALSE(addNew->isChecked()) << "one choice at a time";
    EXPECT_EQ(place->text(), QStringLiteral("Change Door's appearance"));
    const auto count = scene->Entities().size();
    place->click();
    EXPECT_EQ(scene->Entities().size(), count) << "the door changes; nothing is added";
    const auto look = [&]
    {
        for (const auto& component : scene->FindEntity("door")->components)
            if (component.type == "MeshRenderer") return component.canonicalProperties;
        return std::string{};
    };
    EXPECT_NE(look().find("kaykit.Barrel_A.mesh"), std::string::npos) << notice->text().toStdString();
    EXPECT_NE(look().find("kaykit.Barrel_A.material"), std::string::npos);
    EXPECT_TRUE(notice->text().startsWith(QStringLiteral("Door now looks like Barrel")));
    EXPECT_EQ(std::count_if(scene->FindEntity("door")->components.begin(), scene->FindEntity("door")->components.end(),
                            [](const auto& component) { return component.type == "BehaviorAttachment"; }), 1);
    EXPECT_TRUE(fs::is_regular_file(fixture.root / "Content" / "Models" / "kaykit.Barrel_A" / "model.asset.json"));
    journal.Undo();
    EXPECT_NE(look().find("saga.primitive.cube.mesh"), std::string::npos) << "one step undoes the new look";

    selection.ClearSelection();
    EXPECT_FALSE(replace->isEnabled());
    EXPECT_TRUE(addNew->isChecked()) << "with no object to change, the choice goes back to a new one";
    tabs->setCurrentIndex(1);
    EXPECT_TRUE(preview->isHidden()) << "My Kit does not hold the model";
    kit.OnShutdown();
}

TEST(QtAuthoringPanelsTests, OneClickOnAKitPartPlacesItWherePointedInTheScene)
{
    (void)Application();
    Fixture fixture;
    SagaEditor::SelectionManager selection;
    SagaEditor::UndoRedoStack journal;
    auto* scene = fixture.workspace.ActiveScene();
    ASSERT_NE(scene, nullptr);
    QWidget dock;
    SagaEditor::WorldViewportPanel viewport;
    viewport.Widget()->setParent(&dock);
    viewport.SetDocumentWorkspace(&fixture.workspace);
    viewport.SetSelectionManager(&selection);
    viewport.SetUndoRedoStack(&journal);
    viewport.OnInit();
    auto* surface = viewport.Widget();
    surface->resize(800, 600);
    SagaEditor::KitPanel kit;
    kit.SetDocumentWorkspace(&fixture.workspace);
    kit.SetUndoRedoStack(&journal);
    kit.SetSelectionManager(&selection);
    kit.SetBackpackFolder(fs::path(fixture.root.string() + "-kit"));
    std::string placingName;
    float placingSize = 0.0f;
    kit.SetPointPlacer(
        [&](const std::string& name, float footprint, SagaEditor::KitPanel::PlaceAtPoint place,
            std::function<void()> ended)
        {
            placingName = name;
            placingSize = footprint;
            viewport.BeginPlacing(std::move(place), std::move(ended), footprint);
        },
        [&] { viewport.CancelPlacing(); });
    kit.OnInit();
    auto* cards = kit.Widget()->findChild<QListWidget*>("SagaKitCards");
    ASSERT_NE(cards, nullptr);
    const auto coin = cards->findItems(QStringLiteral("Coin"), Qt::MatchExactly);
    ASSERT_EQ(coin.size(), 1);
    const auto count = scene->Entities().size();
    const auto key = [&](Qt::Key value)
    {
        QKeyEvent event(QEvent::KeyPress, value, Qt::NoModifier);
        QApplication::sendEvent(surface, &event);
    };
    const auto mouse = [&](QEvent::Type type, Qt::MouseButton button, const QPointF& at)
    {
        const auto buttons = type == QEvent::MouseButtonPress ? Qt::MouseButtons(button) : Qt::MouseButtons();
        QMouseEvent event(type, at, surface->mapToGlobal(at), button, buttons, Qt::NoModifier);
        QApplication::sendEvent(surface, &event);
    };
    const QPointF ground(520, 470); // below the middle: the ground in front of the camera

    // One click starts placing; nothing is added until the scene is clicked.
    Q_EMIT cards->itemClicked(coin.front());
    EXPECT_EQ(placingName, "Coin");
    EXPECT_GT(placingSize, 0.0f);
    EXPECT_TRUE(viewport.Placing());
    EXPECT_FALSE(kit.PlacingKey().empty());
    EXPECT_EQ(scene->Entities().size(), count);

    // Esc and a right click both end it without adding anything.
    key(Qt::Key_Escape);
    EXPECT_FALSE(viewport.Placing());
    EXPECT_TRUE(kit.PlacingKey().empty());
    Q_EMIT cards->itemClicked(coin.front());
    ASSERT_TRUE(viewport.Placing());
    mouse(QEvent::MouseButtonPress, Qt::RightButton, ground);
    mouse(QEvent::MouseButtonRelease, Qt::RightButton, ground);
    EXPECT_FALSE(viewport.Placing());
    EXPECT_EQ(scene->Entities().size(), count);

    // R turns it a quarter; a left click puts it on the ground there, as
    // one undoable step, and selects it.
    Q_EMIT cards->itemClicked(coin.front());
    key(Qt::Key_R);
    mouse(QEvent::MouseMove, Qt::NoButton, ground);
    mouse(QEvent::MouseButtonPress, Qt::LeftButton, ground);
    mouse(QEvent::MouseButtonRelease, Qt::LeftButton, ground);
    ASSERT_EQ(scene->Entities().size(), count + 2);
    EXPECT_EQ(scene->Entities()[count].name, "Coin");
    EXPECT_EQ(scene->Entities()[count + 1].name, "Screen");
    EXPECT_FALSE(viewport.Placing());
    EXPECT_TRUE(kit.PlacingKey().empty());
    const auto pointed = scene->Entities()[count];
    EXPECT_EQ(selection.GetPrimary(), SagaEditor::SceneSelectionId("main", pointed.entityId));
    ASSERT_TRUE(pointed.transform);

    // A double click still adds it straight away, where the part sits by itself.
    Q_EMIT cards->itemClicked(coin.front());
    Q_EMIT cards->itemActivated(coin.front());
    EXPECT_FALSE(viewport.Placing());
    ASSERT_EQ(scene->Entities().size(), count + 3);
    const auto plain = scene->Entities().back();
    ASSERT_TRUE(plain.transform);
    EXPECT_NEAR(pointed.transform->position[1], plain.transform->position[1], 1e-6)
        << "it stands on the ground as high as it stands by itself";
    EXPECT_GT(std::abs(pointed.transform->position[0] - plain.transform->position[0]) +
              std::abs(pointed.transform->position[2] - plain.transform->position[2]), 0.1);
    EXPECT_GT(std::abs(pointed.transform->rotation[1] - plain.transform->rotation[1]), 0.1) << "R turned it";
    journal.Undo();
    ASSERT_EQ(scene->Entities().size(), count + 2);
    EXPECT_EQ(scene->Entities().back().name, "Screen") << "the first coin still uses it";
    journal.Undo();
    EXPECT_EQ(scene->Entities().size(), count);
    kit.OnShutdown();
    viewport.OnShutdown();
}

TEST(QtAuthoringPanelsTests, KitCardsDropIntoTheSceneAndGiveAnObjectTheirBehaviorOrLook)
{
    (void)Application();
    Fixture fixture;
    SagaEditor::SelectionManager selection;
    SagaEditor::UndoRedoStack journal;
    auto* scene = fixture.workspace.ActiveScene();
    ASSERT_NE(scene, nullptr);
    ASSERT_TRUE(scene->AddComponent("door",
        R"({"type":"MeshRenderer","meshAssetId":"saga.primitive.cube.mesh","materialAssetId":"saga.primitive.cube.material"})"));
    QWidget dock;
    SagaEditor::WorldViewportPanel viewport;
    viewport.Widget()->setParent(&dock);
    viewport.SetDocumentWorkspace(&fixture.workspace);
    viewport.SetSelectionManager(&selection);
    viewport.SetUndoRedoStack(&journal);
    viewport.OnInit();
    auto* surface = viewport.Widget();
    surface->resize(800, 600);
    SagaEditor::KitPanel kit;
    kit.SetDocumentWorkspace(&fixture.workspace);
    kit.SetUndoRedoStack(&journal);
    kit.SetSelectionManager(&selection);
    kit.SetBackpackFolder(fs::path(fixture.root.string() + "-kit"));
    kit.SetSagaAssetsFolder(fs::path(SAGA_SOURCE_ROOT) / "Engine" / "Content" / "Editor" / "SagaAssets");
    kit.SetPointPlacer(
        [&](const std::string&, float footprint, SagaEditor::KitPanel::PlaceAtPoint place, std::function<void()> ended)
        {
            viewport.BeginPlacing(std::move(place), std::move(ended), footprint,
                                  [&](const std::string& id) { return kit.GiveToObject(id); });
        },
        [&] { viewport.CancelPlacing(); });
    kit.SetViewCentre([&] { return viewport.CentrePoint(); });
    kit.OnInit();
    ShowWholeLibrary(kit.Widget());
    auto* cards = kit.Widget()->findChild<QListWidget*>("SagaKitCards");
    ASSERT_NE(cards, nullptr);
    const auto card = [&](const char* key) -> QListWidgetItem*
    {
        for (int row = 0; row < cards->count(); ++row)
            if (cards->item(row)->data(Qt::UserRole + 1).toString() == QString::fromLatin1(key)) return cards->item(row);
        return nullptr;
    };
    auto* coin = card("saga/coin");
    auto* barrel = card("asset/kaykit.Barrel_A");
    auto* spinning = card("saga/spinning-cube");
    ASSERT_TRUE(coin && barrel && spinning);
    const auto count = scene->Entities().size();

    // A double click puts the part where the view looks.
    Q_EMIT cards->itemActivated(coin);
    ASSERT_EQ(scene->Entities().size(), count + 2);
    EXPECT_EQ(scene->Entities()[count].name, "Coin");
    EXPECT_EQ(scene->Entities()[count + 1].name, "Screen");
    const auto centre = viewport.CentrePoint();
    ASSERT_TRUE(centre);
    ASSERT_TRUE(scene->Entities()[count].transform);
    EXPECT_NEAR(scene->Entities()[count].transform->position[0], (*centre)[0], 1e-3);
    EXPECT_NEAR(scene->Entities()[count].transform->position[2], (*centre)[2], 1e-3);

    // Dragged from its card, the part follows the pointer and a drop places it.
    const QPointF ground(520, 470);
    QMimeData data;
    data.setData(QString::fromLatin1(SagaEditor::kKitCardMime), QByteArrayLiteral("saga/coin"));
    Q_EMIT cards->itemClicked(coin); // what a drag out of the card starts
    ASSERT_TRUE(viewport.Placing());
    QDragEnterEvent enter(ground.toPoint(), Qt::CopyAction, &data, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(surface, &enter);
    EXPECT_TRUE(enter.isAccepted());
    QDragMoveEvent move(ground.toPoint(), Qt::CopyAction, &data, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(surface, &move);
    EXPECT_TRUE(move.isAccepted());
    QDropEvent drop(ground, Qt::CopyAction, &data, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(surface, &drop);
    ASSERT_EQ(scene->Entities().size(), count + 3);
    EXPECT_FALSE(viewport.Placing()) << "one drop, one part";
    EXPECT_TRUE(kit.PlacingKey().empty());
    ASSERT_TRUE(scene->Entities().back().transform);
    EXPECT_GT(std::abs(scene->Entities().back().transform->position[2] - (*centre)[2]), 0.1)
        << "it stands where it was dropped, not in the middle";
    // Something else dragged over the scene is turned away.
    QMimeData text;
    text.setText(QStringLiteral("hello"));
    Q_EMIT cards->itemClicked(coin);
    QDragEnterEvent other(ground.toPoint(), Qt::CopyAction, &text, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(surface, &other);
    EXPECT_FALSE(other.isAccepted());
    viewport.CancelPlacing();

    // A model is placed the same way: one click, then a click in the scene.
    Q_EMIT cards->itemClicked(barrel);
    ASSERT_TRUE(viewport.Placing()) << "models are placed by pointing too";
    // Alt+click on an object gives it what is placed: here, the model's look.
    EXPECT_TRUE(kit.GiveToObject("door"));
    viewport.CancelPlacing();
    const auto look = [&]
    {
        for (const auto& component : scene->FindEntity("door")->components)
            if (component.type == "MeshRenderer") return component.canonicalProperties;
        return std::string{};
    };
    EXPECT_NE(look().find("kaykit.Barrel_A.mesh"), std::string::npos);
    EXPECT_EQ(scene->Entities().size(), count + 3) << "nothing new: the door changed";

    // A part with a behavior gives the object its behavior and C# file.
    Q_EMIT cards->itemClicked(spinning);
    EXPECT_TRUE(kit.GiveToObject("door"));
    viewport.CancelPlacing();
    const auto behaviors = [&]
    {
        int found = 0;
        for (const auto& component : scene->FindEntity("door")->components)
            if (component.type == "BehaviorAttachment") ++found;
        return found;
    };
    EXPECT_EQ(behaviors(), 1);
    EXPECT_NE(look().find("kaykit.Barrel_A.mesh"), std::string::npos) << "it keeps its look";
    EXPECT_TRUE(fs::is_regular_file(fixture.root / "Scripts" / "SpinningObject.cs") ||
                fs::is_regular_file(fixture.root / "SpinningObject.cs") || !fixture.workspace.Scripts().empty());
    Q_EMIT cards->itemClicked(spinning);
    EXPECT_FALSE(kit.GiveToObject("door")) << "it already spins";
    viewport.CancelPlacing();
    EXPECT_EQ(behaviors(), 1);
    journal.Undo();
    EXPECT_EQ(behaviors(), 0) << "one step undoes it";

    kit.OnShutdown();
    viewport.OnShutdown();
    fs::remove_all(fixture.root.string() + "-kit");
}

TEST(QtAuthoringPanelsTests, KitAddsPartsCopiesAssetsAndSavesToMyKit)
{
    (void)Application();
    Fixture fixture;
    const fs::path backpack = fixture.root.string() + "-kit";
    SagaEditor::SelectionManager selection;
    SagaEditor::UndoRedoStack journal;
    SagaEditor::KitPanel kit;
    kit.SetDocumentWorkspace(&fixture.workspace);
    kit.SetUndoRedoStack(&journal);
    kit.SetSelectionManager(&selection);
    kit.SetBackpackFolder(backpack);
    kit.SetSagaAssetsFolder(fs::path(SAGA_SOURCE_ROOT) / "Engine" / "Content" / "Editor" / "SagaAssets");
    kit.OnInit();
    EXPECT_EQ(kit.GetTitle(), "Kit");
    auto* cards = kit.Widget()->findChild<QListWidget*>("SagaKitCards");
    auto* sections = kit.Widget()->findChild<QTabBar*>("SagaKitSections");
    auto* search = kit.Widget()->findChild<QLineEdit*>("SagaKitSearch");
    auto* save = kit.Widget()->findChild<QToolButton*>("SagaKitSave");
    auto* notice = kit.Widget()->findChild<QLabel*>("SagaKitNotice");
    ASSERT_NE(cards, nullptr);
    ASSERT_NE(sections, nullptr);
    ASSERT_NE(search, nullptr);
    ASSERT_NE(save, nullptr);
    ASSERT_NE(notice, nullptr);
    ASSERT_EQ(sections->count(), 4);
    EXPECT_EQ(sections->tabText(0), QStringLiteral("Library"));
    EXPECT_EQ(sections->tabText(1), QStringLiteral("My Kit"));
    EXPECT_EQ(sections->tabText(2), QStringLiteral("Recent"));
    EXPECT_EQ(sections->tabText(3), QStringLiteral("In this project"));
    ShowWholeLibrary(kit.Widget());

    // Saga: a double-click on a card adds the part as one undoable step
    // and selects it.
    auto* scene = fixture.workspace.ActiveScene();
    ASSERT_NE(scene, nullptr);
    const auto count = scene->Entities().size();
    const auto coin = cards->findItems(QStringLiteral("Coin"), Qt::MatchExactly);
    ASSERT_EQ(coin.size(), 1);
    EXPECT_FALSE(coin.front()->icon().isNull());
    Q_EMIT cards->itemActivated(coin.front());
    ASSERT_EQ(scene->Entities().size(), count + 2);
    EXPECT_EQ(scene->Entities()[count].name, "Coin");
    EXPECT_EQ(scene->Entities()[count + 1].name, "Screen");
    const auto& added = scene->Entities()[count];
    EXPECT_EQ(selection.GetPrimary(), SagaEditor::SceneSelectionId("main", added.entityId));
    // In a 3D scene the Coin wears the Star coin model, kept in the project.
    const auto coinLook = std::find_if(added.components.begin(), added.components.end(),
                                       [](const auto& component) { return component.type == "MeshRenderer"; });
    ASSERT_NE(coinLook, added.components.end());
    EXPECT_NE(coinLook->canonicalProperties.find("saga.coin.mesh"), std::string::npos);
    EXPECT_TRUE(fs::is_regular_file(fixture.root / "Content" / "Models" / "saga.coin" / "model.asset.json"));
    // Its card shows a picture, not a small icon.
    const auto coinPicture = coin.front()->icon().pixmap(96, 96);
    EXPECT_GE(coinPicture.width(), 90);
    journal.Undo();
    EXPECT_EQ(scene->Entities().size(), count);

    // The search box narrows the cards.
    search->setText(QStringLiteral("coin"));
    EXPECT_EQ(cards->findItems(QStringLiteral("Coin"), Qt::MatchExactly).size(), 1);
    EXPECT_LT(cards->count(), static_cast<int>(SagaEditor::SagaKitItems().size()));
    search->clear();

    // Assets: a double-click copies the art into the project with its credit.
    EXPECT_FALSE(save->isVisibleTo(kit.Widget())) << "saving belongs to My Kit";
    search->setText(QStringLiteral("pearl"));
    const auto pearl = cards->findItems(QStringLiteral("Pearl"), Qt::MatchExactly);
    ASSERT_EQ(pearl.size(), 1);
    Q_EMIT cards->itemActivated(pearl.front());
    EXPECT_TRUE(fs::exists(fixture.root / "Content" / "SagaAssets" / "saga.pearl" / "asset.json"))
        << notice->text().toStdString();
    EXPECT_TRUE(notice->text().contains(QStringLiteral("CC BY 4.0")));
    search->clear();

    // Recent: what was added lately, newest first, in every project.
    sections->setCurrentIndex(2);
    ASSERT_GE(cards->count(), 2);
    EXPECT_EQ(cards->item(0)->text(), QStringLiteral("Pearl"));
    EXPECT_EQ(cards->item(1)->text(), QStringLiteral("Coin"));

    // My Kit: the selected object is saved and listed in every project.
    ASSERT_TRUE(scene->AddComponent("door",
        R"({"type":"MeshRenderer","meshAssetId":"saga.primitive.cube.mesh","materialAssetId":"saga.primitive.cube.material"})"));
    sections->setCurrentIndex(1);
    EXPECT_FALSE(save->isEnabled()) << "nothing is selected";
    selection.SetSelection(SagaEditor::SceneSelectionId("main", "door"));
    EXPECT_TRUE(save->isEnabled());
    save->click();
    EXPECT_EQ(sections->currentIndex(), 1);
    EXPECT_EQ(cards->findItems(QStringLiteral("Door"), Qt::MatchExactly).size(), 1);
    // The saved part keeps its card picture, drawn from its objects.
    EXPECT_TRUE(fs::is_regular_file(backpack / "Door.sagaitem" / "thumbnail.png"));
    save->click();
    EXPECT_EQ(cards->findItems(QStringLiteral("Door 2"), Qt::MatchExactly).size(), 1)
        << "a second save keeps the first";

    kit.OnShutdown();
    fs::remove_all(backpack);
}

TEST(QtAuthoringPanelsTests, TheKitsLibraryShowsShelvesFavoritesFiltersAndWhatFitsTheScene)
{
    (void)Application();
    Fixture fixture;
    const auto backpack = fixture.root / "Backpack";
    // A favorite starred in another project.
    fs::create_directories(backpack / ".toolbox");
    Write(backpack / ".toolbox" / "history.json", R"({"schemaVersion":1,"recent":[],"favorites":["saga/lava"]})");
    SagaEditor::SelectionManager selection;
    SagaEditor::UndoRedoStack journal;
    SagaEditor::KitPanel kit;
    kit.SetDocumentWorkspace(&fixture.workspace);
    kit.SetUndoRedoStack(&journal);
    kit.SetSelectionManager(&selection);
    kit.SetBackpackFolder(backpack);
    kit.SetSagaAssetsFolder(fs::path(SAGA_SOURCE_ROOT) / "Engine" / "Content" / "Editor" / "SagaAssets");
    kit.OnInit();
    auto* widget = kit.Widget();
    auto* cards = widget->findChild<QListWidget*>(QStringLiteral("SagaKitCards"));
    auto* category = widget->findChild<QComboBox*>(QStringLiteral("SagaKitCategory"));
    auto* filter = widget->findChild<QToolButton*>(QStringLiteral("SagaKitFilter"));
    auto* behaviorOnly = widget->findChild<QAction*>(QStringLiteral("SagaKitBehaviorOnly"));
    auto* search = widget->findChild<QLineEdit*>(QStringLiteral("SagaKitSearch"));
    auto* notice = widget->findChild<QLabel*>(QStringLiteral("SagaKitNotice"));
    ASSERT_TRUE(cards && category && filter && behaviorOnly && search && notice);
    const auto headings = [&]
    {
        QStringList names;
        for (int row = 0; row < cards->count(); ++row)
            if (cards->item(row)->data(SagaEditor::kKitCardHeaderRole).toBool()) names << cards->item(row)->text();
        return names;
    };
    const auto named = [&](const char* text)
    {
        QList<QListWidgetItem*> found;
        for (auto* item : cards->findItems(QString::fromLatin1(text), Qt::MatchExactly))
            if (!item->data(SagaEditor::kKitCardHeaderRole).toBool()) found << item;
        return found;
    };

    // The first page: favorites first, then shelves for making a game.
    EXPECT_EQ(category->currentData().toString(), QStringLiteral("home"));
    ASSERT_FALSE(headings().isEmpty());
    EXPECT_EQ(headings().front(), QStringLiteral("Favorites"));
    EXPECT_TRUE(headings().contains(QStringLiteral("Start a game")));
    EXPECT_TRUE(headings().contains(QStringLiteral("Things to collect")));
    const auto lava = named("Lava");
    ASSERT_FALSE(lava.isEmpty());
    EXPECT_TRUE(lava.front()->data(SagaEditor::kKitCardFavoriteRole).toBool());
    EXPECT_FALSE(cards->item(0)->flags().testFlag(Qt::ItemIsSelectable)) << "a heading is not a card";

    // A subcategory shows only its own cards, under its heading.
    const int pickups = category->findData(QStringLiteral("gameplay/pickups"));
    ASSERT_GE(pickups, 0);
    category->setCurrentIndex(pickups);
    EXPECT_EQ(headings(), QStringList{QStringLiteral("Pickups")});
    EXPECT_EQ(named("Coin").size(), 1);
    EXPECT_EQ(named("Big Star").size(), 1);
    EXPECT_TRUE(named("Lava").isEmpty()) << "a hazard is on its own shelf";

    // Everything, one shelf for each category, then only parts that run C#.
    ShowWholeLibrary(widget);
    EXPECT_TRUE(headings().contains(QStringLiteral("Gameplay")));
    EXPECT_TRUE(headings().contains(QStringLiteral("Models")));
    EXPECT_EQ(named("Barrel").size(), 1);
    behaviorOnly->setChecked(true);
    EXPECT_TRUE(named("Barrel").isEmpty());
    EXPECT_TRUE(named("Cube").isEmpty());
    EXPECT_EQ(named("Coin").size(), 1);
    EXPECT_EQ(filter->text(), QStringLiteral("Filter (1)"));
    behaviorOnly->setChecked(false);

    // A 2D scene shows pictures, not 3D-only models.
    auto* scene = fixture.workspace.ActiveScene();
    ASSERT_NE(scene, nullptr);
    ASSERT_TRUE(scene->SetDimension(SagaEditor::SceneDimension::TwoD));
    QApplication::processEvents();
    EXPECT_TRUE(named("Barrel").isEmpty()) << "a model without 2D looks";
    EXPECT_EQ(named("Hills").size(), 1);
    EXPECT_EQ(named("Coin").size(), 1) << "parts work in both";

    // A part's preview: its picture, what it is, and a button to place it.
    ASSERT_TRUE(scene->SetDimension(SagaEditor::SceneDimension::ThreeD));
    QApplication::processEvents();
    auto* preview = widget->findChild<QFrame*>(QStringLiteral("SagaKitAssetPreview"));
    auto* previewTitle = widget->findChild<QLabel*>(QStringLiteral("SagaKitPreviewTitle"));
    auto* previewKind = widget->findChild<QLabel*>(QStringLiteral("SagaKitPreviewKind"));
    auto* previewPicture = widget->findChild<QLabel*>(QStringLiteral("SagaKitPreviewPicture"));
    auto* place = widget->findChild<QToolButton*>(QStringLiteral("SagaKitPlaceModel"));
    ASSERT_TRUE(preview && previewTitle && previewKind && previewPicture && place);
    QListWidgetItem* door = nullptr;
    for (auto* item : named("Door"))
        if (item->data(Qt::UserRole + 1).toString() == QStringLiteral("saga/door")) door = item;
    ASSERT_NE(door, nullptr) << "the Door part, beside the Door model";
    cards->setCurrentItem(door);
    EXPECT_FALSE(preview->isHidden());
    EXPECT_EQ(previewTitle->text(), QStringLiteral("Door"));
    EXPECT_TRUE(previewKind->text().contains(QStringLiteral("behavior")));
    EXPECT_TRUE(previewKind->text().contains(QStringLiteral("looks like Door")));
    EXPECT_EQ(place->text(), QStringLiteral("Place Door"));
    const QImage before = previewPicture->pixmap().toImage();
    // Dragging the picture turns the part.
    QMouseEvent press(QEvent::MouseButtonPress, QPointF(40, 60), previewPicture->mapToGlobal(QPointF(40, 60)),
                      Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(previewPicture, &press);
    QMouseEvent move(QEvent::MouseMove, QPointF(90, 60), previewPicture->mapToGlobal(QPointF(90, 60)),
                     Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(previewPicture, &move);
    EXPECT_NE(previewPicture->pixmap().toImage(), before);
    const auto count = scene->Entities().size();
    place->click();
    EXPECT_EQ(scene->Entities().size(), count + 1) << "with no scene pointer, Place adds it at once";

    // Search reaches every category; nothing found says what to try.
    search->setText(QStringLiteral("rabbit"));
    EXPECT_EQ(named("Pearl").size(), 1);
    search->setText(QStringLiteral("zzzz nothing"));
    EXPECT_EQ(cards->count(), 0);
    EXPECT_TRUE(notice->text().contains(QStringLiteral("Nothing in the Library matches")));
    search->clear();
    EXPECT_FALSE(notice->isVisibleTo(widget)) << "the note goes with the empty list";
    kit.OnShutdown();
}

TEST(QtAuthoringPanelsTests, ProblemsReportedFromAnotherThreadReachTheListOnItsOwnThread)
{
    // The C# language service reports from its own thread. Rows built there
    // corrupted the list, and Saga crashed while opening a new project.
    (void)Application();
    SagaEditor::EditorDiagnosticsService service;
    SagaEditor::ProblemsPanel problems;
    problems.SetDiagnosticsService(&service);
    problems.OnInit();
    auto* tree = problems.Widget()->findChild<QTreeWidget*>();
    ASSERT_NE(tree, nullptr);
    std::thread reader([&service]
    {
        for (int round = 0; round < 200; ++round)
        {
            std::vector<SagaEditor::EditorDiagnostic> batch(2);
            for (auto& diagnostic : batch) diagnostic.message = "Missing ;";
            service.ReplaceSource("editor.language-service", std::move(batch));
        }
    });
    reader.join();
    EXPECT_EQ(tree->topLevelItemCount(), 0) << "nothing changed off the panel's thread";
    QCoreApplication::processEvents();
    EXPECT_EQ(tree->topLevelItemCount(), 2);
    EXPECT_EQ(problems.GetDiagnosticCount(), 2u);
    problems.OnShutdown();
}

TEST(QtAuthoringPanelsTests, NewBehaviorRightAfterANewPartLandsOnThatPart)
{
    // Making the C# file refreshes the Hierarchy. Its rows were rebuilt with
    // the selection cleared, so the behavior went to no object and Saga said
    // "This object already runs ..." while the new script stayed behind.
    (void)Application();
    Fixture fixture;
    SagaEditor::SelectionManager selection;
    SagaEditor::UndoRedoStack journal;
    SagaEditor::HierarchyPanel hierarchy;
    hierarchy.SetDocumentWorkspace(&fixture.workspace);
    hierarchy.SetSelectionManager(&selection);
    hierarchy.SetUndoRedoStack(&journal);
    hierarchy.OnInit();
    hierarchy.SetCardView(true);
    SagaEditor::InspectorPanel inspector;
    inspector.SetDocumentWorkspace(&fixture.workspace);
    inspector.SetSelectionManager(&selection);
    inspector.SetUndoRedoStack(&journal);
    inspector.OnInit();
    auto* scene = fixture.workspace.ActiveScene();
    ASSERT_NE(scene, nullptr);
    const auto items = SagaEditor::SagaKitItems();
    const auto cube = std::find_if(items.begin(), items.end(),
        [](const auto& item) { return item.key == "saga/object.cube"; });
    ASSERT_NE(cube, items.end());
    const auto behaviors = [&](const std::string& id)
    {
        const auto& components = scene->FindEntity(id)->components;
        return std::count_if(components.begin(), components.end(),
            [](const auto& component) { return component.type == "BehaviorAttachment"; });
    };
    for (const char* name : {"hey", "test"})
    {
        const auto placed = SagaEditor::PlaceKitItem(fixture.workspace, journal, *cube, std::nullopt);
        ASSERT_TRUE(placed.entityId.has_value());
        selection.SetSelection(SagaEditor::SceneSelectionId("main", *placed.entityId));
        QApplication::processEvents();
        EXPECT_EQ(inspector.AddBehavior(name), "") << name;
        EXPECT_EQ(behaviors(*placed.entityId), 1) << name;
        EXPECT_EQ(selection.GetPrimary(), SagaEditor::SceneSelectionId("main", *placed.entityId))
            << "the part stays selected";
    }
    // The same name twice is refused before anything is written.
    EXPECT_EQ(inspector.AddBehavior("test"), "This object already runs Test.");
    inspector.OnShutdown();
    hierarchy.OnShutdown();
}

TEST(QtAuthoringPanelsTests, ClosingTheInspectorTakesItsQueuedRefreshAlong)
{
    // A scene edit queues a refresh for the next event round. The panel can
    // be gone by then; its screen stayed behind and ran the refresh anyway.
    (void)Application();
    Fixture fixture;
    SagaEditor::UndoRedoStack journal;
    QPointer<QWidget> view;
    {
        SagaEditor::SelectionManager selection;
        SagaEditor::InspectorPanel inspector;
        inspector.SetDocumentWorkspace(&fixture.workspace);
        inspector.SetSelectionManager(&selection);
        inspector.SetUndoRedoStack(&journal);
        inspector.OnInit();
        selection.SetSelection(SagaEditor::SceneSelectionId("main", "door"));
        EXPECT_EQ(inspector.AddBehavior("later"), "");
        view = inspector.Widget();
        inspector.OnShutdown();
    }
    EXPECT_TRUE(view.isNull()) << "the Inspector's screen goes with the panel";
    QApplication::processEvents();
}

TEST(QtAuthoringPanelsTests, TwoNewBehaviorsBothReachTheSavedScene)
{
    // New scripts were on disk while the saved scene ran none of them.
    (void)Application();
    Fixture fixture;
    SagaEditor::SelectionManager selection;
    SagaEditor::UndoRedoStack journal;
    SagaEditor::HierarchyPanel hierarchy;
    hierarchy.SetDocumentWorkspace(&fixture.workspace);
    hierarchy.SetSelectionManager(&selection);
    hierarchy.SetUndoRedoStack(&journal);
    hierarchy.OnInit();
    hierarchy.SetCardView(true);
    SagaEditor::CodeBoxPanel codeBox;
    codeBox.SetUndoRedoStack(&journal);
    codeBox.SetDocumentWorkspace(&fixture.workspace);
    codeBox.OnInit();
    SagaEditor::InspectorPanel inspector;
    inspector.SetDocumentWorkspace(&fixture.workspace);
    inspector.SetSelectionManager(&selection);
    inspector.SetUndoRedoStack(&journal);
    inspector.SetOpenScriptHandler([&](SagaEditor::CSharpSourceDocument& script) { codeBox.OpenScript(script); });
    inspector.OnInit();
    const auto items = SagaEditor::SagaKitItems();
    const auto cube = std::find_if(items.begin(), items.end(), [](const auto& item) { return item.key == "saga/object.cube"; });
    ASSERT_NE(cube, items.end());
    const auto placed = SagaEditor::PlaceKitItem(fixture.workspace, journal, *cube, std::nullopt);
    ASSERT_TRUE(placed.entityId.has_value());
    selection.SetSelection(SagaEditor::SceneSelectionId("main", *placed.entityId));
    QApplication::processEvents();
    EXPECT_EQ(inspector.AddBehavior("test"), "");
    QApplication::processEvents();
    auto* editor = codeBox.Widget()->findChild<QPlainTextEdit*>();
    ASSERT_NE(editor, nullptr);
    editor->moveCursor(QTextCursor::End);
    editor->insertPlainText("// typed\n");
    QApplication::processEvents();
    EXPECT_TRUE(fixture.workspace.SaveAll());
    auto readScene = [&]{ std::ifstream f(fixture.root / "Scene.sagascene"); return std::string{std::istreambuf_iterator<char>(f), {}}; };
    EXPECT_NE(readScene().find("behavior://project/test"), std::string::npos) << readScene();
    EXPECT_EQ(inspector.AddBehavior("yes"), "");
    QApplication::processEvents();
    EXPECT_TRUE(fixture.workspace.SaveAll());
    EXPECT_NE(readScene().find("behavior://project/yes"), std::string::npos) << readScene();
    inspector.OnShutdown(); codeBox.OnShutdown(); hierarchy.OnShutdown();
}

TEST(QtAuthoringPanelsTests, ScenePickerShowsEverySceneAndSwitchesTheOpenOne)
{
    (void)Application();
    Fixture fixture;
    SagaEditor::SelectionManager selection;
    SagaEditor::HierarchyPanel hierarchy;
    hierarchy.SetDocumentWorkspace(&fixture.workspace);
    hierarchy.SetSelectionManager(&selection);
    std::vector<SagaEditor::SceneDimension> asked;
    hierarchy.SetNewSceneAction([&asked](SagaEditor::SceneDimension dimension)
    { asked.push_back(dimension); });
    hierarchy.SetStartSceneAction([&fixture](const std::string& sceneId)
    { EXPECT_EQ(fixture.workspace.SetStartScene(sceneId), ""); });
    hierarchy.OnInit();
    auto* picker = hierarchy.Widget()->findChild<QComboBox*>("SagaHierarchyScenePicker");
    auto* add = hierarchy.Widget()->findChild<QToolButton*>("SagaHierarchyNewSceneButton");
    auto* tree = hierarchy.Widget()->findChild<QTreeWidget*>("SagaHierarchyTree");
    ASSERT_NE(picker, nullptr);
    ASSERT_NE(add, nullptr);
    ASSERT_NE(tree, nullptr);
    EXPECT_EQ(picker->count(), 1);
    EXPECT_TRUE(add->isEnabled());

    // "+ Scene" offers both kinds; the editor asks for the name.
    ASSERT_NE(add->menu(), nullptr);
    const auto actions = add->menu()->actions();
    ASSERT_EQ(actions.size(), 4); // 2D, 3D, a line, Set as Start Scene.
    actions[0]->trigger();
    actions[1]->trigger();
    EXPECT_FALSE(actions[3]->isEnabled()); // The only scene starts the game already.
    EXPECT_EQ(asked, (std::vector<SagaEditor::SceneDimension>{
        SagaEditor::SceneDimension::TwoD, SagaEditor::SceneDimension::ThreeD}));

    const auto created = fixture.workspace.CreateScene("Level 2", SagaEditor::SceneDimension::TwoD);
    ASSERT_NE(created.scene, nullptr) << created.problem;
    ASSERT_EQ(picker->count(), 2);
    EXPECT_EQ(picker->currentIndex(), 1);
    // A game with both kinds of scene says which each one is.
    EXPECT_EQ(picker->itemText(1), QStringLiteral("Level2  (2D)"));
    EXPECT_EQ(picker->itemText(0), QStringLiteral("Scene  (3D, start)"));
    ASSERT_TRUE(actions[3]->isEnabled());
    actions[3]->trigger();
    EXPECT_EQ(picker->itemText(0), QStringLiteral("Level2  (2D, start)"));
    EXPECT_EQ(picker->itemText(1), QStringLiteral("Scene  (3D)"));
    EXPECT_EQ(picker->currentIndex(), 0);
    EXPECT_FALSE(actions[3]->isEnabled());
    EXPECT_FALSE(tree->findItems(QStringLiteral("MainCamera"), Qt::MatchRecursive).isEmpty());
    EXPECT_TRUE(tree->findItems(QStringLiteral("Door"), Qt::MatchRecursive).isEmpty());

    // Picking the other scene shows its objects.
    picker->setCurrentIndex(1);
    Q_EMIT picker->activated(1);
    ASSERT_NE(fixture.workspace.ActiveScene(), nullptr);
    EXPECT_EQ(fixture.workspace.ActiveScene()->SceneId(), "main");
    EXPECT_FALSE(tree->findItems(QStringLiteral("Door"), Qt::MatchRecursive).isEmpty());
}

TEST(QtAuthoringPanelsTests, TheSceneBarPaintsAndErasesTilesInA2DScene)
{
    (void)Application();
    Fixture fixture;
    SagaEditor::SelectionManager selection;
    SagaEditor::UndoRedoStack journal;
    auto* scene = fixture.workspace.ActiveScene();
    ASSERT_NE(scene, nullptr);
    SagaEditor::WorldViewportPanel viewport;
    QWidget* frame = viewport.DockWidget();
    viewport.SetDocumentWorkspace(&fixture.workspace);
    viewport.SetSelectionManager(&selection);
    viewport.SetUndoRedoStack(&journal);
    viewport.OnInit();
    auto* surface = viewport.Widget();
    surface->resize(800, 600);
    auto* select = frame->findChild<QToolButton*>(QStringLiteral("SagaSceneSelect"));
    auto* paint = frame->findChild<QToolButton*>(QStringLiteral("SagaScenePaint"));
    auto* erase = frame->findChild<QToolButton*>(QStringLiteral("SagaSceneErase"));
    ASSERT_NE(select, nullptr);
    ASSERT_NE(paint, nullptr);
    ASSERT_NE(erase, nullptr);
    EXPECT_FALSE(paint->isVisibleTo(frame)) << "tiles are painted in a 2D scene";
    EXPECT_FALSE(erase->isVisibleTo(frame));
    ASSERT_TRUE(scene->SetDimension(SagaEditor::SceneDimension::TwoD));
    QApplication::processEvents();
    EXPECT_TRUE(paint->isVisibleTo(frame));
    EXPECT_TRUE(erase->isVisibleTo(frame));

    const auto mouse = [&](QEvent::Type type, Qt::MouseButton button, Qt::MouseButtons buttons, const QPointF& at)
    {
        QMouseEvent event(type, at, surface->mapToGlobal(at), button, buttons, Qt::NoModifier);
        QApplication::sendEvent(surface, &event);
    };
    const auto stroke = [&](const QPointF& from, const QPointF& to)
    {
        mouse(QEvent::MouseButtonPress, Qt::LeftButton, Qt::LeftButton, from);
        mouse(QEvent::MouseMove, Qt::NoButton, Qt::LeftButton, to);
        mouse(QEvent::MouseButtonRelease, Qt::LeftButton, Qt::NoButton, to);
    };
    const auto tilemap = [&]() -> std::optional<SagaEditor::Tilemap>
    {
        for (const auto& entity : scene->Entities())
            for (const auto& component : entity.components)
                if (component.type == "Tilemap") return SagaEditor::ReadTilemap(component.canonicalProperties);
        return std::nullopt;
    };
    const auto count = scene->Entities().size();
    const QPointF middle(400, 300);

    // The first stroke makes the tiles, as one step, and chooses them.
    paint->click();
    EXPECT_TRUE(paint->isChecked());
    EXPECT_TRUE(paint->toolTip().contains(QStringLiteral("Floor"))) << paint->toolTip().toStdString();
    stroke(middle, middle + QPointF(160, 0));
    ASSERT_EQ(scene->Entities().size(), count + 1);
    const auto tiles = scene->Entities().back();
    EXPECT_EQ(tiles.name, "Tiles");
    EXPECT_EQ(selection.GetPrimary(), SagaEditor::SceneSelectionId("main", tiles.entityId));
    ASSERT_TRUE(tilemap());
    const auto row = tilemap()->cells;
    ASSERT_GE(row.size(), 2U) << "a drag paints every cell it passes";
    for (const auto& cell : row)
    {
        EXPECT_EQ(cell.tileId, "floor");
        EXPECT_EQ(cell.y, row.front().y) << "one row";
    }
    EXPECT_TRUE(paint->isChecked()) << "Paint stays on for the next stroke";

    // The arrow picks another tile; the next stroke paints on the same tiles.
    ASSERT_NE(paint->menu(), nullptr);
    Q_EMIT paint->menu()->aboutToShow();
    QAction* wall = nullptr;
    for (QAction* action : paint->menu()->actions())
        if (action->text() == QStringLiteral("Wall")) wall = action;
    ASSERT_NE(wall, nullptr);
    wall->trigger();
    EXPECT_TRUE(paint->toolTip().contains(QStringLiteral("Wall")));
    stroke(middle + QPointF(0, -120), middle + QPointF(0, -120));
    EXPECT_EQ(scene->Entities().size(), count + 1);
    EXPECT_EQ(tilemap()->cells.size(), row.size() + 1);

    // Erase takes a cell away; Esc goes back to Select.
    erase->click();
    EXPECT_TRUE(erase->isChecked());
    stroke(middle, middle);
    EXPECT_EQ(tilemap()->cells.size(), row.size());
    QKeyEvent escape(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
    QApplication::sendEvent(surface, &escape);
    EXPECT_TRUE(select->isChecked());

    // Each stroke is one step back, the first takes the tiles away.
    journal.Undo();
    EXPECT_EQ(tilemap()->cells.size(), row.size() + 1);
    journal.Undo();
    journal.Undo();
    EXPECT_EQ(scene->Entities().size(), count);

    ASSERT_TRUE(scene->SetDimension(SagaEditor::SceneDimension::ThreeD));
    QApplication::processEvents();
    EXPECT_FALSE(paint->isVisibleTo(frame));
}

TEST(QtAuthoringPanelsTests, TheKitsTilesTabPaintsWithTheTileClickedInA2DScene)
{
    (void)Application();
    Fixture fixture;
    SagaEditor::SelectionManager selection;
    SagaEditor::UndoRedoStack journal;
    auto* scene = fixture.workspace.ActiveScene();
    ASSERT_NE(scene, nullptr);
    SagaEditor::WorldViewportPanel viewport;
    QWidget* frame = viewport.DockWidget();
    viewport.SetDocumentWorkspace(&fixture.workspace);
    viewport.SetSelectionManager(&selection);
    viewport.SetUndoRedoStack(&journal);
    viewport.OnInit();
    auto* surface = viewport.Widget();
    surface->resize(800, 600);
    SagaEditor::KitPanel kit;
    kit.SetDocumentWorkspace(&fixture.workspace);
    kit.SetUndoRedoStack(&journal);
    kit.SetSelectionManager(&selection);
    kit.SetBackpackFolder(fs::path(fixture.root.string() + "-kit"));
    kit.SetTilePainter([&](const std::string& tileId, const std::string& name) { viewport.PaintTiles(tileId, name); });
    kit.OnInit();
    auto* tabs = kit.Widget()->findChild<QTabBar*>(QStringLiteral("SagaKitSections"));
    auto* cards = kit.Widget()->findChild<QListWidget*>(QStringLiteral("SagaKitCards"));
    ASSERT_NE(tabs, nullptr);
    ASSERT_NE(cards, nullptr);
    const auto tabNames = [&]
    {
        QStringList names;
        for (int index = 0; index < tabs->count(); ++index) names << tabs->tabText(index);
        return names;
    };
    EXPECT_FALSE(tabNames().contains(QStringLiteral("Tiles"))) << "a 3D scene has no tiles to paint";

    ASSERT_TRUE(scene->SetDimension(SagaEditor::SceneDimension::TwoD));
    QApplication::processEvents();
    const auto names = tabNames();
    ASSERT_TRUE(names.contains(QStringLiteral("Tiles"))) << names.join(", ").toStdString();
    EXPECT_EQ(names.indexOf(QStringLiteral("Tiles")), names.indexOf(QStringLiteral("Library")) + 1)
        << "Library, Tiles, My Kit";
    tabs->setCurrentIndex(names.indexOf(QStringLiteral("Tiles")));
    QStringList shown;
    for (int row = 0; row < cards->count(); ++row) shown << cards->item(row)->text();
    // Saga's terrains follow, one card each, then Erase.
    EXPECT_EQ(shown, (QStringList{"Floor", "Wall", "Barrier", "Metal", "Grid", "Grass", "Ground", "Water", "Erase"}));

    const auto mouse = [&](QEvent::Type type, Qt::MouseButton button, Qt::MouseButtons buttons, const QPointF& at)
    {
        QMouseEvent event(type, at, surface->mapToGlobal(at), button, buttons, Qt::NoModifier);
        QApplication::sendEvent(surface, &event);
    };
    const auto click = [&](const QPointF& at)
    {
        mouse(QEvent::MouseButtonPress, Qt::LeftButton, Qt::LeftButton, at);
        mouse(QEvent::MouseButtonRelease, Qt::LeftButton, Qt::NoButton, at);
    };
    const auto tilemap = [&]() -> std::optional<SagaEditor::Tilemap>
    {
        for (const auto& entity : scene->Entities())
            for (const auto& component : entity.components)
                if (component.type == "Tilemap") return SagaEditor::ReadTilemap(component.canonicalProperties);
        return std::nullopt;
    };

    // A click on Wall paints walls in the scene, with Paint on in the scene bar.
    Q_EMIT cards->itemClicked(cards->findItems(QStringLiteral("Wall"), Qt::MatchExactly).front());
    EXPECT_EQ(viewport.TileBrush(), std::optional<std::string>("wall"));
    auto* paint = frame->findChild<QToolButton*>(QStringLiteral("SagaScenePaint"));
    ASSERT_NE(paint, nullptr);
    EXPECT_TRUE(paint->isChecked());
    EXPECT_TRUE(paint->toolTip().contains(QStringLiteral("Wall")));
    click({400, 300});
    ASSERT_TRUE(tilemap());
    ASSERT_EQ(tilemap()->cells.size(), 1U);
    EXPECT_EQ(tilemap()->cells.front().tileId, "wall");
    ASSERT_NE(cards->currentItem(), nullptr);
    EXPECT_EQ(cards->currentItem()->text(), QStringLiteral("Wall")) << "the card stays chosen";

    Q_EMIT cards->itemClicked(cards->findItems(QStringLiteral("Erase"), Qt::MatchExactly).front());
    EXPECT_EQ(viewport.TileBrush(), std::optional<std::string>(""));
    click({400, 300});
    EXPECT_TRUE(tilemap()->cells.empty());

    ASSERT_TRUE(scene->SetDimension(SagaEditor::SceneDimension::ThreeD));
    QApplication::processEvents();
    EXPECT_FALSE(tabNames().contains(QStringLiteral("Tiles")));
    EXPECT_FALSE(viewport.TileBrush().has_value()) << "a 3D scene ends painting";
}

TEST(QtAuthoringPanelsTests, LocalSessionFollowsTheServerItsPlayersAndWhatEachObjectSends)
{
    (void)Application();
    Fixture fixture;
    SagaEditor::SelectionManager selection;
    auto panel = SagaEditor::LocalSessionPanel::Create();
    EXPECT_EQ(panel->GetPanelId(), "saga.panel.local_session");
    EXPECT_EQ(panel->GetTitle(), "Local Session");
    SagaEditor::LocalPlaySession play;
    panel->SetSelectionManager(&selection);
    panel->SetDocumentWorkspace(&fixture.workspace);
    panel->SetSource([&] { return play; });
    panel->OnInit();
    EXPECT_EQ(panel->SummaryText().rfind("Press Play", 0), 0U) << panel->SummaryText();
    auto* events = panel->Widget()->findChild<QTreeWidget*>(QStringLiteral("SagaLocalSessionEvents"));
    auto* network = panel->Widget()->findChild<QTreeWidget*>(QStringLiteral("SagaLocalSessionNetwork"));
    auto* note = panel->Widget()->findChild<QLabel*>(QStringLiteral("SagaLocalSessionNetworkNote"));
    ASSERT_NE(events, nullptr);
    ASSERT_NE(network, nullptr);
    ASSERT_NE(note, nullptr);

    play.playSessionId = "editor-play-1";
    play.starting = true;
    play.players = 2;
    panel->Refresh();
    EXPECT_EQ(panel->SummaryText(), "Starting the server and 2 player windows.");

    // The game's own report: the door moves every frame, the root sends a score.
    const auto report = fixture.root / "net-cost.json";
    Write(report, R"({"format":"saga.net-cost/1","role":"server","playerName":"","players":2,"sendRateHz":30,)"
        R"("seconds":1.0,"wireBytesPerSecond":4096.0,"partsBytesPerSecond":3000.0,"lines":[)"
        R"({"kind":"world","entity":"door","name":"Door","behavior":"","detail":"position, rotation",)"
        R"("bytesPerSecond":2900.0,"sendsPerSecond":30.0,"recipients":2},)"
        R"({"kind":"shared","entity":"root","name":"Root","behavior":"Game.Score","detail":"Screen.Text",)"
        R"("bytesPerSecond":80.0,"sendsPerSecond":1.0,"recipients":2}]})");
    play.starting = false;
    play.playing = true;
    play.playersJoined = 2;
    play.reports = {report};
    panel->Refresh();
    EXPECT_EQ(panel->SummaryText(), "The server is running and 2 of 2 players have joined.");
    QStringList processes;
    for (auto* name : panel->Widget()->findChildren<QLabel*>(QStringLiteral("SagaLocalSessionProcessName")))
        processes << name->text();
    EXPECT_EQ(processes, (QStringList{QStringLiteral("Server"), QStringLiteral("Player 1"), QStringLiteral("Player 2")}))
        << "the bar shows each process";
    EXPECT_EQ(events->headerItem()->text(0), QStringLiteral("TICK"));
    ASSERT_EQ(events->topLevelItemCount(), 4);
    EXPECT_EQ(events->topLevelItem(0)->text(1), QStringLiteral("Server"));
    EXPECT_EQ(events->topLevelItem(0)->text(3), QStringLiteral("Starting"));
    EXPECT_EQ(events->topLevelItem(3)->text(1), QStringLiteral("Player 2"));
    EXPECT_EQ(events->topLevelItem(3)->text(4), QStringLiteral("2 of 2"));
    ASSERT_EQ(network->topLevelItemCount(), 2) << "every sender while nothing is chosen";
    EXPECT_EQ(network->topLevelItem(0)->text(1), QStringLiteral("Door")) << "most expensive first";
    EXPECT_EQ(network->topLevelItem(0)->text(0), QStringLiteral("Server"));
    EXPECT_TRUE(note->text().contains(QStringLiteral("measured once a second")));

    // A click on a row chooses its object, and the table follows it.
    Q_EMIT network->itemClicked(network->topLevelItem(0), 0);
    EXPECT_EQ(selection.GetPrimary(), SagaEditor::SceneSelectionId("main", "door"));
    ASSERT_EQ(network->topLevelItemCount(), 1);
    EXPECT_EQ(note->text(), QStringLiteral("Following Door."));
    auto* following = panel->Widget()->findChild<QLabel*>(QStringLiteral("SagaLocalSessionFollowing"));
    ASSERT_NE(following, nullptr);
    EXPECT_EQ(following->text(), QStringLiteral("Following Door")) << "beside the tabs, as in the design";
    auto* follow = panel->Widget()->findChild<QCheckBox*>(QStringLiteral("SagaLocalSessionFollow"));
    ASSERT_NE(follow, nullptr);
    follow->setChecked(false);
    EXPECT_EQ(network->topLevelItemCount(), 2);

    play.playing = false;
    play.players = 0;
    panel->Refresh();
    ASSERT_EQ(events->topLevelItemCount(), 5);
    EXPECT_EQ(events->topLevelItem(4)->text(3), QStringLiteral("Stopped"));
    EXPECT_EQ(events->topLevelItem(4)->text(1), QStringLiteral("Server"));
    EXPECT_EQ(panel->SummaryText().rfind("The last Play stopped", 0), 0U);

    // A recorded Play: once it stops, what each process kept in step shows by tick.
    auto* record = panel->Widget()->findChild<QCheckBox*>(QStringLiteral("SagaLocalSessionRecord"));
    ASSERT_NE(record, nullptr);
    EXPECT_FALSE(panel->RecordNextPlay()) << "recording waits until it is asked for";
    record->setChecked(true);
    EXPECT_TRUE(panel->RecordNextPlay());
    SagaEngine::ECS::EnsureStandardComponentsRegistered();
    SagaEngine::ECS::WorldState world;
    (void)world.CreateEntity();
    SagaEngine::Replay::MultiplayerRecording tape("game", 60);
    SagaEngine::Replay::NetCheckpoint frame;
    frame.state = {{4, "OpeningDoor", "open", false}, {1, "Game.Score", "score", std::int32_t{3}}};
    ASSERT_EQ(tape.Capture(410, world, frame), SagaEngine::Replay::WorldRecordResult::Ok);
    const auto recording = fixture.root / "net-record.saganet";
    ASSERT_EQ(tape.Save(recording), SagaEngine::Replay::WorldRecordResult::Ok);
    play.playSessionId = "editor-play-2";
    play.playing = true;
    play.players = 1;
    play.playersJoined = 1;
    play.recordings = {recording, fixture.root / "net-record.player-1.saganet"};
    play.reports = {report};
    panel->Refresh();
    auto* eventsNote = panel->Widget()->findChild<QLabel*>(QStringLiteral("SagaLocalSessionEventsNote"));
    ASSERT_NE(eventsNote, nullptr);
    EXPECT_TRUE(eventsNote->text().startsWith(QStringLiteral("Recording."))) << eventsNote->text().toStdString();
    play.playing = false;
    panel->Refresh();
    ASSERT_EQ(panel->Recorded().events.size(), 2U);
    QTreeWidgetItem* tick = events->topLevelItem(events->topLevelItemCount() - 2);
    EXPECT_EQ(tick->text(0), QStringLiteral("410"));
    EXPECT_EQ(tick->text(1), QStringLiteral("Server"));
    EXPECT_EQ(tick->text(2), QStringLiteral("OpeningDoor"));
    EXPECT_EQ(tick->text(3), QStringLiteral("State published"));
    EXPECT_EQ(tick->text(4), QStringLiteral("open = false"));
    EXPECT_NE(tick->foreground(4).color(), events->palette().color(QPalette::Link)) << "only a number is measured";
    QTreeWidgetItem* score = events->topLevelItem(events->topLevelItemCount() - 1);
    EXPECT_EQ(score->text(2), QStringLiteral("Game.Score"));
    EXPECT_EQ(score->text(4), QStringLiteral("score = 3"));
    EXPECT_EQ(score->foreground(4).color(), events->palette().color(QPalette::Link)) << "a number takes the accent";
    EXPECT_EQ(score->background(0).style(), Qt::NoBrush) << "nothing is followed yet";
    follow->setChecked(true);
    selection.SetSelection(SagaEditor::SceneSelectionId("main", "root"));
    score = events->topLevelItem(events->topLevelItemCount() - 1);
    EXPECT_NE(score->background(0).style(), Qt::NoBrush) << "the chosen object's behavior stands out";
    EXPECT_EQ(events->topLevelItem(events->topLevelItemCount() - 2)->background(0).style(), Qt::NoBrush);
    EXPECT_TRUE(eventsNote->text().contains(QStringLiteral("Player 1 saved no recording.")))
        << "a missing recording is named";
    panel->OnShutdown();
}

TEST(QtAuthoringPanelsTests, KitTemplatesBuildAWholeGameAndAddTheControlsItReads)
{
    (void)Application();
    Fixture fixture;
    const auto controlled = fixture.root / "Controlled";
    Write(controlled / "Project.sagaproj", "{}\n");
    Write(controlled / "Scene.sagascene", R"({"schemaVersion":1,"sceneId":"main","entities":[]})");
    Write(controlled / "Input/Input.saga.json",
        R"({"actions":[{"actionId":"Interact","bindings":[{"control":"E","device":"Keyboard","displayName":"Keyboard E"}],"displayName":"Interact","runtimeRole":"Gameplay"}],"inputMapId":"controlled.input","schemaVersion":1})");
    fs::create_directories(controlled / "Scripts");
    auto client = std::make_shared<FakeClient>();
    client->result = fixture.client->result;
    client->result.project.projectRoot = controlled;
    client->result.project.manifestPath = controlled / "Project.sagaproj";
    client->result.project.sources = {
        {"scene", "main", "scene", "Scene.sagascene", controlled / "Scene.sagascene"},
        {"inputMap", "input", "input-map", "Input/Input.saga.json", controlled / "Input/Input.saga.json"},
        {"scriptFolder", "scripts", "csharp", "Scripts", controlled / "Scripts"}};
    SagaEditor::EditorDocumentWorkspace workspace{client};
    ASSERT_TRUE(workspace.OpenProject(controlled));

    SagaEditor::SelectionManager selection;
    SagaEditor::UndoRedoStack journal;
    SagaEditor::KitPanel kit;
    kit.SetDocumentWorkspace(&workspace);
    kit.SetUndoRedoStack(&journal);
    kit.SetSelectionManager(&selection);
    kit.SetBackpackFolder(fixture.root / "Backpack");
    kit.SetSagaAssetsFolder(fs::path(SAGA_SOURCE_ROOT) / "Engine" / "Content" / "Editor" / "SagaAssets");
    kit.OnInit();
    auto* cards = kit.Widget()->findChild<QListWidget*>("SagaKitCards");
    auto* category = kit.Widget()->findChild<QComboBox*>("SagaKitCategory");
    ASSERT_TRUE(cards && category);

    // Whole games start the first page, and have a shelf of their own.
    ASSERT_GT(cards->count(), 1);
    EXPECT_EQ(cards->item(0)->text().toUpper(), QStringLiteral("START FROM A WHOLE GAME"));
    const int templates = category->findData(QStringLiteral("templates"));
    ASSERT_GE(templates, 0);
    category->setCurrentIndex(templates);
    const auto obby = cards->findItems(QStringLiteral("Obstacle Course"), Qt::MatchExactly);
    ASSERT_EQ(obby.size(), 1);
    EXPECT_FALSE(obby.front()->icon().isNull());

    // One double-click: the whole course, its C# and its controls.
    auto* scene = workspace.ActiveScene();
    ASSERT_NE(scene, nullptr);
    Q_EMIT cards->itemActivated(obby.front());
    ASSERT_GT(scene->Entities().size(), 15u);
    const auto* player = scene->FindEntity("player");
    ASSERT_NE(player, nullptr);
    ASSERT_TRUE(player->parentEntityId.has_value());
    EXPECT_EQ(scene->FindEntity(*player->parentEntityId)->name, "Obstacle Course");
    for (const char* file : {"JumpingPlayer.cs", "SpinningBar.cs", "FallingPlatform.cs", "GoalFlag.cs", "LavaFloor.cs"})
        EXPECT_TRUE(std::any_of(workspace.Scripts().begin(), workspace.Scripts().end(), [file](const auto& script)
            { return script->Snapshot().canonicalSourcePath.filename() == file; })) << file;
    const auto& map = workspace.InputMaps().front()->Text();
    EXPECT_NE(map.find("\"Move\""), std::string::npos);
    EXPECT_NE(map.find("\"Jump\""), std::string::npos);
    EXPECT_NE(map.find("\"Restart\""), std::string::npos);
    EXPECT_NE(map.find("\"Interact\""), std::string::npos) << "the project's own controls stay";

    // Undo takes the whole course away in one step.
    journal.Undo();
    EXPECT_TRUE(scene->Entities().empty());
    kit.OnShutdown();
}

namespace
{
/// A project with a controls file, for parts that read controls.
struct ControlledProject
{
    fs::path root;
    std::shared_ptr<FakeClient> client = std::make_shared<FakeClient>();
    SagaEditor::EditorDocumentWorkspace workspace{client};

    ControlledProject(const fs::path& at, const FakeClient& like)
        : root(at)
    {
        Write(root / "Project.sagaproj", "{}\n");
        Write(root / "Scene.sagascene", R"({"schemaVersion":1,"sceneId":"main","entities":[]})");
        Write(root / "Input/Input.saga.json",
            R"({"actions":[{"actionId":"Interact","bindings":[{"control":"E","device":"Keyboard","displayName":"Keyboard E"}],"displayName":"Interact","runtimeRole":"Gameplay"}],"inputMapId":"controlled.input","schemaVersion":1})");
        fs::create_directories(root / "Scripts");
        client->result = like.result;
        client->result.project.projectRoot = root;
        client->result.project.manifestPath = root / "Project.sagaproj";
        client->result.project.sources = {
            {"scene", "main", "scene", "Scene.sagascene", root / "Scene.sagascene"},
            {"inputMap", "input", "input-map", "Input/Input.saga.json", root / "Input/Input.saga.json"},
            {"scriptFolder", "scripts", "csharp", "Scripts", root / "Scripts"}};
        EXPECT_TRUE(workspace.OpenProject(root));
    }
};
} // namespace

TEST(QtAuthoringPanelsTests, MyKitCarriesAPartsModelsCodeAndControlsToAnotherProject)
{
    (void)Application();
    Fixture fixture;
    const auto backpack = fixture.root / "Backpack";
    ControlledProject first(fixture.root / "First", *fixture.client);
    ControlledProject second(fixture.root / "Second", *fixture.client);

    const auto makeKit = [&](SagaEditor::KitPanel& kit, SagaEditor::EditorDocumentWorkspace& workspace,
                             SagaEditor::SelectionManager& selection, SagaEditor::UndoRedoStack& journal)
    {
        kit.SetDocumentWorkspace(&workspace);
        kit.SetUndoRedoStack(&journal);
        kit.SetSelectionManager(&selection);
        kit.SetBackpackFolder(backpack);
        kit.SetSagaAssetsFolder(fs::path(SAGA_SOURCE_ROOT) / "Engine" / "Content" / "Editor" / "SagaAssets");
        kit.OnInit();
    };
    SagaEditor::SelectionManager selection;
    SagaEditor::UndoRedoStack journal;
    SagaEditor::KitPanel kit;
    makeKit(kit, first.workspace, selection, journal);
    auto* cards = kit.Widget()->findChild<QListWidget*>("SagaKitCards");
    auto* sections = kit.Widget()->findChild<QTabBar*>("SagaKitSections");
    auto* save = kit.Widget()->findChild<QToolButton*>("SagaKitSave");
    auto* importButton = kit.Widget()->findChild<QToolButton*>("SagaKitImport");
    auto* undoDelete = kit.Widget()->findChild<QToolButton*>("SagaKitUndoDelete");
    auto* notice = kit.Widget()->findChild<QLabel*>("SagaKitNotice");
    ASSERT_TRUE(cards && sections && save && importButton && undoDelete && notice);

    // A Jumping Player in the first project: it wears the Pearl model and
    // its C# reads Move and Jump.
    ShowWholeLibrary(kit.Widget());
    const auto jumper = cards->findItems(QStringLiteral("Jumping Player"), Qt::MatchExactly);
    ASSERT_EQ(jumper.size(), 1);
    Q_EMIT cards->itemActivated(jumper.front());
    ASSERT_NE(first.workspace.ActiveScene()->FindEntity("player"), nullptr) << notice->text().toStdString();
    selection.SetSelection(SagaEditor::SceneSelectionId("main", "player"));

    // Saved, it takes its C#, its model and its controls along.
    sections->setCurrentIndex(1);
    EXPECT_TRUE(importButton->isVisibleTo(kit.Widget()));
    save->click();
    const auto saved = backpack / "Player.sagaitem";
    ASSERT_TRUE(fs::is_regular_file(saved / "item.json")) << notice->text().toStdString();
    EXPECT_TRUE(fs::is_regular_file(saved / "scripts" / "JumpingPlayer.cs"));
    EXPECT_TRUE(fs::is_regular_file(saved / "models" / "saga.pearl.asset.json"));
    // Close the reader before moving the parent directory on Windows.
    const auto item = nlohmann::json::parse(std::ifstream(saved / "item.json"));
    std::set<std::string> controls;
    for (const auto& action : item["controls"]) controls.insert(action["actionId"].get<std::string>());
    EXPECT_TRUE(controls.contains("Move") && controls.contains("Jump")) << item.dump();

    // Filed in a folder with a description, it shows under the folder's heading.
    const auto playerCard = [&]
    {
        for (int row = 0; row < cards->count(); ++row)
            if (cards->item(row)->text() == QStringLiteral("Player") &&
                !cards->item(row)->data(SagaEditor::kKitCardHeaderRole).toBool())
                return cards->item(row);
        return static_cast<QListWidgetItem*>(nullptr);
    };
    std::vector<std::string> foldersOffered;
    kit.SetPartDetailsAsker([&](const std::string&, const SagaEditor::KitPartDetails& now,
                                const std::vector<std::string>& folders)
    {
        foldersOffered = folders;
        auto changed = now;
        changed.folder = "Heroes";
        changed.description = "Jumps over everything.";
        return std::optional<SagaEditor::KitPartDetails>(changed);
    });
    const auto runMenuAction = [&](QListWidgetItem* card, const char* name)
    {
        cards->setCurrentItem(card);
        QTimer::singleShot(0, [&, name]
        {
            for (auto* menu : QApplication::topLevelWidgets())
                if (auto* shown = qobject_cast<QMenu*>(menu); shown && shown->isVisible())
                {
                    for (auto* action : shown->findChildren<QAction*>())
                        if (action->objectName() == QString::fromLatin1(name)) action->trigger();
                    shown->close();
                }
        });
        Q_EMIT cards->customContextMenuRequested(cards->visualItemRect(card).center());
    };
    ASSERT_NE(playerCard(), nullptr);
    runMenuAction(playerCard(), "SagaKitChangePart");
    EXPECT_TRUE(fs::is_regular_file(backpack / "Heroes" / "Player.sagaitem" / "item.json"))
        << notice->text().toStdString();
    ASSERT_NE(playerCard(), nullptr);
    bool heading = false;
    for (int row = 0; row < cards->count(); ++row)
        heading = heading || (cards->item(row)->data(SagaEditor::kKitCardHeaderRole).toBool() &&
                              cards->item(row)->text() == QStringLiteral("Heroes"));
    EXPECT_TRUE(heading);

    // Updating keeps the earlier version, which can come back.
    runMenuAction(playerCard(), "SagaKitUpdatePart");
    const auto parts = SagaEditor::LoadBackpack(backpack);
    ASSERT_EQ(parts.size(), 1u);
    EXPECT_EQ(parts.front().version, 2);
    EXPECT_EQ(parts.front().subcategory, "Heroes");
    EXPECT_EQ(SagaEditor::SavedVersions(parts.front()), std::vector<int>{1});
    ASSERT_TRUE(SagaEditor::RestoreSavedVersion(parts.front(), 1).empty());
    EXPECT_EQ(SagaEditor::SavedVersions(SagaEditor::LoadBackpack(backpack).front()), (std::vector<int>{2, 1}));

    // Shared as one file and imported again, it sits beside the first.
    const auto shared = fixture.root / "Player.sagapart";
    kit.SetPartFileAsker([&](bool, const std::string&) { return shared; });
    runMenuAction(playerCard(), "SagaKitSharePart");
    ASSERT_TRUE(fs::is_regular_file(shared)) << notice->text().toStdString();
    importButton->click();
    EXPECT_TRUE(fs::is_regular_file(backpack / "Player 2.sagaitem" / "models" / "saga.pearl.asset.json"))
        << notice->text().toStdString();

    // Deleted, it can be brought back.
    runMenuAction(playerCard(), "SagaKitDeletePart");
    EXPECT_FALSE(fs::exists(backpack / "Heroes" / "Player.sagaitem"));
    EXPECT_TRUE(undoDelete->isVisibleTo(kit.Widget()));
    undoDelete->click();
    EXPECT_TRUE(fs::is_regular_file(backpack / "Heroes" / "Player.sagaitem" / "item.json"));
    kit.OnShutdown();

    // In another project it arrives with its model and its controls.
    SagaEditor::SelectionManager otherSelection;
    SagaEditor::UndoRedoStack otherJournal;
    SagaEditor::KitPanel other;
    makeKit(other, second.workspace, otherSelection, otherJournal);
    auto* otherCards = other.Widget()->findChild<QListWidget*>("SagaKitCards");
    auto* otherSections = other.Widget()->findChild<QTabBar*>("SagaKitSections");
    otherSections->setCurrentIndex(1);
    QListWidgetItem* mine = nullptr;
    for (int row = 0; row < otherCards->count(); ++row)
        if (otherCards->item(row)->text() == QStringLiteral("Player 2")) mine = otherCards->item(row);
    ASSERT_NE(mine, nullptr);
    Q_EMIT otherCards->itemActivated(mine);
    EXPECT_NE(second.workspace.ActiveScene()->FindEntity("player"), nullptr);
    EXPECT_TRUE(fs::is_regular_file(second.root / "Content" / "Models" / "saga.pearl" / "model.asset.json"));
    const auto& map = second.workspace.InputMaps().front()->Text();
    EXPECT_NE(map.find("\"Jump\""), std::string::npos) << map;
    EXPECT_TRUE(std::any_of(second.workspace.Scripts().begin(), second.workspace.Scripts().end(), [](const auto& script)
        { return script->Snapshot().canonicalSourcePath.filename() == "JumpingPlayer.cs"; }));
    other.OnShutdown();
}

TEST(QtAuthoringPanelsTests, InThisProjectFindsCopiesUpdatesAndReplacesThemAndTakesOutUnusedModels)
{
    (void)Application();
    Fixture fixture;
    const auto backpack = fixture.root / "Backpack";
    ControlledProject project(fixture.root / "Uses", *fixture.client);
    SagaEditor::SelectionManager selection;
    SagaEditor::UndoRedoStack journal;
    SagaEditor::KitPanel kit;
    kit.SetDocumentWorkspace(&project.workspace);
    kit.SetUndoRedoStack(&journal);
    kit.SetSelectionManager(&selection);
    kit.SetBackpackFolder(backpack);
    kit.SetSagaAssetsFolder(fs::path(SAGA_SOURCE_ROOT) / "Engine" / "Content" / "Editor" / "SagaAssets");
    kit.OnInit();
    auto* cards = kit.Widget()->findChild<QListWidget*>("SagaKitCards");
    auto* sections = kit.Widget()->findChild<QTabBar*>("SagaKitSections");
    auto* save = kit.Widget()->findChild<QToolButton*>("SagaKitSave");
    auto* notice = kit.Widget()->findChild<QLabel*>("SagaKitNotice");
    ASSERT_TRUE(cards && sections && save && notice);
    auto& scene = *project.workspace.ActiveScene();
    const auto find = [&](const char* title) -> QListWidgetItem*
    {
        for (int row = 0; row < cards->count(); ++row)
            if (cards->item(row)->text() == QString::fromLatin1(title) &&
                !cards->item(row)->data(SagaEditor::kKitCardHeaderRole).toBool())
                return cards->item(row);
        return nullptr;
    };
    const auto runMenuAction = [&](QListWidgetItem* card, const char* name)
    {
        bool ran = false;
        cards->setCurrentItem(card);
        QTimer::singleShot(0, [&, name]
        {
            for (auto* menu : QApplication::topLevelWidgets())
                if (auto* shown = qobject_cast<QMenu*>(menu); shown && shown->isVisible())
                {
                    for (auto* action : shown->findChildren<QAction*>())
                        if (action->objectName() == QString::fromLatin1(name)) { action->trigger(); ran = true; }
                    shown->close();
                }
        });
        Q_EMIT cards->customContextMenuRequested(cards->visualItemRect(card).center());
        return ran;
    };

    // Two coins and a Pearl model from the Library.
    ShowWholeLibrary(kit.Widget());
    Q_EMIT cards->itemActivated(find("Coin"));
    Q_EMIT cards->itemActivated(find("Coin"));
    ASSERT_NE(find("Pearl"), nullptr);
    sections->setCurrentIndex(0);
    kit.Widget()->findChild<QLineEdit*>("SagaKitSearch")->setText(QStringLiteral("pearl"));
    ASSERT_NE(find("Pearl"), nullptr);
    cards->setCurrentItem(find("Pearl"));
    kit.Widget()->findChild<QToolButton*>("SagaKitPlaceModel")->click();
    kit.Widget()->findChild<QLineEdit*>("SagaKitSearch")->clear();
    const auto coins = scene.Entities().size();
    ASSERT_GE(coins, 3u) << notice->text().toStdString();

    // In this project: each part with its copies, and the models kept.
    sections->setCurrentIndex(3);
    ASSERT_NE(find("Coin"), nullptr);
    EXPECT_EQ(find("Coin")->data(SagaEditor::kKitCardTaglineRole).toString(), QStringLiteral("2 copies"));
    ASSERT_NE(find("Pearl"), nullptr) << "the model, by the mesh its object shows";
    Q_EMIT cards->itemActivated(find("Coin"));
    EXPECT_EQ(selection.Count(), 2u) << "a double-click selects every copy";

    // Replaced with the part last chosen in the Library, as one step.
    sections->setCurrentIndex(0);
    ShowWholeLibrary(kit.Widget());
    cards->setCurrentItem(find("Big Star"));
    sections->setCurrentIndex(3);
    ASSERT_TRUE(runMenuAction(find("Coin"), "SagaKitReplaceCopies"));
    EXPECT_EQ(find("Coin"), nullptr) << notice->text().toStdString();
    ASSERT_NE(find("Big Star"), nullptr);
    EXPECT_EQ(find("Big Star")->data(SagaEditor::kKitCardTaglineRole).toString(), QStringLiteral("2 copies"));
    journal.Undo();
    kit.Widget()->findChild<QLineEdit*>("SagaKitSearch")->setText(QStringLiteral("c"));
    kit.Widget()->findChild<QLineEdit*>("SagaKitSearch")->clear();
    ASSERT_NE(find("Coin"), nullptr) << "one Undo brings the coins back";
    journal.Redo();

    // A My Kit part's copies follow its newer version.
    const auto star = std::find_if(scene.Entities().begin(), scene.Entities().end(),
        [](const auto& entity) { return entity.name == "Big Star"; });
    ASSERT_NE(star, scene.Entities().end());
    const std::string starId = star->entityId;
    selection.SetSelection(SagaEditor::SceneSelectionId("main", starId));
    sections->setCurrentIndex(1);
    save->click();
    ASSERT_NE(find("Big Star"), nullptr);
    Q_EMIT cards->itemActivated(find("Big Star"));
    Q_EMIT cards->itemActivated(find("Big Star"));
    ASSERT_TRUE(SagaEditor::SaveToBackpack(project.workspace, starId,
        SagaEditor::KitSaveOptions{"Big Star", {}, "Brighter"}, backpack, true).empty());
    kit.SetBackpackFolder(backpack);
    sections->setCurrentIndex(3);
    QListWidgetItem* mine = nullptr;
    for (int row = 0; row < cards->count(); ++row)
        if (cards->item(row)->data(SagaEditor::kKitCardTagRole).toString() == QStringLiteral("UPDATE"))
            mine = cards->item(row);
    ASSERT_NE(mine, nullptr) << "the copies of version 1 can take version 2";
    ASSERT_TRUE(runMenuAction(mine, "SagaKitUpdateCopies"));
    for (int row = 0; row < cards->count(); ++row)
        EXPECT_NE(cards->item(row)->data(SagaEditor::kKitCardTagRole).toString(), QStringLiteral("UPDATE"));

    // A model nothing wears any more can be taken out of the project.
    std::vector<std::string> pearls;
    for (const auto& entity : scene.Entities())
        for (const auto& component : entity.components)
            if (component.type == "MeshRenderer" && component.canonicalProperties.find("saga.pearl.mesh") != std::string::npos)
                pearls.push_back(entity.entityId);
    ASSERT_FALSE(pearls.empty());
    ASSERT_TRUE(SagaEditor::SceneDocumentTransaction(scene, journal).DeleteEntities(pearls));
    ASSERT_TRUE(project.workspace.SaveAll());
    kit.Widget()->findChild<QLineEdit*>("SagaKitSearch")->setText(QStringLiteral("saga.pearl"));
    kit.Widget()->findChild<QLineEdit*>("SagaKitSearch")->clear();
    QListWidgetItem* unused = nullptr;
    for (int row = 0; row < cards->count(); ++row)
        if (cards->item(row)->data(SagaEditor::kKitCardTagRole).toString() == QStringLiteral("UNUSED"))
            unused = cards->item(row);
    ASSERT_NE(unused, nullptr);
    ASSERT_TRUE(runMenuAction(unused, "SagaKitRemoveModel"));
    EXPECT_FALSE(fs::exists(project.root / "Content" / "Models" / "saga.pearl")) << notice->text().toStdString();
    std::ifstream manifest(project.root / "Project.sagaproj");
    std::ostringstream text;
    text << manifest.rdbuf();
    EXPECT_EQ(text.str().find("saga.pearl"), std::string::npos);
    kit.OnShutdown();
}

TEST(QtAuthoringPanelsTests, SlashAddsAPartByNameAndTheLibrarySuggestsWhatGoesWithIt)
{
    (void)Application();
    Fixture fixture;
    ControlledProject project(fixture.root / "Quick", *fixture.client);
    SagaEditor::SelectionManager selection;
    SagaEditor::UndoRedoStack journal;
    SagaEditor::KitPanel kit;
    kit.SetDocumentWorkspace(&project.workspace);
    kit.SetUndoRedoStack(&journal);
    kit.SetSelectionManager(&selection);
    kit.SetBackpackFolder(fixture.root / "Backpack");
    kit.SetSagaAssetsFolder(fs::path(SAGA_SOURCE_ROOT) / "Engine" / "Content" / "Editor" / "SagaAssets");
    kit.OnInit();
    QWidget host;
    host.resize(800, 600);
    host.show();
    auto& scene = *project.workspace.ActiveScene();

    // The quick insert: type a name, Enter adds the first match.
    kit.OpenQuickInsert(&host);
    QFrame* popup = nullptr;
    for (auto* top : QApplication::topLevelWidgets())
        if (top->objectName() == QStringLiteral("SagaKitQuickInsert") && top->isVisible()) popup = qobject_cast<QFrame*>(top);
    ASSERT_NE(popup, nullptr);
    auto* box = popup->findChild<QLineEdit*>("SagaKitQuickInsertSearch");
    auto* results = popup->findChild<QListWidget*>("SagaKitQuickInsertResults");
    ASSERT_TRUE(box && results);
    box->setText(QStringLiteral("locked door"));
    ASSERT_GT(results->count(), 0);
    EXPECT_TRUE(results->item(0)->text().startsWith(QStringLiteral("Locked Door")));
    Q_EMIT box->returnPressed();
    EXPECT_NE(scene.FindEntity("locked-door"), nullptr);

    // The Library's first page then suggests its Key, and a player for it.
    auto* cards = kit.Widget()->findChild<QListWidget*>("SagaKitCards");
    auto* category = kit.Widget()->findChild<QComboBox*>("SagaKitCategory");
    category->setCurrentIndex(category->findData(QStringLiteral("home")));
    QApplication::processEvents();
    int heading = -1;
    for (int row = 0; row < cards->count(); ++row)
        if (cards->item(row)->text() == QStringLiteral("Suggested for this scene")) heading = row;
    ASSERT_GE(heading, 0);
    ASSERT_LT(heading + 1, cards->count());
    EXPECT_EQ(cards->item(heading + 1)->text(), QStringLiteral("Key"));
    EXPECT_EQ(cards->item(heading + 1)->data(SagaEditor::kKitCardTaglineRole).toString(),
              QStringLiteral("Opens the Locked Door"));

    // An empty box lists the suggestions; arrows choose, Enter adds.
    kit.OpenQuickInsert(&host);
    popup = nullptr;
    for (auto* top : QApplication::topLevelWidgets())
        if (top->objectName() == QStringLiteral("SagaKitQuickInsert") && top->isVisible()) popup = qobject_cast<QFrame*>(top);
    ASSERT_NE(popup, nullptr);
    results = popup->findChild<QListWidget*>("SagaKitQuickInsertResults");
    box = popup->findChild<QLineEdit*>("SagaKitQuickInsertSearch");
    ASSERT_GT(results->count(), 0);
    EXPECT_TRUE(results->item(0)->text().startsWith(QStringLiteral("Key")));
    Q_EMIT box->returnPressed();
    EXPECT_NE(scene.FindEntity("key"), nullptr);
    kit.OnShutdown();
}
