// SPDX-License-Identifier: MPL-2.0

#include "SagaEditor/Commands/UndoRedoStack.h"
#include "SagaEditor/Panels/KitPanel.h"
#include "SagaEditor/Panels/WorldViewportPanel.h"
#include "SagaEditor/SceneEditing/SceneSelectionIdentity.h"
#include "SagaEditor/Selection/SelectionManager.h"
#include "SagaEditor/Workspace/EditorDocumentWorkspace.h"
#include "ModelArchiveFixtures.h"

#include <gtest/gtest.h>

#include <QApplication>
#include <QDialogButtonBox>
#include <QDragEnterEvent>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QEventLoop>
#include <QFile>
#include <QFileDialog>
#include <QFutureWatcher>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QMimeData>
#include <QPushButton>
#include <QTabBar>
#include <QTemporaryDir>
#include <QTimer>
#include <QToolButton>
#include <QUrl>
#include <QWidget>

#include <cmath>
#include <filesystem>
#include <fstream>
#include <memory>

namespace
{
namespace fs = std::filesystem;

class DropProject final : public SagaEditor::IProjectToolClient
{
public:
    SagaEditor::ProjectToolResult Validate(const fs::path& manifest) const override
    {
        const auto root = manifest.parent_path();
        SagaEditor::ProjectToolResult result;
        result.passed = true;
        result.project.projectId = "89dd62cb-40d0-44d3-958c-802dbd756035";
        result.project.displayName = "Drop";
        result.project.projectRoot = root;
        result.project.manifestPath = manifest;
        result.project.sources = {{"scene", "main", "scene", "Main.sagascene", root / "Main.sagascene"}};
        return result;
    }
    SagaEditor::ProjectToolResult CreateStarterArena(
        const SagaEditor::ProjectTemplateRequest&) const override { return {}; }
};

class GlbDropTests : public testing::Test
{
protected:
    static void SetUpTestSuite()
    {
        if (!QCoreApplication::instance())
        {
            qputenv("QT_QPA_PLATFORM", "offscreen");
            static int argc = 1;
            static char name[] = "GlbDropTests";
            static char* argv[] = {name, nullptr};
            static QApplication app(argc, argv);
        }
    }

    QTemporaryDir folder;
    fs::path root;
    SagaEditor::EditorDocumentWorkspace workspace{std::make_shared<DropProject>()};
    SagaEditor::SelectionManager selection;
    SagaEditor::UndoRedoStack journal;
    int refreshed = 0;
    QWidget dock;
    SagaEditor::WorldViewportPanel viewport;
    QWidget* surface = nullptr;
    QMimeData data;

    void SetUp() override
    {
        ASSERT_TRUE(folder.isValid());
        root = fs::path(folder.path().toStdU16String());
        std::ofstream(root / "Drop.sagaproj") << "{}";
        std::ofstream(root / "Main.sagascene") << R"({"schemaVersion":1,"sceneId":"main","entities":[]})";
        ASSERT_TRUE(workspace.OpenProject(root));
        surface = viewport.Widget();
        surface->setParent(&dock);
        surface->resize(800, 600);
        viewport.SetDocumentWorkspace(&workspace);
        viewport.SetSelectionManager(&selection);
        viewport.SetUndoRedoStack(&journal);
        viewport.SetCommandRunner([&](const auto& id)
        {
            if (id == "saga.command.package.refresh") ++refreshed;
        });
        viewport.OnInit();
    }

    void TearDown() override { viewport.OnShutdown(); }

    void WriteArchive(const QString& path, const QByteArray& bytes)
    {
        QFile file(path);
        ASSERT_TRUE(file.open(QIODevice::WriteOnly));
        ASSERT_EQ(file.write(bytes), bytes.size());
        data.setUrls({QUrl::fromLocalFile(path)});
    }

    bool drop()
    {
        const QPoint ground(520, 470);
        QDragEnterEvent enter(ground, Qt::CopyAction | Qt::MoveAction, &data, Qt::LeftButton, Qt::ShiftModifier);
        QApplication::sendEvent(surface, &enter);
        if (!enter.isAccepted() || enter.dropAction() != Qt::CopyAction) return false;
        QDragMoveEvent move(ground, Qt::CopyAction, &data, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(surface, &move);
        if (!move.isAccepted()) return false;
        QDropEvent event(ground, Qt::CopyAction | Qt::MoveAction, &data, Qt::LeftButton, Qt::ShiftModifier);
        QApplication::sendEvent(surface, &event);
        return event.isAccepted() && event.dropAction() == Qt::CopyAction;
    }

    bool wait()
    {
        auto* job = surface->findChild<QFutureWatcherBase*>("SagaModelImport");
        if (!job) return false;
        QEventLoop loop;
        QObject::connect(job, &QFutureWatcherBase::finished, &loop, &QEventLoop::quit);
        QTimer::singleShot(10000, &loop, [&] { loop.exit(1); });
        const auto completed = loop.exec() == 0;
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        return completed;
    }
};

TEST_F(GlbDropTests, LocalFilesCopyToThePointerAndReuseTheirSource)
{
    auto* scene = workspace.ActiveScene();
    ASSERT_NE(scene, nullptr);
    const auto before = scene->Entities().size();
    const auto sources = workspace.Project()->sources.size();
    const auto file = root / u8"Mavi İşaret.GLB";
    fs::copy_file(fs::path(SAGA_SOURCE_ROOT) / "Engine/Content/Editor/SagaAssets/Saga/Models/mix.medal.glb", file);
    const auto url = QUrl::fromLocalFile(QString::fromStdU16String(file.u16string()));
    data.setUrls({url});

    ASSERT_TRUE(drop());
    ASSERT_TRUE(wait());
    ASSERT_EQ(scene->Entities().size(), before + 1);
    const auto& first = scene->Entities().back();
    const auto firstId = first.entityId;
    EXPECT_EQ(selection.GetPrimary(), SagaEditor::SceneSelectionId(scene->SceneId(), firstId));
    EXPECT_EQ(first.name, "Mavi İşaret");
    ASSERT_TRUE(first.transform);
    EXPECT_NEAR(first.transform->position[1], 0, 1e-4);
    EXPECT_GT(std::abs(first.transform->position[0]), 0.1);
    ASSERT_EQ(workspace.Project()->sources.size(), sources + 1);
    ASSERT_TRUE(fs::is_regular_file(file));
    EXPECT_EQ(refreshed, 1);
    journal.Undo();
    EXPECT_EQ(scene->Entities().size(), before);
    journal.Redo();
    EXPECT_TRUE(scene->FindEntity(firstId));

    ASSERT_TRUE(drop());
    ASSERT_TRUE(wait());
    EXPECT_EQ(scene->Entities().size(), before + 2);
    EXPECT_EQ(workspace.Project()->sources.size(), sources + 1);
    EXPECT_EQ(refreshed, 2);

    // Do not publish to a scene which changed while the worker was reading.
    fs::copy_file(fs::path(SAGA_SOURCE_ROOT) / "Engine/Content/Editor/SagaAssets/Saga/Models/mix.gift.glb",
                  file, fs::copy_options::overwrite_existing);
    ASSERT_TRUE(drop());
    ASSERT_TRUE(scene->SetDimension(SagaEditor::SceneDimension::TwoD));
    ASSERT_TRUE(wait());
    EXPECT_FALSE(drop());
    EXPECT_EQ(scene->Entities().size(), before + 2);
    EXPECT_EQ(workspace.Project()->sources.size(), sources + 1);
    EXPECT_EQ(refreshed, 2);
    ASSERT_TRUE(scene->SetDimension(SagaEditor::SceneDimension::ThreeD));

    std::ofstream(file, std::ios::binary) << "broken";
    ASSERT_TRUE(drop());
    ASSERT_TRUE(wait());
    EXPECT_EQ(scene->Entities().size(), before + 2);
    EXPECT_EQ(workspace.Project()->sources.size(), sources + 1);
    EXPECT_EQ(refreshed, 2);
    data.setUrls({url, url});
    EXPECT_FALSE(drop());
    data.setUrls({QUrl(QStringLiteral("https://example.invalid/model.glb"))});
    EXPECT_FALSE(drop());
    data.setUrls({QUrl::fromLocalFile(QStringLiteral("/tmp/another.fbx"))});
    EXPECT_FALSE(drop());

    const auto obj = root / "Roof.OBJ";
    std::ofstream(obj) << "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n";
    const auto path = QString::fromStdU16String(obj.u16string());
    data.setUrls({QUrl::fromLocalFile(path)});
    ASSERT_TRUE(drop());
    ASSERT_TRUE(wait());
    ASSERT_EQ(scene->Entities().size(), before + 3);
    EXPECT_EQ(scene->Entities().back().name, "Roof");
    EXPECT_EQ(workspace.Project()->sources.size(), sources + 2);

    auto* frame = viewport.DockWidget();
    frame->setParent(&dock);
    surface->resize(800, 600);
    auto* importButton = frame->findChild<QToolButton*>("SagaSceneImportModel");
    ASSERT_NE(importButton, nullptr);
    ASSERT_TRUE(importButton->isEnabled());
    importButton->click();
    auto* dialog = surface->findChild<QFileDialog*>("SagaModelFileDialog");
    ASSERT_NE(dialog, nullptr);
    dialog->selectFile(path);
    static_cast<QDialog*>(dialog)->accept();
    EXPECT_FALSE(importButton->isEnabled());
    ASSERT_TRUE(wait());
    EXPECT_TRUE(importButton->isEnabled());
    ASSERT_EQ(scene->Entities().size(), before + 4);
    EXPECT_EQ(workspace.Project()->sources.size(), sources + 2);
    EXPECT_EQ(refreshed, 4);
    EXPECT_TRUE(fs::is_regular_file(obj));

    // Project cards refer to the converted model, even after the original moves.
    ASSERT_TRUE(fs::remove(obj));
    SagaEditor::KitPanel kit;
    kit.Widget()->setParent(&dock);
    kit.SetBackpackFolder(root / "Backpack");
    kit.SetDocumentWorkspace(&workspace);
    kit.SetUndoRedoStack(&journal);
    kit.SetSelectionManager(&selection);
    kit.OnInit();
    auto* sections = kit.Widget()->findChild<QTabBar*>("SagaKitSections");
    auto* search = kit.Widget()->findChild<QLineEdit*>("SagaKitSearch");
    auto* cards = kit.Widget()->findChild<QListWidget*>("SagaKitCards");
    ASSERT_TRUE(sections && search && cards);
    sections->setCurrentIndex(3);
    search->setText(QStringLiteral("roof"));
    const auto matches = cards->findItems(QStringLiteral("Roof"), Qt::MatchExactly);
    ASSERT_EQ(matches.size(), 1);
    Q_EMIT cards->itemActivated(matches.front());
    ASSERT_EQ(scene->Entities().size(), before + 5);
    EXPECT_EQ(workspace.Project()->sources.size(), sources + 2);
    EXPECT_EQ(selection.GetPrimary(), SagaEditor::SceneSelectionId(scene->SceneId(), scene->Entities().back().entityId));
    journal.Undo();
    EXPECT_EQ(scene->Entities().size(), before + 4);
    kit.OnShutdown();
    ASSERT_TRUE(scene->SetDimension(SagaEditor::SceneDimension::TwoD));
    EXPECT_TRUE(importButton->isHidden());
}

TEST_F(GlbDropTests, DroppingAnArchivePlacesOnlyTheChosenModelAtThePointer)
{
    const auto path = folder.filePath("Ships.ZIP");
    WriteArchive(path, SagaEditor::TestArchives::TwoBoats());
    auto* scene = workspace.ActiveScene();
    ASSERT_NE(scene, nullptr);
    const auto sources = workspace.Project()->sources.size();
    auto* frame = viewport.DockWidget();
    frame->setParent(&dock);
    surface->resize(800, 600);
    auto* importButton = frame->findChild<QToolButton*>("SagaSceneImportModel");
    ASSERT_NE(importButton, nullptr);
    ASSERT_TRUE(drop());
    ASSERT_TRUE(wait());
    EXPECT_FALSE(importButton->isEnabled());
    auto* picker = surface->findChild<QDialog*>("SagaArchivePicker");
    ASSERT_NE(picker, nullptr);
    picker->reject();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    EXPECT_TRUE(importButton->isEnabled());
    EXPECT_TRUE(scene->Entities().empty());
    EXPECT_EQ(workspace.Project()->sources.size(), sources);
    EXPECT_EQ(refreshed, 0);

    ASSERT_TRUE(drop());
    ASSERT_TRUE(wait());
    picker = surface->findChild<QDialog*>("SagaArchivePicker");
    ASSERT_NE(picker, nullptr);
    auto* search = picker->findChild<QLineEdit*>("SagaArchiveSearch");
    auto* list = picker->findChild<QListWidget*>("SagaArchiveModels");
    auto* buttons = picker->findChild<QDialogButtonBox*>();
    ASSERT_TRUE(search && list && buttons);
    ASSERT_EQ(list->count(), 2);
    EXPECT_EQ(list->item(0)->text(), "A/Boat.obj");
    EXPECT_EQ(list->item(1)->text(), "B/Boat.OBJ");
    search->setText("missing");
    EXPECT_FALSE(buttons->button(QDialogButtonBox::Ok)->isEnabled());
    search->setText("b/");
    EXPECT_EQ(list->currentRow(), 1);
    EXPECT_TRUE(list->item(0)->isHidden());
    ASSERT_TRUE(QFile::remove(path)); // The selection must refer to the bytes we showed.
    buttons->button(QDialogButtonBox::Ok)->click();
    ASSERT_TRUE(wait());
    ASSERT_EQ(scene->Entities().size(), 1u);
    const auto& boat = scene->Entities().front();
    EXPECT_EQ(boat.name, "Boat");
    ASSERT_TRUE(boat.transform);
    EXPECT_GT(std::abs(boat.transform->position[0]), 0.1);
    EXPECT_EQ(selection.GetPrimary(), SagaEditor::SceneSelectionId(scene->SceneId(), boat.entityId));
    EXPECT_EQ(workspace.Project()->sources.size(), sources + 1);
    // The same leaf name must not select the first triangle in the ZIP.
    EXPECT_TRUE(workspace.HasImportedModel("obj.d97680d421281586b190b4a172306c03"));
    EXPECT_FALSE(workspace.HasImportedModel("obj.697b00ab13410c52a542d2e9c63711fc"));
    EXPECT_EQ(refreshed, 1);
    EXPECT_FALSE(fs::exists(root / "Readme.txt"));
    EXPECT_FALSE(fs::exists(root / "A"));
    EXPECT_FALSE(fs::exists(root / "B"));
    journal.Undo();
    EXPECT_TRUE(scene->Entities().empty());
    journal.Redo();
    EXPECT_EQ(scene->Entities().size(), 1u);
}

TEST_F(GlbDropTests, ChangingTheSceneWhileChoosingAModelCancelsTheImport)
{
    WriteArchive(folder.filePath("Ships.zip"), SagaEditor::TestArchives::TwoBoats());
    const auto sources = workspace.Project()->sources.size();
    ASSERT_TRUE(drop());
    ASSERT_TRUE(wait());
    auto* picker = surface->findChild<QDialog*>("SagaArchivePicker");
    ASSERT_NE(picker, nullptr);
    ASSERT_TRUE(workspace.ActiveScene()->SetDimension(SagaEditor::SceneDimension::TwoD));
    picker->accept();
    EXPECT_FALSE(surface->findChild<QFutureWatcherBase*>("SagaModelImport"));
    EXPECT_EQ(workspace.Project()->sources.size(), sources);
    EXPECT_TRUE(workspace.ActiveScene()->Entities().empty());
}

TEST_F(GlbDropTests, ToolbarImportsASingleRarModelAndReportsDamagedArchives)
{
    const auto path = folder.filePath("Wings.RAR");
    WriteArchive(path, SagaEditor::TestArchives::Plane());
    auto* frame = viewport.DockWidget();
    frame->setParent(&dock);
    surface->resize(800, 600);
    auto* importButton = frame->findChild<QToolButton*>("SagaSceneImportModel");
    ASSERT_NE(importButton, nullptr);
    importButton->click();
    auto* dialog = surface->findChild<QFileDialog*>("SagaModelFileDialog");
    ASSERT_NE(dialog, nullptr);
    EXPECT_TRUE(dialog->selectedNameFilter().contains("*.rar"));
    dialog->selectFile(path);
    static_cast<QDialog*>(dialog)->accept();
    ASSERT_TRUE(wait());
    EXPECT_TRUE(importButton->isEnabled());
    EXPECT_FALSE(surface->findChild<QDialog*>("SagaArchivePicker"));
    ASSERT_EQ(workspace.ActiveScene()->Entities().size(), 1u);
    EXPECT_EQ(workspace.ActiveScene()->Entities().front().name, "Plane");
    EXPECT_FALSE(fs::exists(root / "Models"));
    EXPECT_TRUE(QFile::exists(path));

    WriteArchive(path, "broken");
    ASSERT_TRUE(drop());
    ASSERT_TRUE(wait());
    auto* warning = surface->findChild<QMessageBox*>();
    ASSERT_NE(warning, nullptr);
    EXPECT_FALSE(warning->text().isEmpty());
    warning->accept();
    EXPECT_EQ(refreshed, 1);
    EXPECT_EQ(workspace.ActiveScene()->Entities().size(), 1u);
}
} // namespace
