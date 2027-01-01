// SPDX-License-Identifier: MPL-2.0
/// @file QtAuthoringMyKitTests.cpp
/// @brief Qt authoring panel tests for Kit templates, My Kit, In this project
///        and adding parts by name.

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
