// SPDX-License-Identifier: MPL-2.0

#include "SagaEditor/Commands/UndoRedoStack.h"
#include "SagaEditor/Panels/WorldViewportPanel.h"
#include "SagaEditor/SceneEditing/SceneSelectionIdentity.h"
#include "SagaEditor/Selection/SelectionManager.h"
#include "SagaEditor/Workspace/EditorDocumentWorkspace.h"

#include <gtest/gtest.h>

#include <QApplication>
#include <QDragEnterEvent>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QEventLoop>
#include <QFutureWatcher>
#include <QMimeData>
#include <QTemporaryDir>
#include <QTimer>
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

TEST(GlbDropTests, LocalFilesCopyToThePointerAndReuseTheirSource)
{
    if (!QCoreApplication::instance())
    {
        qputenv("QT_QPA_PLATFORM", "offscreen");
        static int argc = 1;
        static char name[] = "GlbDropTests";
        static char* argv[] = {name, nullptr};
        static QApplication app(argc, argv);
    }
    QTemporaryDir folder;
    ASSERT_TRUE(folder.isValid());
    const auto root = fs::path(folder.path().toStdU16String());
    std::ofstream(root / "Drop.sagaproj") << "{}";
    std::ofstream(root / "Main.sagascene") << R"({"schemaVersion":1,"sceneId":"main","entities":[]})";
    SagaEditor::EditorDocumentWorkspace workspace(std::make_shared<DropProject>());
    ASSERT_TRUE(workspace.OpenProject(root));
    SagaEditor::SelectionManager selection;
    SagaEditor::UndoRedoStack journal;
    QWidget dock;
    SagaEditor::WorldViewportPanel viewport;
    auto* surface = viewport.Widget();
    surface->setParent(&dock);
    surface->resize(800, 600);
    viewport.SetDocumentWorkspace(&workspace);
    viewport.SetSelectionManager(&selection);
    viewport.SetUndoRedoStack(&journal);
    int refreshed = 0;
    viewport.SetCommandRunner([&](const auto& id)
    {
        if (id == "saga.command.package.refresh") ++refreshed;
    });
    viewport.OnInit();
    auto* scene = workspace.ActiveScene();
    ASSERT_NE(scene, nullptr);
    const auto before = scene->Entities().size();
    const auto sources = workspace.Project()->sources.size();
    const auto file = root / u8"Mavi İşaret.GLB";
    fs::copy_file(fs::path(SAGA_SOURCE_ROOT) / "Engine/Content/Editor/SagaAssets/Saga/Models/mix.medal.glb", file);
    const auto url = QUrl::fromLocalFile(QString::fromStdU16String(file.u16string()));
    const QPoint ground(520, 470);
    QMimeData data;
    data.setUrls({url});
    const auto drop = [&]
    {
        QDragEnterEvent enter(ground, Qt::CopyAction | Qt::MoveAction, &data, Qt::LeftButton, Qt::ShiftModifier);
        QApplication::sendEvent(surface, &enter);
        if (!enter.isAccepted() || enter.dropAction() != Qt::CopyAction) return false;
        QDragMoveEvent move(ground, Qt::CopyAction, &data, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(surface, &move);
        if (!move.isAccepted()) return false;
        QDropEvent event(ground, Qt::CopyAction | Qt::MoveAction, &data, Qt::LeftButton, Qt::ShiftModifier);
        QApplication::sendEvent(surface, &event);
        return event.isAccepted() && event.dropAction() == Qt::CopyAction;
    };
    const auto wait = [&]
    {
        auto* job = surface->findChild<QFutureWatcherBase*>("SagaGlbImport");
        if (!job) return false;
        QEventLoop loop;
        QObject::connect(job, &QFutureWatcherBase::finished, &loop, &QEventLoop::quit);
        QTimer::singleShot(10000, &loop, [&] { loop.exit(1); });
        const auto completed = loop.exec() == 0;
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        return completed;
    };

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
    data.setUrls({QUrl::fromLocalFile(QStringLiteral("/tmp/another.obj"))});
    EXPECT_FALSE(drop());
    viewport.OnShutdown();
}
} // namespace
