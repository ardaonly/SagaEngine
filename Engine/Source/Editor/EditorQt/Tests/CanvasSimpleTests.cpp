// SPDX-License-Identifier: MPL-2.0

#include "SagaEditor/Commands/UndoRedoStack.h"
#include "SagaEditor/Panels/KitPanel.h"
#include "SagaEditor/Kit/DrawingAssembly.h"
#include "SagaEditor/SceneEditing/SceneSelectionIdentity.h"
#include "SagaEditor/Selection/SelectionManager.h"
#include "SagaEditor/Workspace/EditorDocumentWorkspace.h"

#include <gtest/gtest.h>

#include <QAbstractButton>
#include <QAction>
#include <QApplication>
#include <QDialog>
#include <QComboBox>
#include <QMessageBox>
#include <QFrame>
#include <QKeySequence>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMouseEvent>
#include <QPushButton>
#include <QShortcut>
#include <QTabBar>
#include <QTemporaryDir>
#include <QTimer>
#include <QToolButton>

#include <array>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <string>

namespace
{
class SimpleDrawingClient final : public SagaEditor::IProjectToolClient
{
public:
    SagaEditor::ProjectToolResult result;
    SagaEditor::ProjectToolResult Validate(const std::filesystem::path&) const override { return result; }
    SagaEditor::ProjectToolResult CreateStarterArena(
        const SagaEditor::ProjectTemplateRequest&) const override { return result; }
};

struct CanvasSimpleTest : testing::Test
{
    QTemporaryDir folder;
    std::filesystem::path root;
    std::shared_ptr<SimpleDrawingClient> client = std::make_shared<SimpleDrawingClient>();
    SagaEditor::EditorDocumentWorkspace workspace{client};
    SagaEditor::SelectionManager selection;
    SagaEditor::UndoRedoStack journal;
    SagaEditor::KitPanel kit;
    QToolButton* draw = nullptr;

    static void SetUpTestSuite()
    {
        if (QCoreApplication::instance()) return;
        qputenv("QT_QPA_PLATFORM", "offscreen");
        static int argc = 1;
        static char name[] = "SagaCanvasSimple";
        static char* argv[] = {name, nullptr};
        static QApplication app(argc, argv);
    }

    void SetUp() override
    {
        ASSERT_TRUE(folder.isValid());
        root = std::filesystem::path(folder.path().toStdWString());
        std::ofstream(root / "Project.sagaproj") << "{}\n";
        std::ofstream(root / "Scene.sagascene") << R"({"schemaVersion":1,"sceneId":"main","entities":[
            {"entityId":"root","name":"Root","components":[
                {"type":"Transform","position":[0,0,0],"rotation":[0,0,0,1],"scale":[1,1,1]}]}]})";
        std::ofstream(root / "Other.sagascene") << R"({"schemaVersion":1,"sceneId":"other","entities":[]})";
        auto& project = client->result.project;
        client->result.passed = true;
        project.projectId = "f2ea2b57-ed20-4daa-87ee-acaf79681b5b";
        project.displayName = "Canvas";
        project.projectRoot = root;
        project.manifestPath = root / "Project.sagaproj";
        project.sources = {{"scene", "main", "scene", "Scene.sagascene", root / "Scene.sagascene"},
                           {"scene", "other", "scene", "Other.sagascene", root / "Other.sagascene"}};
        ASSERT_TRUE(workspace.OpenProject(root));
        ASSERT_TRUE(workspace.SetActiveScene("main"));
        ASSERT_TRUE(workspace.ActiveScene());
        kit.SetDocumentWorkspace(&workspace);
        kit.SetBackpackFolder(root / "Kit");
        kit.SetToolboxFolder(root / "Toolbox");
        kit.SetSelectionManager(&selection);
        kit.SetUndoRedoStack(&journal);
        kit.SetViewCentre([] { return std::array<float, 3>{4, 2, 0}; });
        kit.OnInit();
        draw = kit.Widget()->findChild<QToolButton*>("SagaKitNewDrawing");
        ASSERT_TRUE(draw && draw->isEnabled());
    }

    void TearDown() override { kit.OnShutdown(); }

    // Keep the nested event loop bounded even when an assertion inside the dialog fails.
    void InCanvas(const std::function<void(QDialog*)>& act, const std::function<void()>& open = {})
    {
        bool visited = false;
        QTimer poll;
        QObject::connect(&poll, &QTimer::timeout, [&]
        {
            auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            if (!dialog || !dialog->isVisible()) return;
            poll.stop();
            visited = true;
            EXPECT_EQ(dialog->objectName(), QStringLiteral("SagaDrawingDialog"));
            act(dialog);
            if (dialog->isVisible())
            {
                dialog->done(QDialog::Rejected);
                ADD_FAILURE() << "Canvas did not finish";
            }
        });
        poll.start(1);
        if (open) open();
        else draw->click();
        EXPECT_TRUE(visited);
    }

    static void Stamp(QDialog* dialog)
    {
        auto* paper = dialog->findChild<QWidget*>("PaintPaper");
        auto* circle = dialog->findChild<QAbstractButton*>("PaintCircle");
        ASSERT_TRUE(paper && circle);
        circle->click();
        const QPointF at = QRectF(paper->rect()).center();
        QMouseEvent press(QEvent::MouseButtonPress, at, paper->mapToGlobal(at),
                          Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        QMouseEvent release(QEvent::MouseButtonRelease, at, paper->mapToGlobal(at),
                            Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(paper, &press);
        QApplication::sendEvent(paper, &release);
    }
};

TEST_F(CanvasSimpleTest, PaintAndBuildShareOneWindowWithSeparateHistories)
{
    InCanvas([](QDialog* dialog)
    {
        auto* two = dialog->findChild<QPushButton*>("Canvas2D");
        auto* three = dialog->findChild<QPushButton*>("Canvas3D");
        auto* paper = dialog->findChild<QWidget*>("PaintPaper");
        auto* view = dialog->findChild<QWidget*>("AssemblyPreview");
        auto* cube = dialog->findChild<QToolButton*>("CanvasCube");
        auto* parts = dialog->findChild<QListWidget*>("AssemblyParts");
        auto* undo = dialog->findChild<QPushButton*>("DrawingUndo");
        auto* undo3D = dialog->findChild<QPushButton*>("AssemblyUndo");
        auto* save = dialog->findChild<QPushButton*>("DrawingSave");
        ASSERT_TRUE(two && three && paper && view && cube && parts && undo && undo3D && save);
        EXPECT_TRUE(dialog->windowTitle().endsWith("Saga Canvas"));
        EXPECT_TRUE(two->isChecked() && paper->isVisible() && !view->isVisible());
        ASSERT_NO_FATAL_FAILURE(Stamp(dialog));
        EXPECT_TRUE(undo->isEnabled());
        three->click();
        EXPECT_EQ(QApplication::activeModalWidget(), dialog);
        EXPECT_TRUE(three->isChecked() && !paper->isVisible() && view->isVisible());
        EXPECT_FALSE(undo3D->isEnabled());
        cube->click();
        cube->click();
        ASSERT_EQ(parts->count(), 2);
        undo3D->click();
        EXPECT_EQ(parts->count(), 1);
        two->click();
        EXPECT_TRUE(paper->isVisible() && save->isEnabled());
        QTimer::singleShot(0, []
        {
            auto* question = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
            ASSERT_TRUE(question);
            question->reject();
        });
        save->click();
        EXPECT_TRUE(dialog->isVisible());
        undo->click();
        EXPECT_FALSE(save->isEnabled());
        three->click();
        EXPECT_EQ(parts->count(), 1);
        undo3D->click();
        EXPECT_EQ(parts->count(), 0);
        dialog->reject();
    });
    EXPECT_FALSE(workspace.OpenDrawing("drawing.drawing"));
    EXPECT_FALSE(workspace.OpenDrawing("drawing.box"));
    EXPECT_FALSE(journal.CanUndo());
}

TEST_F(CanvasSimpleTest, SaveToKitResumesAnUnfinishedPaintingWithoutDiscardingEitherDraft)
{
    InCanvas([](QDialog* dialog)
    {
        ASSERT_NO_FATAL_FAILURE(Stamp(dialog));
        auto* build = dialog->findChild<QPushButton*>("Canvas3D");
        auto* cube = dialog->findChild<QToolButton*>("CanvasCube");
        auto* store = dialog->findChild<QPushButton*>("AssemblyKeep");
        auto* save = dialog->findChild<QPushButton*>("DrawingSaveOnly");
        ASSERT_TRUE(build && cube && store && save);
        build->click();
        cube->click();
        store->click();
        ASSERT_TRUE(dialog->isVisible() && save->isVisible() && save->isEnabled());
        save->click();
    });
    EXPECT_EQ(SagaEditor::LoadBackpack(root / "Kit").size(), 1u);
    EXPECT_TRUE(workspace.OpenDrawing("drawing.drawing"));
    EXPECT_FALSE(journal.CanUndo());
}

TEST_F(CanvasSimpleTest, AFirstCubeNeedsNoExistingModelAndPlacementIsUndoable)
{
    using namespace SagaEditor;
    auto* scene = workspace.ActiveScene();
    ASSERT_EQ(scene->Dimension(), SceneDimension::ThreeD);
    const auto count = scene->Entities().size();
    auto* build = kit.Widget()->findChild<QAction*>("SagaKitBuild3D");
    ASSERT_TRUE(build);
    InCanvas([](QDialog* dialog)
    {
        auto* cube = dialog->findChild<QToolButton*>("CanvasCube");
        auto* save = dialog->findChild<QPushButton*>("AssemblySave");
        auto* camera = dialog->findChild<QComboBox*>("CanvasView");
        ASSERT_TRUE(cube && save && camera);
        EXPECT_TRUE(cube->isVisible() && !save->isEnabled());
        EXPECT_EQ(camera->count(), 7);
        cube->click();
        ASSERT_TRUE(save->isEnabled());
        EXPECT_EQ(save->text(), QStringLiteral("Add to scene"));
        save->click();
    }, [build] { build->trigger(); });
    ASSERT_EQ(scene->Entities().size(), count + 2);
    const auto source = workspace.OpenDrawing("drawing.box");
    ASSERT_TRUE(source);
    EXPECT_NE(source->source.find("quadMesh"), std::string::npos);
    EXPECT_TRUE(journal.CanUndo());
    journal.Undo();
    EXPECT_EQ(scene->Entities().size(), count);
    EXPECT_TRUE(workspace.OpenDrawing("drawing.box"));
    journal.Redo();
    EXPECT_EQ(scene->Entities().size(), count + 2);
}

TEST_F(CanvasSimpleTest, BuildingInA2DProjectKeepsOnlyUsedSourcesAndNeverPlacesIntoTheScene)
{
    using namespace SagaEditor;
    auto* scene = workspace.ActiveScene();
    ASSERT_TRUE(scene->SetDimension(SceneDimension::TwoD));
    const auto count = scene->Entities().size();
    InCanvas([](QDialog* dialog)
    {
        auto* three = dialog->findChild<QPushButton*>("Canvas3D");
        auto* cube = dialog->findChild<QToolButton*>("CanvasCube");
        auto* red = dialog->findChild<QToolButton*>("CubeColoree4b64");
        auto* save = dialog->findChild<QPushButton*>("AssemblySave");
        ASSERT_TRUE(three && cube && red && save);
        three->click();
        cube->click();
        red->click();
        cube->click();
        EXPECT_EQ(save->text(), QStringLiteral("Save to My Kit"));
        save->click();
    });
    ASSERT_EQ(scene->Entities().size(), count);
    EXPECT_FALSE(journal.CanUndo());
    const auto saved = LoadBackpack(root / "Kit");
    ASSERT_EQ(saved.size(), 1u);
    ASSERT_EQ(saved.front().objects.size(), 3u);
    ASSERT_EQ(saved.front().models.size(), 1u);
    EXPECT_EQ(saved.front().models.front().id, "drawing.box-2");
    EXPECT_TRUE(CanCopyKitCanvas(saved.front()));
    EXPECT_FALSE(workspace.OpenDrawing("drawing.box-2"));
}

TEST_F(CanvasSimpleTest, DrawFromMyKitKeepsTheSearchAndPlacesOneUndoableDrawingIn2D)
{
    using namespace SagaEditor;
    auto* scene = workspace.ActiveScene();
    ASSERT_TRUE(scene->SetDimension(SceneDimension::TwoD));
    auto* tabs = kit.Widget()->findChild<QTabBar*>("SagaKitSections");
    auto* search = kit.Widget()->findChild<QLineEdit*>("SagaKitSearch");
    ASSERT_TRUE(tabs && search && draw->menu());
    EXPECT_FALSE(kit.Widget()->findChild<QToolButton*>("SagaKitNewModel"));
    EXPECT_FALSE(kit.Widget()->findChild<QMenu*>("SagaKitSolidShapes"));
    EXPECT_TRUE(draw->menu()->actions().contains(kit.Widget()->findChild<QAction*>("SagaKitBuild3D")));
    for (int i = 0; i < tabs->count(); ++i)
    {
        tabs->setCurrentIndex(i);
        EXPECT_FALSE(draw->isHidden());
    }
    for (int i = 0; i < tabs->count(); ++i)
        if (tabs->tabText(i) == QStringLiteral("My Kit")) tabs->setCurrentIndex(i);
    ASSERT_EQ(tabs->tabText(tabs->currentIndex()), QStringLiteral("My Kit"));
    EXPECT_EQ(draw->text(), QStringLiteral("Canvas"));
    EXPECT_NE(draw->toolButtonStyle(), Qt::ToolButtonIconOnly);
    search->setText(QStringLiteral("star"));
    const auto count = scene->Entities().size();
    InCanvas([](QDialog* dialog)
    {
        auto* add = dialog->findChild<QPushButton*>("DrawingSave");
        auto* save = dialog->findChild<QPushButton*>("DrawingSaveOnly");
        auto* brush = dialog->findChild<QAbstractButton*>("PaintBrush");
        ASSERT_TRUE(add && save && brush && brush->isChecked());
        EXPECT_EQ(add->text(), QStringLiteral("Add to scene"));
        EXPECT_FALSE(add->isEnabled());
        EXPECT_FALSE(save->isEnabled());
        ASSERT_NO_FATAL_FAILURE(Stamp(dialog));
        ASSERT_TRUE(add->isEnabled() && save->isEnabled());
        add->click();
    });
    EXPECT_EQ(tabs->tabText(tabs->currentIndex()), QStringLiteral("My Kit"));
    EXPECT_EQ(search->text(), QStringLiteral("star"));
    ASSERT_TRUE(workspace.OpenDrawing("drawing.drawing"));
    ASSERT_EQ(scene->Entities().size(), count + 1);
    const auto& placed = scene->Entities().back();
    ASSERT_TRUE(placed.transform);
    EXPECT_EQ(placed.transform->position[0], 4);
    EXPECT_EQ(placed.transform->position[1], 2);
    EXPECT_EQ(selection.GetPrimary(), SceneSelectionId(scene->SceneId(), placed.entityId));
    journal.Undo();
    EXPECT_EQ(scene->Entities().size(), count);
    EXPECT_TRUE(workspace.OpenDrawing("drawing.drawing"));
    journal.Redo();
    EXPECT_EQ(scene->Entities().size(), count + 1);
}

TEST_F(CanvasSimpleTest, SaveOnlyAndEditingAnExistingDrawingDoNotCreateSceneObjects)
{
    const auto count = workspace.ActiveScene()->Entities().size();
    InCanvas([](QDialog* dialog)
    {
        ASSERT_NO_FATAL_FAILURE(Stamp(dialog));
        auto* only = dialog->findChild<QPushButton*>("DrawingSaveOnly");
        ASSERT_TRUE(only && only->isEnabled());
        only->click();
    });
    ASSERT_TRUE(workspace.OpenDrawing("drawing.drawing"));
    auto* cards = kit.Widget()->findChild<QListWidget*>("SagaKitCards");
    ASSERT_TRUE(cards && cards->currentItem());
    EXPECT_EQ(cards->currentItem()->data(Qt::UserRole + 1).toString(), QStringLiteral("model/drawing.drawing"));
    InCanvas([](QDialog* dialog)
    {
        EXPECT_FALSE(dialog->findChild<QPushButton*>("DrawingSaveOnly"));
        EXPECT_TRUE(dialog->findChild<QPushButton*>("Canvas3D"));
        auto* save = dialog->findChild<QPushButton*>("DrawingSave");
        ASSERT_TRUE(save);
        EXPECT_EQ(save->text(), QStringLiteral("Save drawing"));
        ASSERT_NO_FATAL_FAILURE(Stamp(dialog));
        save->click();
    }, [cards] { Q_EMIT cards->itemActivated(cards->currentItem()); });
    EXPECT_EQ(workspace.ActiveScene()->Entities().size(), count);
    EXPECT_FALSE(journal.CanUndo());
}

TEST_F(CanvasSimpleTest, SaveShortcutStaysSourceOnlyAndNameCollisionCanBeRetried)
{
    const auto count = workspace.ActiveScene()->Entities().size();
    InCanvas([](QDialog* dialog)
    {
        ASSERT_NO_FATAL_FAILURE(Stamp(dialog));
        for (auto* key : dialog->findChildren<QShortcut*>())
            if (key->key() == QKeySequence(QKeySequence::Save))
            {
                EXPECT_TRUE(QMetaObject::invokeMethod(key, "activated", Qt::DirectConnection));
                return;
            }
        FAIL() << "Expected a Save shortcut";
    });
    const auto first = workspace.OpenDrawing("drawing.drawing");
    ASSERT_TRUE(first);
    EXPECT_EQ(workspace.ActiveScene()->Entities().size(), count);
    InCanvas([&](QDialog* dialog)
    {
        auto* name = dialog->findChild<QLineEdit*>("DrawingName");
        auto* add = dialog->findChild<QPushButton*>("DrawingSave");
        ASSERT_TRUE(name && add);
        EXPECT_TRUE(name->text().isEmpty());
        EXPECT_TRUE(name->toolTip().contains(QStringLiteral("drawing-2")));
        ASSERT_NO_FATAL_FAILURE(Stamp(dialog));
        name->setText(QStringLiteral("bad/name"));
        EXPECT_FALSE(add->isEnabled());
        name->clear();
        EXPECT_TRUE(add->isEnabled());
        name->setText(QStringLiteral("drawing"));
        add->click();
        ASSERT_TRUE(dialog->isVisible());
        EXPECT_EQ(workspace.ActiveScene()->Entities().size(), count);
        EXPECT_FALSE(journal.CanUndo());
        name->setText(QStringLiteral("moon"));
        add->click();
    });
    const auto unchanged = workspace.OpenDrawing("drawing.drawing");
    ASSERT_TRUE(unchanged);
    EXPECT_EQ(unchanged->source, first->source);
    EXPECT_TRUE(workspace.OpenDrawing("drawing.moon"));
    EXPECT_EQ(workspace.ActiveScene()->Entities().size(), count + 1);
}

TEST_F(CanvasSimpleTest, LosingTheSceneHistoryWhileSavingKeepsOnlyTheSource)
{
    const auto count = workspace.ActiveScene()->Entities().size();
    const auto subscription = workspace.SubscribeChanges([this] { kit.SetUndoRedoStack(nullptr); });
    InCanvas([](QDialog* dialog)
    {
        ASSERT_NO_FATAL_FAILURE(Stamp(dialog));
        auto* add = dialog->findChild<QPushButton*>("DrawingSave");
        ASSERT_TRUE(add);
        add->click();
    });
    workspace.UnsubscribeChanges(subscription);
    EXPECT_TRUE(workspace.OpenDrawing("drawing.drawing"));
    EXPECT_EQ(workspace.ActiveScene()->Entities().size(), count);
    EXPECT_FALSE(journal.CanUndo());
    auto* notice = kit.Widget()->findChild<QLabel*>("SagaKitNotice");
    ASSERT_TRUE(notice);
    EXPECT_TRUE(notice->text().contains(QStringLiteral("nothing was added")));
    InCanvas([](QDialog* dialog)
    {
        EXPECT_FALSE(dialog->findChild<QPushButton*>("DrawingSaveOnly"));
        auto* save = dialog->findChild<QPushButton*>("DrawingSave");
        ASSERT_TRUE(save);
        EXPECT_EQ(save->text(), QStringLiteral("Save drawing"));
        dialog->reject();
    });
    EXPECT_FALSE(workspace.OpenDrawing("drawing.drawing-2"));
}

TEST_F(CanvasSimpleTest, SceneChangeDuringRegistrationNeverPlacesIntoTheOtherScene)
{
    auto* original = workspace.ActiveScene();
    const auto count = original->Entities().size();
    const auto subscription = workspace.SubscribeChanges([this, original]
    {
        if (workspace.ActiveScene() == original && workspace.OpenDrawing("drawing.drawing"))
            EXPECT_TRUE(workspace.SetActiveScene("other"));
    });
    InCanvas([](QDialog* dialog)
    {
        ASSERT_NO_FATAL_FAILURE(Stamp(dialog));
        auto* add = dialog->findChild<QPushButton*>("DrawingSave");
        ASSERT_TRUE(add);
        add->click();
    });
    workspace.UnsubscribeChanges(subscription);
    EXPECT_TRUE(workspace.OpenDrawing("drawing.drawing"));
    ASSERT_NE(workspace.ActiveScene(), original);
    EXPECT_TRUE(workspace.ActiveScene()->Entities().empty());
    EXPECT_EQ(original->Entities().size(), count);
    EXPECT_FALSE(journal.CanUndo());
}

TEST_F(CanvasSimpleTest, QuickInsertOffersDrawWithoutReplacingOrdinarySuggestions)
{
    QWidget host;
    host.show();
    kit.OpenQuickInsert(&host);
    QFrame* popup = nullptr;
    for (auto* top : QApplication::topLevelWidgets())
        if (top->objectName() == QStringLiteral("SagaKitQuickInsert") && top->isVisible())
            popup = qobject_cast<QFrame*>(top);
    ASSERT_TRUE(popup);
    auto* box = popup->findChild<QLineEdit*>("SagaKitQuickInsertSearch");
    auto* results = popup->findChild<QListWidget*>("SagaKitQuickInsertResults");
    ASSERT_TRUE(box && results);
    const auto isDraw = [results]
    {
        return results->currentItem() &&
               results->currentItem()->data(Qt::UserRole + 1).toString() == QStringLiteral("command/draw");
    };
    EXPECT_FALSE(isDraw());
    box->setText(QStringLiteral("canvas"));
    ASSERT_TRUE(isDraw());
    EXPECT_EQ(results->currentItem()->text(), QStringLiteral("Saga Canvas"));
    box->setText(QStringLiteral("paint"));
    EXPECT_TRUE(isDraw());
    box->setText(QStringLiteral("locked door"));
    EXPECT_FALSE(isDraw());
    box->setText(QStringLiteral(" Draw "));
    ASSERT_TRUE(isDraw());
    const auto count = workspace.ActiveScene()->Entities().size();
    InCanvas([](QDialog* dialog)
    {
        auto* add = dialog->findChild<QPushButton*>("DrawingSave");
        ASSERT_TRUE(add);
        EXPECT_EQ(add->text(), QStringLiteral("Add to scene"));
        dialog->reject();
    }, [box]
    {
        Q_EMIT box->returnPressed();
        // The editor opens on the next turn, after the popup closes.
        QApplication::processEvents();
    });
    EXPECT_FALSE(workspace.OpenDrawing("drawing.drawing"));
    EXPECT_EQ(workspace.ActiveScene()->Entities().size(), count);
    EXPECT_FALSE(journal.CanUndo());
}
} // namespace
