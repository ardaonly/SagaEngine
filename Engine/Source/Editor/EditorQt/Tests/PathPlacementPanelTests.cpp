// SPDX-License-Identifier: MPL-2.0
#include "SagaEditor/Commands/UndoRedoStack.h"
#include "SagaEditor/Panels/HierarchyPanel.h"
#include "SagaEditor/SceneEditing/SceneSelectionIdentity.h"
#include "SagaEditor/Selection/SelectionManager.h"
#include "SagaEditor/Workspace/EditorDocumentWorkspace.h"

#include <QAction>
#include <QApplication>
#include <QDialog>
#include <QDoubleSpinBox>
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

void ExercisePlacementPanel(bool scatter)
{
    if (!QApplication::instance())
    {
        qputenv("QT_QPA_PLATFORM", "offscreen");
        static int argc = 1;
        static char name[] = "SagaPathPlacementTests";
        static char* argv[] = {name, nullptr};
        static QApplication application(argc, argv);
    }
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
    SagaEditor::HierarchyPanel hierarchy;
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
}
