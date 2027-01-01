// SPDX-License-Identifier: MPL-2.0
/// @file QtAuthoringCodeBoxTests.cpp
/// @brief Qt authoring panel tests for the Code Box.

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
