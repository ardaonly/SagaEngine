// SPDX-License-Identifier: MPL-2.0
#include "SagaEditor/Commands/UndoRedoStack.h"
#include "SagaEditor/Panels/HierarchyPanel.h"
#include "SagaEditor/Panels/WorldViewportPanel.h"
#include "SagaEditor/SceneEditing/SceneSelectionIdentity.h"
#include "SagaEditor/Selection/SelectionManager.h"
#include "SagaEditor/Workspace/EditorDocumentWorkspace.h"

#include "../Private/SagaEditorQt/Panels/ObjectPaintTool.h"

#include <QAction>
#include <QCheckBox>
#include <QDialogButtonBox>
#include <QApplication>
#include <QDialog>
#include <QDoubleSpinBox>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPushButton>
#include <QSpinBox>
#include <QTemporaryDir>
#include <QTimer>
#include <QTreeWidget>
#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <memory>

namespace
{
class PathProjectClient final : public SagaEditor::IProjectToolClient
{
public:
    SagaEditor::ProjectToolResult Validate(const std::filesystem::path& manifest) const override
    {
        const auto root = manifest.parent_path();
        SagaEditor::ProjectToolResult result;
        result.passed = true;
        result.project.projectId = "f2ea2b57-ed20-4daa-87ee-acaf79681b5b";
        result.project.displayName = "Path test";
        result.project.projectRoot = root;
        result.project.manifestPath = manifest;
        result.project.sources = {
            {"scene", "main", "scene", "Scene.sagascene", root / "Scene.sagascene"}};
        return result;
    }
    SagaEditor::ProjectToolResult CreateStarterArena(
        const SagaEditor::ProjectTemplateRequest&) const override { return {}; }
};

// Destroy an application we own before Qt thread-local storage is torn down.
struct PlacementApplication
{
    int argc = 1;
    char name[32] = "SagaPathPlacementTests";
    char* argv[2] = {name, nullptr};
    std::unique_ptr<QApplication> app;

    PlacementApplication()
    {
        if (QApplication::instance()) return;
        qputenv("QT_QPA_PLATFORM", "offscreen");
        app = std::make_unique<QApplication>(argc, argv);
    }
};

void ExercisePlacementPanel(bool scatter, bool flat = false)
{
    PlacementApplication application;
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const auto root = std::filesystem::path(directory.path().toStdWString());
    std::ofstream(root / "Project.sagaproj") << "{}\n";
    std::ofstream(root / "Scene.sagascene") << R"({"schemaVersion":1,"sceneId":"main","entities":[
        {"entityId":"root","name":"Root","components":[
            {"type":"Transform","position":[0,0,0],"rotation":[0,0,0,1],"scale":[1,1,1]}]},
        {"entityId":"door","parentEntityId":"root","name":"Door","components":[
            {"type":"Transform","position":[0,0,0],"rotation":[0,0,0,1],"scale":[1,1,1]}]}
    ]})";
    SagaEditor::EditorDocumentWorkspace workspace(std::make_shared<PathProjectClient>());
    ASSERT_TRUE(workspace.OpenProject(root));
    SagaEditor::SelectionManager selection;
    SagaEditor::UndoRedoStack journal;
    QWidget dock;
    SagaEditor::HierarchyPanel hierarchy;
    hierarchy.Widget()->setParent(&dock);
    hierarchy.SetDocumentWorkspace(&workspace);
    hierarchy.SetSelectionManager(&selection);
    hierarchy.SetUndoRedoStack(&journal);
    hierarchy.OnInit();
    auto* tree = hierarchy.Widget()->findChild<QTreeWidget*>("SagaHierarchyTree");
    ASSERT_TRUE(tree);
    auto* repeat = tree->findChild<QAction*>(scatter ? "saga.hierarchy.scatter" : "saga.hierarchy.repeat-path");
    ASSERT_TRUE(repeat);
    const auto rows = tree->findItems("Door", Qt::MatchExactly | Qt::MatchRecursive);
    ASSERT_EQ(rows.size(), 1);
    tree->setCurrentItem(rows.front());
    auto* scene = workspace.ActiveScene();
    ASSERT_TRUE(scene);
    if (flat)
    {
        ASSERT_TRUE(scene->SetDimension(SagaEditor::SceneDimension::TwoD));
        ASSERT_EQ(scene->Save(), SagaEditor::DocumentSaveStatus::Saved);
    }
    for (const bool commit : {false, true})
    {
        bool opened = false;
        QTimer inspect;
        inspect.setSingleShot(true);
        QObject::connect(&inspect, &QTimer::timeout, hierarchy.Widget(), [&, commit]
        {
            auto* dialog = hierarchy.Widget()->findChild<QDialog*>(scatter ? "SagaScatterDialog" : "SagaPathDialog");
            if (!dialog)
            {
                if (auto* modal = QApplication::activeModalWidget()) modal->close();
                ADD_FAILURE() << "Placement dialog did not open";
                return;
            }
            opened = true;
            if (scatter)
            {
                auto* apply = dialog->findChild<QPushButton*>("SagaScatterApply");
                auto* count = dialog->findChild<QSpinBox*>("SagaScatterCount");
                auto* next = dialog->findChild<QPushButton*>("SagaScatterNext");
                auto* seed = dialog->findChild<QSpinBox*>("SagaScatterSeed");
                if (!apply || !count || !next || !seed)
                {
                    dialog->reject();
                    ADD_FAILURE() << "Missing scatter controls";
                    return;
                }
                if (flat)
                {
                    auto* y = dialog->findChild<QDoubleSpinBox*>("SagaScatterOffsetY");
                    EXPECT_NE(y, nullptr);
                    if (y) y->setValue(15);
                }
                next->click();
                EXPECT_EQ(seed->value(), 43);
                count->setValue(2);
                EXPECT_FALSE(apply->isEnabled());
                EXPECT_FALSE(journal.CanUndo());
                auto* poll = new QTimer(dialog);
                QObject::connect(poll, &QTimer::timeout, dialog,
                    [poll, dialog, apply, commit, scene, &journal, checks = 0]() mutable
                {
                    if (!apply->isEnabled() && ++checks < 200) return;
                    poll->stop();
                    EXPECT_TRUE(apply->isEnabled());
                    EXPECT_EQ(scene->Entities().size(), 2u);
                    EXPECT_FALSE(journal.CanUndo());
                    if (commit && apply->isEnabled()) apply->click();
                    else dialog->reject();
                });
                poll->start(10);
                return;
            }
            auto* spacing = dialog->findChild<QDoubleSpinBox*>("SagaPathSpacing");
            auto* apply = dialog->findChild<QPushButton*>("SagaPathApply");
            if (!spacing || !apply)
            {
                dialog->reject();
                ADD_FAILURE() << "Missing path controls";
                return;
            }
            if (flat)
            {
                auto* z = dialog->findChild<QDoubleSpinBox*>("SagaPathZ");
                EXPECT_TRUE(z && z->isHidden());
            }
            spacing->setValue(100);
            EXPECT_FALSE(apply->isEnabled());
            spacing->setValue(10);
            EXPECT_TRUE(apply->isEnabled());
            EXPECT_EQ(scene->Entities().size(), 2u);
            EXPECT_FALSE(journal.CanUndo());
            if (commit && apply->isEnabled()) apply->click();
            else dialog->reject();
        });
        inspect.start(0);
        repeat->trigger();
        ASSERT_TRUE(opened);
        if (!commit)
        {
            EXPECT_EQ(scene->Entities().size(), 2u);
            EXPECT_FALSE(scene->Snapshot().dirty);
            EXPECT_FALSE(journal.CanUndo());
        }
    }
    ASSERT_EQ(scene->Entities().size(), 5u);
    const auto groupId = scatter ? "door-scatter" : "door-path";
    ASSERT_TRUE(scene->FindEntity(groupId));
    EXPECT_EQ(selection.GetPrimary(), SagaEditor::SceneSelectionId("main", groupId));
    journal.Undo();
    EXPECT_EQ(scene->Entities().size(), 2u);
    EXPECT_FALSE(journal.CanUndo());
    journal.Redo();
    EXPECT_EQ(scene->Entities().size(), 5u);
    hierarchy.OnShutdown();
}

TEST(PathPlacementPanelTests, RepeatAlongPathPreviewsCancelsAndCommitsFromHierarchy)
{
    ExercisePlacementPanel(false);
}

TEST(ScatterPlacementPanelTests, ScatterPreviewsCancelsAndCommitsFromHierarchy)
{
    ExercisePlacementPanel(true);
}

TEST(PathPlacementPanelTests, FlatSceneUsesXYControls)
{
    ExercisePlacementPanel(false, true);
    ExercisePlacementPanel(true, true);
}

TEST(ObjectPaintPanelTests, RelativeWeightsAndCancelThenCommitOnPlane)
{
    PlacementApplication application;
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const auto file = std::filesystem::path(directory.path().toStdString()) / "Paint.sagascene";
    std::ofstream(file) << R"({"schemaVersion":2,"sceneId":"test","dimension":"2D","entities":[
        {"entityId":"a","name":"A","components":[
            {"type":"Transform","position":[0,0,7],"rotation":[0,0,0,1],"scale":[1,1,1]}]},
        {"entityId":"b","name":"B","components":[
            {"type":"Transform","position":[2,0,7],"rotation":[0,0,0,1],"scale":[1,1,1]}]}
    ]})";
    SagaEditor::SceneDocument scene(file);
    ASSERT_TRUE(scene.Load());
    SagaEditor::UndoRedoStack journal;
    SagaEditor::ObjectPaintTool tool;
    QWidget owner;
    QTimer::singleShot(0, &owner, [&]
    {
        auto* dialog = owner.findChild<QDialog*>("SagaObjectBrush");
        if (!dialog)
        {
            if (auto* modal = QApplication::activeModalWidget()) modal->close();
            FAIL() << "Missing brush dialog";
        }
        const auto fields = dialog->findChildren<QSpinBox*>("SagaBrushWeight");
        auto* buttons = dialog->findChild<QDialogButtonBox*>();
        auto* surface = dialog->findChild<QCheckBox*>("SagaBrushSurface");
        auto* samples = dialog->findChild<QSpinBox*>("SagaBrushSamples");
        if (fields.size() != 2 || !buttons || !surface || !samples)
        {
            dialog->reject();
            FAIL() << "Missing palette";
        }
        EXPECT_FALSE(surface->isVisible());
        samples->setValue(1);
        for (auto* field : fields) field->setValue(0);
        auto* start = buttons->button(QDialogButtonBox::Ok);
        EXPECT_FALSE(start->isEnabled());
        fields[1]->setValue(7);
        if (start->isEnabled()) start->click();
        else dialog->reject();
    });
    ASSERT_TRUE(tool.Configure(&owner, scene, {scene.FindEntity("a"), scene.FindEntity("b")}));
    const auto pick = [&](float x, float y) { return tool.OnPlane({{x,y,20}, {0,0,-1}}); };
    ASSERT_TRUE(tool.Begin(scene));
    tool.Move({10, 20}, pick);
    EXPECT_TRUE(tool.Drawing());
    EXPECT_FALSE(tool.Overlay({}, 800, 600, 1).empty());
    tool.CancelStroke();
    EXPECT_FALSE(tool.Drawing());
    EXPECT_FALSE(journal.CanUndo());
    EXPECT_FALSE(scene.Snapshot().dirty);
    ASSERT_TRUE(tool.Begin(scene));
    tool.Move({10, 20}, pick);
    ASSERT_TRUE(tool.Finish(scene, journal));
    ASSERT_TRUE(scene.FindEntity("b-1"));
    EXPECT_EQ(scene.FindEntity("a-1"), nullptr);
    EXPECT_EQ(scene.Entities().size(), 4u);
    const auto place = [&](double x, double y)
    {
        if (!tool.Begin(scene)) { ADD_FAILURE() << "Cannot start a stroke"; return false; }
        tool.Move({x, y}, pick);
        return tool.Finish(scene, journal);
    };
    const auto revision = scene.Snapshot().inMemoryRevision;
    EXPECT_FALSE(place(10, 20));
    EXPECT_FALSE(place(10, 20.75));
    EXPECT_EQ(scene.Snapshot().inMemoryRevision, revision);
    ASSERT_TRUE(place(10, 21)); // The exact spacing boundary is allowed.
    journal.Undo();
    journal.Undo();
    EXPECT_EQ(scene.Entities().size(), 2u);
    EXPECT_FALSE(journal.CanUndo());
    journal.Redo();
    EXPECT_FALSE(place(10, 20));
    journal.Undo();
    EXPECT_TRUE(place(10, 20));

    QTimer::singleShot(0, &owner, [&]
    {
        auto* dialog = owner.findChild<QDialog*>("SagaObjectBrush");
        if (!dialog)
        {
            if (auto* modal = QApplication::activeModalWidget()) modal->close();
            FAIL() << "Missing brush dialog";
        }
        auto* spacing = dialog->findChild<QCheckBox*>("SagaBrushSpaceAcrossStrokes");
        auto* samples = dialog->findChild<QSpinBox*>("SagaBrushSamples");
        if (!spacing || !samples)
        {
            dialog->reject();
            FAIL() << "Missing spacing controls";
        }
        EXPECT_TRUE(spacing->isChecked());
        spacing->setChecked(false);
        samples->setValue(1);
        dialog->accept();
    });
    ASSERT_TRUE(tool.Configure(&owner, scene, {scene.FindEntity("a")}));
    EXPECT_TRUE(place(10, 20));
    EXPECT_TRUE(place(10, 20));
}

TEST(ObjectPaintPanelTests, ViewportDragPreviewsCancelsAndCommitsOnlyOnRelease)
{
    PlacementApplication application;
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const auto root = std::filesystem::path(directory.path().toStdWString());
    std::ofstream(root / "Project.sagaproj") << "{}\n";
    std::ofstream(root / "Scene.sagascene") << R"({"schemaVersion":2,"sceneId":"main","entities":[
        {"entityId":"tree","name":"Tree","components":[
            {"type":"Transform","position":[0,0,0],"rotation":[0,0,0,1],"scale":[1,1,1]}]}
    ]})";
    SagaEditor::EditorDocumentWorkspace workspace(std::make_shared<PathProjectClient>());
    ASSERT_TRUE(workspace.OpenProject(root));
    auto* scene = workspace.ActiveScene();
    ASSERT_TRUE(scene);
    SagaEditor::SelectionManager selection;
    SagaEditor::UndoRedoStack journal;
    QWidget dock;
    SagaEditor::WorldViewportPanel viewport;
    viewport.Widget()->setParent(&dock);
    viewport.SetDocumentWorkspace(&workspace);
    viewport.SetSelectionManager(&selection);
    viewport.SetUndoRedoStack(&journal);
    viewport.OnInit();
    auto* surface = viewport.Widget();
    surface->resize(800, 600);
    const auto id = SagaEditor::SceneSelectionId("main", "tree");
    selection.SetSelection(id);
    const auto key = [&](Qt::Key value)
    {
        QKeyEvent event(QEvent::KeyPress, value, Qt::NoModifier);
        QApplication::sendEvent(surface, &event);
    };
    const auto send = [&](QEvent::Type type, double x)
    {
        const QPointF at(x, 400);
        const auto button = type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton;
        const auto buttons = type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton;
        QMouseEvent event(type, at, surface->mapToGlobal(at), button, buttons, Qt::NoModifier);
        QApplication::sendEvent(surface, &event);
    };
    for (bool cancel : {true, false})
    {
        bool opened = false;
        QTimer inspect;
        inspect.setSingleShot(true);
        QObject::connect(&inspect, &QTimer::timeout, surface, [&]
        {
            auto* dialog = surface->findChild<QDialog*>("SagaObjectBrush");
            if (!dialog)
            {
                if (auto* modal = QApplication::activeModalWidget()) modal->close();
                FAIL() << "No paint settings";
            }
            opened = true;
            dialog->accept();
        });
        inspect.start(0);
        key(Qt::Key_B);
        ASSERT_TRUE(opened);
        send(QEvent::MouseButtonPress, 200);
        send(QEvent::MouseMove, 600);
        EXPECT_EQ(scene->Entities().size(), 1u);
        EXPECT_FALSE(journal.CanUndo());
        if (cancel) key(Qt::Key_Escape);
        send(QEvent::MouseButtonRelease, 600);
        EXPECT_EQ(selection.GetPrimary(), id);
        if (cancel) { EXPECT_FALSE(scene->Snapshot().dirty); }
    }
    const auto count = scene->Entities().size();
    EXPECT_GT(count, 3u);
    key(Qt::Key_Escape);
    journal.Undo();
    EXPECT_EQ(scene->Entities().size(), 1u);
    EXPECT_FALSE(journal.CanUndo());
    journal.Redo();
    EXPECT_EQ(scene->Entities().size(), count);
    viewport.OnShutdown();
}
}
