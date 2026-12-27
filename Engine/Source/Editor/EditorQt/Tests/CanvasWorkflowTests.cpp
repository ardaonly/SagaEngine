// SPDX-License-Identifier: MPL-2.0

#include "SagaEditor/Commands/UndoRedoStack.h"
#include "SagaEditor/Kit/KitItems.h"
#include "SagaEditor/Panels/InspectorPanel.h"
#include "SagaEditor/Panels/KitPanel.h"
#include "SagaEditor/SceneEditing/SceneSelectionIdentity.h"
#include "SagaEditor/Selection/SelectionManager.h"
#include "SagaEditor/Workspace/EditorDocumentWorkspace.h"

#include <gtest/gtest.h>

#include <QApplication>
#include <QByteArray>
#include <QColorDialog>
#include <QElapsedTimer>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QListWidget>
#include <QTabBar>
#include <QTemporaryDir>
#include <QThread>
#include <QTimer>
#include <QToolButton>

#include <array>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <string>

namespace
{
class CanvasTestClient final : public SagaEditor::IProjectToolClient
{
public:
    SagaEditor::ProjectToolResult result;
    SagaEditor::ProjectToolResult Validate(const std::filesystem::path&) const override { return result; }
    SagaEditor::ProjectToolResult CreateStarterArena(
        const SagaEditor::ProjectTemplateRequest&) const override { return result; }
};

struct CanvasWorkflowTest : testing::Test
{
    QTemporaryDir folder;
    std::filesystem::path root;
    std::shared_ptr<CanvasTestClient> client = std::make_shared<CanvasTestClient>();
    SagaEditor::EditorDocumentWorkspace workspace{client};
    SagaEditor::SelectionManager selection;
    SagaEditor::UndoRedoStack journal;
    const std::string model = R"({
        "schemaVersion":2,"kind":"static-model","assetId":"drawing.sign",
        "geometry":{"profile":{"layerId":"arrow","pivot":[0,0],"closed":true,"thickness":0.15,
            "points":[{"id":"a","position":[-1,-1]},{"id":"b","position":[1,0]},
                      {"id":"c","position":[-1,1]}]}},
        "material":{"baseColor":[1,0,0,1],"shaderDependency":"renderer.solid"},
        "provenance":{"license":"LicenseRef-Project","author":"Artist","origin":"Saga Studio drawing"}
    })";

    static void SetUpTestSuite()
    {
        if (QCoreApplication::instance()) return;
        qputenv("QT_QPA_PLATFORM", "offscreen");
        static int argc = 1;
        static char name[] = "SagaCanvasWorkflow";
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
        auto& project = client->result.project;
        client->result.passed = true;
        project.projectId = "f2ea2b57-ed20-4daa-87ee-acaf79681b5b";
        project.displayName = "Canvas";
        project.projectRoot = root;
        project.manifestPath = root / "Project.sagaproj";
        project.sources = {{"scene", "main", "scene", "Scene.sagascene", root / "Scene.sagascene"}};
        ASSERT_TRUE(workspace.OpenProject(root));
        const auto problem = workspace.SaveDrawing("drawing.sign", {}, model);
        ASSERT_TRUE(problem.empty()) << problem;
    }
};

TEST_F(CanvasWorkflowTest, ProjectDrawingCanBePlacedFromTheVisiblePreviewAndUndone)
{
    using namespace SagaEditor;
    KitPanel kit;
    kit.SetDocumentWorkspace(&workspace);
    kit.SetBackpackFolder(root / "Kit");
    kit.SetToolboxFolder(root / "Toolbox");
    kit.SetSelectionManager(&selection);
    kit.SetUndoRedoStack(&journal);
    kit.SetViewCentre([] { return std::array<float, 3>{4, 2, 0}; });
    kit.OnInit();
    auto* tabs = kit.Widget()->findChild<QTabBar*>("SagaKitSections");
    auto* cards = kit.Widget()->findChild<QListWidget*>("SagaKitCards");
    ASSERT_TRUE(tabs && cards);
    for (int i = 0; i < tabs->count(); ++i)
        if (tabs->tabText(i) == QStringLiteral("In this project")) tabs->setCurrentIndex(i);
    for (int i = 0; i < cards->count(); ++i)
        if (cards->item(i)->data(Qt::UserRole + 1).toString() == QStringLiteral("model/drawing.sign"))
            cards->setCurrentRow(i);
    auto* actions = kit.Widget()->findChild<QWidget*>("SagaKitDrawingActions");
    auto* edit = kit.Widget()->findChild<QToolButton*>("SagaKitOpenCanvas");
    auto* apply = kit.Widget()->findChild<QToolButton*>("SagaKitUseCanvas");
    auto* add = kit.Widget()->findChild<QToolButton*>("SagaKitPlaceModel");
    ASSERT_TRUE(actions && edit && apply && add);
    ASSERT_FALSE(actions->isHidden());
    EXPECT_TRUE(edit->isEnabled());
    EXPECT_FALSE(apply->isEnabled());
    ASSERT_EQ(add->text(), QStringLiteral("Add to scene"));
    ASSERT_TRUE(add->isEnabled());
    auto* scene = workspace.ActiveScene();
    const auto count = scene->Entities().size();
    add->click();
    ASSERT_EQ(scene->Entities().size(), count + 1);
    const auto& placed = scene->Entities().back();
    ASSERT_TRUE(placed.transform);
    EXPECT_EQ(placed.transform->position[0], 4);
    EXPECT_EQ(placed.transform->position[1], 2);
    EXPECT_EQ(selection.GetPrimary(), SceneSelectionId(scene->SceneId(), placed.entityId));
    EXPECT_TRUE(apply->isEnabled());
    journal.Undo();
    EXPECT_EQ(scene->Entities().size(), count);
    EXPECT_TRUE(workspace.OpenDrawing("drawing.sign"));
    tabs->setCurrentIndex(0);
    EXPECT_TRUE(actions->isHidden());
    kit.OnShutdown();
}

TEST_F(CanvasWorkflowTest, InspectorColorChangesOneChildAndUndoRestoresTheSharedSource)
{
    using namespace SagaEditor;
    auto* scene = workspace.ActiveScene();
    const std::string components = R"([
        {"type":"Transform","position":[0,1,0],"rotation":[0,0,0,1],"scale":[1,1,1]},
        {"type":"MeshRenderer","meshAssetId":"drawing.sign.mesh","materialAssetId":"drawing.sign.material"}])";
    const auto left = scene->CreateEntity("Left", "root", components);
    const auto right = scene->CreateEntity("Right", std::nullopt, components);
    ASSERT_TRUE(left && right);
    int refreshes = 0;
    InspectorPanel inspector;
    inspector.SetDocumentWorkspace(&workspace);
    inspector.SetSelectionManager(&selection);
    inspector.SetUndoRedoStack(&journal);
    inspector.SetEditAppearanceHandler([](const std::string&) {}, [&] { ++refreshes; });
    inspector.OnInit();
    const auto parent = SceneSelectionId(scene->SceneId(), "root");
    selection.SetSelection(parent);
    auto* color = inspector.Widget()->findChild<QToolButton*>("SagaInspectorCanvasColor");
    auto* scope = inspector.Widget()->findChild<QLabel*>("SagaInspectorColorScope");
    ASSERT_TRUE(color && scope);
    QElapsedTimer timer;
    timer.start();
    while (color->isHidden() && timer.elapsed() < 2000)
    {
        QApplication::processEvents();
        QThread::msleep(5);
    }
    ASSERT_FALSE(color->isHidden());
    EXPECT_TRUE(scope->text().contains("Left"));
    EXPECT_TRUE(scope->text().contains("1 other object"));
    const auto pick = [color](bool accept)
    {
        QTimer::singleShot(0, [accept]
        {
            auto* dialog = qobject_cast<QColorDialog*>(QApplication::activeModalWidget());
            if (!dialog)
            {
                if (auto* window = QApplication::activeModalWidget()) window->close();
                FAIL() << "Expected the Canvas color picker";
            }
            dialog->setCurrentColor(QColor(0, 255, 0));
            if (accept) dialog->accept();
            else dialog->reject();
        });
        // A regression must not leave an unattended warning dialog waiting forever.
        QTimer timeout;
        timeout.setSingleShot(true);
        QObject::connect(&timeout, &QTimer::timeout, []
        {
            if (auto* window = QApplication::activeModalWidget()) window->close();
            ADD_FAILURE() << "Canvas color dialog timed out";
        });
        timeout.start(3000);
        color->click();
    };
    pick(false);
    EXPECT_FALSE(journal.CanUndo());
    EXPECT_EQ(refreshes, 0);
    EXPECT_FALSE(workspace.OpenDrawing("drawing.sign-copy"));
    pick(true);
    EXPECT_EQ(refreshes, 1);
    ASSERT_TRUE(journal.CanUndo());
    const auto changed = OpenCanvasColor(workspace, "root");
    ASSERT_TRUE(changed);
    EXPECT_EQ(changed->target.entityId, *left);
    EXPECT_EQ(changed->target.modelId, "drawing.sign-copy");
    EXPECT_EQ(changed->rgb[1], 1);
    const auto oldJson = QJsonDocument::fromJson(QByteArray::fromStdString(model)).object();
    const auto newJson = QJsonDocument::fromJson(QByteArray::fromStdString(changed->source)).object();
    EXPECT_EQ(newJson["geometry"], oldJson["geometry"]);
    EXPECT_EQ(newJson["provenance"], oldJson["provenance"]);
    const auto other = OpenCanvasColor(workspace, *right);
    ASSERT_TRUE(other);
    EXPECT_EQ(other->source, model);
    EXPECT_EQ(selection.GetPrimary(), parent);
    journal.Undo();
    EXPECT_FALSE(workspace.OpenDrawing("drawing.sign-copy"));
    EXPECT_FALSE(journal.CanUndo());
    journal.Redo();
    QApplication::processEvents();
    EXPECT_EQ(refreshes, 3);
    EXPECT_EQ(selection.GetPrimary(), parent);
    ASSERT_TRUE(workspace.SaveAll());
    EditorDocumentWorkspace reopened(client);
    ASSERT_TRUE(reopened.OpenProject(root));
    const auto restored = OpenCanvasColor(reopened, "root");
    ASSERT_TRUE(restored);
    EXPECT_EQ(restored->rgb, changed->rgb);
    inspector.OnShutdown();
}

TEST_F(CanvasWorkflowTest, ColorRefusesAmbiguousOrStaleTargetsAndSkipsNoOpEdits)
{
    using namespace SagaEditor;
    auto* scene = workspace.ActiveScene();
    ASSERT_TRUE(scene->SetAppearance("root", "drawing.sign.mesh", "drawing.sign.material"));
    const auto draft = OpenCanvasColor(workspace, "root");
    ASSERT_TRUE(draft);
    EXPECT_TRUE(ApplyCanvasColor(workspace, journal, *draft, draft->rgb).empty());
    EXPECT_FALSE(ApplyCanvasColor(workspace, journal, *draft, {-1, 0, 0}).empty());
    ASSERT_TRUE(scene->CreateEntity("Child", "root", R"([
        {"type":"Transform","position":[0,0,0],"rotation":[0,0,0,1],"scale":[1,1,1]},
        {"type":"MeshRenderer","meshAssetId":"drawing.sign.mesh","materialAssetId":"drawing.sign.material"}])"));
    EXPECT_FALSE(OpenCanvasColor(workspace, "root"));
    EXPECT_FALSE(ApplyCanvasColor(workspace, journal, *draft, {0, 1, 0}).empty());
    EXPECT_FALSE(journal.CanUndo());
    EXPECT_FALSE(workspace.OpenDrawing("drawing.sign-copy"));
}

TEST_F(CanvasWorkflowTest, ColorKeepsAnExternalEditAndDoesNotOverwriteAnUnregisteredFolder)
{
    using namespace SagaEditor;
    auto* scene = workspace.ActiveScene();
    ASSERT_TRUE(scene->SetAppearance("root", "drawing.sign.mesh", "drawing.sign.material"));
    const auto first = OpenCanvasColor(workspace, "root");
    ASSERT_TRUE(first);
    const auto path = root / "Content/Models/drawing.sign/model.asset.json";
    std::ofstream(path, std::ios::binary) << model << '\n';
    EXPECT_FALSE(ApplyCanvasColor(workspace, journal, *first, {0, 1, 0}).empty());
    EXPECT_FALSE(journal.CanUndo());
    const auto next = OpenCanvasColor(workspace, "root");
    ASSERT_TRUE(next);
    EXPECT_EQ(next->source, model + "\n");
    const auto keep = root / "Content/Models/drawing.sign-copy";
    ASSERT_TRUE(std::filesystem::create_directory(keep));
    std::ofstream(keep / "note.txt") << "keep";
    const auto result = ApplyCanvasColor(workspace, journal, *next, {0, 0, 1});
    ASSERT_TRUE(result.empty()) << result;
    const auto changed = OpenCanvasColor(workspace, "root");
    ASSERT_TRUE(changed);
    EXPECT_EQ(changed->target.modelId, "drawing.sign-copy-2");
    journal.Undo();
    EXPECT_TRUE(std::filesystem::exists(keep / "note.txt"));
    EXPECT_FALSE(workspace.OpenDrawing("drawing.sign-copy-2"));
}
} // namespace
