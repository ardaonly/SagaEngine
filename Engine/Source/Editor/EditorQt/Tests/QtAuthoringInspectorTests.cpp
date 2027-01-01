// SPDX-License-Identifier: MPL-2.0
/// @file QtAuthoringInspectorTests.cpp
/// @brief Qt authoring panel tests for the Inspector: names, scripts, coop links,
///        components and what closing it takes along.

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
