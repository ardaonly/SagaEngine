// SPDX-License-Identifier: MPL-2.0
/// @file QtAuthoringHierarchyTests.cpp
/// @brief Qt authoring panel tests for the Hierarchy, scenes and local sessions.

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
