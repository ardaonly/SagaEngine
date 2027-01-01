// SPDX-License-Identifier: MPL-2.0
/// @file QtAuthoringKitTests.cpp
/// @brief Qt authoring panel tests for the Kit and its library.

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
