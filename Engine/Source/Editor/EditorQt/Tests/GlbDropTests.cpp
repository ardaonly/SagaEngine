// SPDX-License-Identifier: MPL-2.0

#include "SagaEditor/Commands/UndoRedoStack.h"
#include "SagaEditor/Kit/KitItems.h"
#include "SagaEditor/Kit/SagaAssets.h"
#include "SagaEngine/Resources/Formats/StaticModel.h"
#include "SagaEditor/Viewport/EditorRenderSceneSnapshot.h"
#include "SagaEditor/Panels/KitPanel.h"
#include "SagaEditor/Panels/WorldViewportPanel.h"
#include "SagaEditor/SceneEditing/SceneSelectionIdentity.h"
#include "SagaEditor/Selection/SelectionManager.h"
#include "SagaEditor/Workspace/EditorDocumentWorkspace.h"
#include "ModelArchiveFixtures.h"

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <QApplication>
#include <QByteArray>
#include <QDialogButtonBox>
#include <QDragEnterEvent>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QEventLoop>
#include <QFile>
#include <QFileDialog>
#include <QFutureWatcher>
#include <QImage>
#include <QLabel>
#include <QLineEdit>
#include <QProgressBar>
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
#include <iterator>
#include <map>
#include <memory>

namespace
{
namespace fs = std::filesystem;

using Json = nlohmann::json;

// Split the shipped medal's index buffer between its PNG and a metallic
// surface. A second mesh uses the full buffer and has two instances.
struct MedalScene
{
    Json doc;
    std::string binary;

    MedalScene()
    {
        std::ifstream file(fs::path(SAGA_SOURCE_ROOT) / "Engine/Content/Editor/SagaAssets/Saga/Models/mix.medal.glb",
                           std::ios::binary);
        file.exceptions(std::ios::badbit | std::ios::failbit);
        std::uint32_t length{};
        file.seekg(12);
        file.read(reinterpret_cast<char*>(&length), 4);
        file.seekg(20);
        std::string text(length, ' ');
        file.read(text.data(), length);
        doc = Json::parse(text);
        binary.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());

        doc["materials"].push_back({{"name", "Copper"}, {"pbrMetallicRoughness", {
            {"baseColorFactor", {0.8, 0.3, 0.1, 1}}, {"metallicFactor", 0.9}, {"roughnessFactor", 0.25}}}});
        auto full = doc.at("meshes").at(0).at("primitives").at(0);
        auto& accessors = doc.at("accessors");
        auto half = accessors.at(full.at("indices").get<std::size_t>());
        const auto count = half.at("count").get<unsigned>() / 6 * 3;
        const auto firstIndex = accessors.size();
        half["count"] = count;
        accessors.push_back(half);
        half["byteOffset"] = count * sizeof(std::uint32_t);
        accessors.push_back(half);
        auto front = full, back = full;
        front["indices"] = firstIndex;
        back["indices"] = firstIndex + 1;
        back["material"] = 1;
        full.erase("material"); // glTF default material
        doc["meshes"] = Json::array({{{"primitives", {front, back}}}, {{"primitives", {full}}}});
        doc["scene"] = 1;
        doc["scenes"] = Json::array({{{"nodes", {0}}}, {{"nodes", {1, 3}}}});
        doc["nodes"] = Json::array({
            {{"mesh", 99}}, // Unused scene.
            {{"mesh", 0}, {"name", "Pair"}, {"translation", {1, 0, 0}}, {"children", {2}},
             {"rotation", {0, 1, 0, 0}}, {"scale", {2, 1, 1}}},
            {{"mesh", 1}, {"name", "Badge"}, {"matrix", {-1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 2, 3, 0, 1}}},
            {{"mesh", 1}, {"name", "Copy"}, {"translation", {-1, 0, 0}}}
        });
    }

    void Write(const fs::path& path) const
    {
        auto text = doc.dump();
        while (text.size() % 4) text += ' ';
        const std::uint32_t header[] = {0x46546c67, 2, static_cast<std::uint32_t>(20 + text.size() + binary.size()),
                                        static_cast<std::uint32_t>(text.size()), 0x4e4f534a};
        std::ofstream file(path, std::ios::binary);
        file.write(reinterpret_cast<const char*>(header), sizeof(header));
        file << text << binary;
    }
};

TEST(GlbSceneTests, RejectsInvalidSceneGraphsTransformsAndLaterSurfaces)
{
    QTemporaryDir folder;
    ASSERT_TRUE(folder.isValid());
    const auto file = fs::path(folder.path().toStdU16String()) / "Case.glb";
    MedalScene fixture;
    const auto valid = fixture.doc;
    const auto rejected = [&](const char* message)
    {
        fixture.Write(file);
        std::string problem;
        EXPECT_FALSE(SagaEditor::ImportGlbPart(file, nullptr, problem));
        EXPECT_NE(problem.find(message), std::string::npos) << problem;
        fixture.doc = valid;
    };
    fixture.doc["nodes"][2]["children"] = {1};
    rejected("cyclic");
    fixture.doc["nodes"][2]["matrix"][4] = 0.5;
    rejected("shear");
    fixture.doc["nodes"][1]["rotation"] = {0, 0, 0, 0};
    rejected("quaternion");
    fixture.doc["materials"][1]["alphaMode"] = "BLEND";
    rejected("surface 2");
    fixture.doc["meshes"][0]["primitives"][1]["indices"] = 999;
    rejected("surface 2");
    fixture.doc["meshes"][0]["primitives"] = Json::array();
    rejected("primitives");
    fixture.doc["nodes"][1]["children"] = {2, 2};
    rejected("repeated");
    auto& primitives = fixture.doc["meshes"][0]["primitives"];
    const auto first = primitives[0];
    while (primitives.size() < 257) primitives.push_back(first);
    rejected("256 unique surfaces");
}

TEST(GlbSceneTests, BaseColourUsesTheSelectedUvSetAndBakesItsTransformOnce)
{
    QTemporaryDir folder;
    ASSERT_TRUE(folder.isValid());
    const auto file = fs::path(folder.path().toStdU16String()) / "Transformed.glb";
    MedalScene fixture;
    const auto read = [&]() -> std::optional<SagaEngine::Resources::StaticScene>
    {
        fixture.Write(file);
        std::ifstream input(file, std::ios::binary);
        std::string problem;
        auto result = SagaEngine::Resources::ImportStaticScene({std::istreambuf_iterator<char>(input), {}}, problem);
        EXPECT_TRUE(result) << problem;
        return result;
    };
    const auto before = read();
    ASSERT_TRUE(before);
    auto& attributes = fixture.doc["meshes"][0]["primitives"][0]["attributes"];
    attributes["TEXCOORD_1"] = attributes.at("TEXCOORD_0");
    attributes.erase("TEXCOORD_0");
    auto& texture = fixture.doc["materials"][0]["pbrMetallicRoughness"]["baseColorTexture"];
    fixture.doc["extensionsRequired"] = {"KHR_texture_transform"};
    texture["extensions"]["KHR_texture_transform"] = {
        {"texCoord", 1}, {"scale", {2, 3}}, {"rotation", 1.57079632679}, {"offset", {0.5, 0.25}}};
    const auto after = read();
    ASSERT_TRUE(after);
    const auto& a = before->surfaces.at(0).model.vertices;
    const auto& b = after->surfaces.at(0).model.vertices;
    ASSERT_EQ(a.size(), b.size());
    for (std::size_t i = 0; i < a.size(); ++i)
    {
        ASSERT_NEAR(b[i][6], 0.5f - 3.f * a[i][7], 1.e-5f);
        ASSERT_NEAR(b[i][7], 0.25f + 2.f * a[i][6], 1.e-5f);
    }
    EXPECT_TRUE(before->surfaces.at(1).model.vertices == after->surfaces.at(1).model.vertices);
}

TEST(GlbSceneTests, FailureOnALaterTextureDiscardsTheWholePart)
{
    QTemporaryDir folder;
    ASSERT_TRUE(folder.isValid());
    const auto file = fs::path(folder.path().toStdU16String()) / "Pair.glb";
    MedalScene fixture;
    auto& materials = fixture.doc["materials"];
    auto& first = materials[0]["pbrMetallicRoughness"];
    materials[1]["pbrMetallicRoughness"]["baseColorTexture"] = first.at("baseColorTexture");
    first.erase("baseColorTexture");
    fixture.Write(file);
    std::string problem;
    std::vector<std::size_t> prepared;
    const auto part = SagaEditor::ImportLocalModelPart(file, nullptr, problem,
        [&](std::size_t done, std::size_t total)
        {
            EXPECT_EQ(total, 3u);
            prepared.push_back(done);
            return true;
        });
    EXPECT_FALSE(part);
    EXPECT_EQ(prepared, (std::vector<std::size_t>{0, 1}));
    EXPECT_NE(problem.find("Pair / Copper"), std::string::npos) << problem;
    EXPECT_NE(problem.find("PNG"), std::string::npos);
}

TEST(GlbSceneTests, NoSceneUsesParentlessNodesAndRetainsLocalTransforms)
{
    QTemporaryDir folder;
    ASSERT_TRUE(folder.isValid());
    const auto file = fs::path(folder.path().toStdU16String()) / "Pivot.glb";
    MedalScene fixture;
    fixture.doc.erase("scenes");
    fixture.doc.erase("scene");
    fixture.doc["materials"][0]["pbrMetallicRoughness"].erase("baseColorTexture");
    fixture.doc["nodes"][0] = {{"name", "Pivot"}, {"children", {1, 3}}, {"translation", {7, 0, 0}}};
    fixture.Write(file);
    std::string problem;
    const auto part = SagaEditor::ImportGlbPart(file, nullptr, problem);
    ASSERT_TRUE(part) << problem;
    ASSERT_EQ(part->objects.size(), 7u);
    EXPECT_EQ(part->models.size(), 3u);
    EXPECT_EQ(part->objects[1].parent, 0u);
    EXPECT_EQ(part->objects[6].parent, 1u);
    const auto transform = Json::parse(part->objects[1].componentsJson).at(0);
    EXPECT_EQ(transform["position"], Json::array({7, 0, 0}));
    fixture.doc["nodes"][3]["children"] = {0};
    fixture.Write(file);
    EXPECT_FALSE(SagaEditor::ImportGlbPart(file, nullptr, problem));
    EXPECT_NE(problem.find("cycle"), std::string::npos);
}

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
    // A 2D scene imports pictures as sprites instead.
    EXPECT_FALSE(importButton->isHidden());
    EXPECT_EQ(importButton->text(), QStringLiteral("Import sprite"));
}

TEST_F(GlbDropTests, UnusedModelsKeepTheirFormatAndShortIdInTheKit)
{
    const auto medal = fs::path(SAGA_SOURCE_ROOT) / "Engine/Content/Editor/SagaAssets/Saga/Models/mix.medal.glb";
    const auto boat = root / "Boat.ObJ";
    std::ofstream(boat, std::ios::binary) << "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n";
    for (const auto& path : {medal, boat})
    {
        data.setUrls({QUrl::fromLocalFile(QString::fromStdU16String(path.u16string()))});
        ASSERT_TRUE(drop());
        ASSERT_TRUE(wait());
        ASSERT_EQ(workspace.ActiveScene()->Entities().size(), 1u);
        journal.Undo();
        ASSERT_TRUE(workspace.ActiveScene()->Entities().empty());
    }

    SagaEditor::KitPanel kit;
    kit.Widget()->setParent(&dock);
    kit.SetBackpackFolder(root / "Backpack");
    kit.SetDocumentWorkspace(&workspace);
    kit.OnInit();
    auto* sections = kit.Widget()->findChild<QTabBar*>("SagaKitSections");
    auto* cards = kit.Widget()->findChild<QListWidget*>("SagaKitCards");
    ASSERT_TRUE(sections && cards);
    sections->setCurrentIndex(3);
    EXPECT_EQ(cards->findItems(QStringLiteral("OBJ 697b00ab"), Qt::MatchExactly).size(), 1);
    EXPECT_EQ(cards->findItems(QStringLiteral("GLB 581b6304"), Qt::MatchExactly).size(), 1);
    kit.OnShutdown();
}

TEST_F(GlbDropTests, FilePickerAndDropsKeepModelsAndSpritesSeparate)
{
    auto* frame = viewport.DockWidget();
    frame->setParent(&dock);
    surface->resize(800, 600);
    auto* button = frame->findChild<QToolButton*>("SagaSceneImportModel");
    ASSERT_NE(button, nullptr);
    button->click();
    auto* dialog = surface->findChild<QFileDialog*>("SagaModelFileDialog");
    ASSERT_NE(dialog, nullptr);
    const auto filters = dialog->nameFilters();
    ASSERT_FALSE(filters.empty());
    for (const auto* suffix : {"glb", "obj", "zip", "rar"})
    {
        const auto pattern = QStringLiteral("*.") + QString::fromLatin1(suffix);
        EXPECT_TRUE(filters.first().contains(pattern));
        EXPECT_TRUE(filters.first().contains(pattern.toUpper()));
    }
    EXPECT_FALSE(filters.join(' ').contains("*.png", Qt::CaseInsensitive));
    EXPECT_FALSE(filters.join(' ').contains("*.fbx", Qt::CaseInsensitive));
    EXPECT_TRUE(filters.contains(QStringLiteral("GLB models (*.glb *.GLB)")));
    EXPECT_TRUE(filters.contains(QStringLiteral("OBJ geometry only (*.obj *.OBJ)")));
    // A user can type a file name that the active filter hides.
    Q_EMIT dialog->fileSelected(folder.filePath("Boat.fbx"));
    EXPECT_FALSE(surface->findChild<QFutureWatcherBase*>("SagaModelImport"));
    static_cast<QDialog*>(dialog)->reject();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);

    const auto picture = folder.filePath("Boat.PnG");
    QImage image(8, 8, QImage::Format_RGBA8888);
    image.fill(Qt::red);
    ASSERT_TRUE(image.save(picture, "PNG"));
    for (const auto& path : {picture, folder.filePath("Boat.fbx"), folder.filePath("Boat.glb.bak")})
    {
        data.setUrls({QUrl::fromLocalFile(path)});
        EXPECT_FALSE(drop());
    }
    auto* scene = workspace.ActiveScene();
    ASSERT_TRUE(scene->SetDimension(SagaEditor::SceneDimension::TwoD));
    button->click();
    dialog = surface->findChild<QFileDialog*>("SagaModelFileDialog");
    ASSERT_NE(dialog, nullptr);
    // A 2D scene takes PNG pictures, and both kinds of scene take sounds.
    ASSERT_EQ(dialog->nameFilters().size(), 2);
    EXPECT_TRUE(dialog->nameFilters().first().contains("*.png"));
    EXPECT_FALSE(dialog->nameFilters().first().contains("*.glb", Qt::CaseInsensitive));
    EXPECT_TRUE(dialog->nameFilters().last().contains("*.wav"));
    EXPECT_TRUE(filters.last().contains("*.ogg"));
    static_cast<QDialog*>(dialog)->reject();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    for (const auto* file : {"Boat.glb", "Boat.OBJ", "Boat.zip", "Boat.RAR"})
    {
        data.setUrls({QUrl::fromLocalFile(folder.filePath(file))});
        EXPECT_FALSE(drop());
    }
    data.setUrls({QUrl::fromLocalFile(picture)});
    ASSERT_TRUE(drop());
    ASSERT_TRUE(wait());
    ASSERT_EQ(scene->Entities().size(), 1u);
    EXPECT_EQ(scene->Entities().front().name, "Boat");
    journal.Undo();
    EXPECT_TRUE(scene->Entities().empty());
}

TEST_F(GlbDropTests, ProgressBelongsToTheActiveFileAndCancelNeverPlacesIt)
{
    auto* frame = viewport.DockWidget();
    frame->setParent(&dock);
    surface->resize(800, 600);
    auto* strip = frame->findChild<QFrame*>("SagaModelImportStrip");
    auto* bar = frame->findChild<QProgressBar*>("SagaModelImportProgress");
    auto* action = frame->findChild<QToolButton*>("SagaModelImportAction");
    auto* stage = frame->findChild<QLabel*>("SagaModelImportStage");
    auto* label = frame->findChild<QLabel*>("SagaModelImportName");
    ASSERT_TRUE(strip && bar && action && stage && label);
    EXPECT_TRUE(strip->isHidden());
    auto* scene = workspace.ActiveScene();
    ASSERT_NE(scene, nullptr);
    const auto before = scene->Entities().size();
    const auto sources = workspace.Project()->sources.size();
    const auto file = root / "Medals.glb";
    MedalScene fixture;
    fixture.Write(file);
    data.setUrls({QUrl::fromLocalFile(QString::fromStdU16String(file.u16string()))});

    ASSERT_TRUE(drop());
    EXPECT_FALSE(strip->isHidden());
    EXPECT_EQ(label->text(), QStringLiteral("Medals.glb"));
    EXPECT_EQ(bar->maximum(), 0);
    EXPECT_TRUE(action->isEnabled());
    action->click();
    ASSERT_TRUE(wait());
    EXPECT_TRUE(stage->text().contains("cancelled"));
    EXPECT_TRUE(bar->isHidden());
    EXPECT_EQ(scene->Entities().size(), before);
    EXPECT_EQ(workspace.Project()->sources.size(), sources);
    EXPECT_EQ(refreshed, 0);

    // Do not leave a success indicator on a malformed file.
    const auto bad = root / "Broken.glb";
    std::ofstream(bad, std::ios::binary) << "broken";
    data.setUrls({QUrl::fromLocalFile(QString::fromStdU16String(bad.u16string()))});
    ASSERT_TRUE(drop());
    ASSERT_TRUE(wait());
    EXPECT_EQ(label->text(), QStringLiteral("Broken.glb"));
    EXPECT_TRUE(stage->text().contains("failed"));
    EXPECT_TRUE(bar->isHidden());
    action->click();
    EXPECT_TRUE(strip->isHidden());

    data.setUrls({QUrl::fromLocalFile(QString::fromStdU16String(file.u16string()))});
    int surfaceCount = 0;
    const auto connection = QObject::connect(bar, &QProgressBar::valueChanged, bar, [&](int)
    {
        if (bar->maximum() > surfaceCount) surfaceCount = bar->maximum();
    });
    ASSERT_TRUE(drop());
    EXPECT_FALSE(bar->isHidden());
    EXPECT_EQ(bar->maximum(), 0);
    ASSERT_TRUE(wait());
    QObject::disconnect(connection);
    EXPECT_EQ(surfaceCount, 3);
    EXPECT_TRUE(stage->text().contains("3 surfaces"));
    EXPECT_EQ(bar->value(), bar->maximum());
    EXPECT_EQ(workspace.Project()->sources.size(), sources + 3);
    EXPECT_EQ(refreshed, 1);
}

TEST_F(GlbDropTests, AStaticCopyRequiresConsentAndNeverRereadsTheFile)
{
    const auto file = root / "Glass.glb";
    MedalScene fixture;
    fixture.doc["materials"][1]["alphaMode"] = "BLEND";
    fixture.doc["materials"][1]["pbrMetallicRoughness"]["baseColorFactor"][3] = 0.25;
    fixture.Write(file);
    data.setUrls({QUrl::fromLocalFile(QString::fromStdU16String(file.u16string()))});
    const auto before = workspace.Project()->sources.size();
    for (auto button : {QMessageBox::Cancel, QMessageBox::Yes})
    {
        ASSERT_TRUE(drop());
        ASSERT_TRUE(wait());
        auto* review = surface->findChild<QMessageBox*>("SagaModelImportReview");
        ASSERT_TRUE(review);
        EXPECT_TRUE(review->informativeText().contains("opaque"));
        EXPECT_EQ(review->defaultButton(), review->button(QMessageBox::Cancel));
        EXPECT_EQ(workspace.Project()->sources.size(), before);
        EXPECT_FALSE(fs::exists(root / "Content/Models"));
        EXPECT_FALSE(journal.CanUndo());
        if (button == QMessageBox::Yes) ASSERT_TRUE(fs::remove(file));
        review->button(button)->click();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    }
    EXPECT_EQ(workspace.ActiveScene()->Entities().size(), 6u);
    EXPECT_EQ(workspace.Project()->sources.size(), before + 3);
    EXPECT_EQ(refreshed, 1);
    journal.Undo();
    EXPECT_TRUE(workspace.ActiveScene()->Entities().empty());
}

TEST_F(GlbDropTests, AStaleStaticModelConfirmationCannotModifyTheNewScene)
{
    const auto file = root / "Cutout.glb";
    MedalScene fixture;
    fixture.doc["materials"][1]["alphaMode"] = "MASK";
    fixture.Write(file);
    data.setUrls({QUrl::fromLocalFile(QString::fromStdU16String(file.u16string()))});
    ASSERT_TRUE(drop());
    ASSERT_TRUE(wait());
    auto* review = surface->findChild<QMessageBox*>("SagaModelImportReview");
    ASSERT_TRUE(review);
    ASSERT_TRUE(workspace.ActiveScene()->SetDimension(SagaEditor::SceneDimension::TwoD));
    review->button(QMessageBox::Yes)->click();
    EXPECT_TRUE(workspace.ActiveScene()->Entities().empty());
    EXPECT_FALSE(fs::exists(root / "Content/Models"));
    EXPECT_EQ(refreshed, 0);
}

TEST_F(GlbDropTests, OpeningAnotherProjectDiscardsAnInFlightScene)
{
    const auto file = root / "Medals.glb";
    MedalScene{}.Write(file);
    data.setUrls({QUrl::fromLocalFile(QString::fromStdU16String(file.u16string()))});
    const auto other = root / "Other";
    fs::create_directories(other);
    std::ofstream(other / "Drop.sagaproj") << "{}";
    std::ofstream(other / "Main.sagascene") << R"({"schemaVersion":1,"sceneId":"main","entities":[]})";

    ASSERT_TRUE(drop());
    ASSERT_TRUE(workspace.OpenProject(other));
    ASSERT_TRUE(wait());
    EXPECT_TRUE(workspace.ActiveScene()->Entities().empty());
    EXPECT_FALSE(fs::exists(root / "Content/Models"));
    EXPECT_FALSE(fs::exists(other / "Content/Models"));
    EXPECT_FALSE(journal.CanUndo());
    EXPECT_EQ(refreshed, 0);
}

TEST_F(GlbDropTests, ClosingTheProjectDuringImportDiscardsTheResult)
{
    const auto file = root / "Medals.glb";
    MedalScene{}.Write(file);
    data.setUrls({QUrl::fromLocalFile(QString::fromStdU16String(file.u16string()))});
    ASSERT_TRUE(drop());
    workspace.Close();
    ASSERT_TRUE(wait());
    EXPECT_FALSE(workspace.IsOpen());
    EXPECT_FALSE(fs::exists(root / "Content/Models"));
    EXPECT_FALSE(journal.CanUndo());
    EXPECT_EQ(refreshed, 0);
}

TEST_F(GlbDropTests, CanStopBetweenSurfacesBeforeEncodingTheWholeModel)
{
    const auto file = root / "Medals.glb";
    MedalScene fixture;
    fixture.doc["materials"][0]["pbrMetallicRoughness"].erase("baseColorTexture");
    fixture.Write(file);
    std::vector<std::size_t> counts;
    std::string problem;
    const auto part = SagaEditor::ImportLocalModelPart(file, nullptr, problem,
        [&](std::size_t prepared, std::size_t total)
        {
            EXPECT_EQ(total, 3u);
            counts.push_back(prepared);
            return prepared < 2;
        });
    EXPECT_FALSE(part);
    EXPECT_EQ(counts, (std::vector<std::size_t>{0, 1, 2}));
}

TEST_F(GlbDropTests, PlacesEverySurfaceWithItsOwnMaterialAndSharesInstancesAsOneUndoStep)
{
    auto* scene = workspace.ActiveScene();
    ASSERT_NE(scene, nullptr);
    const auto before = scene->Entities().size();
    const auto sources = workspace.Project()->sources.size();
    const auto file = root / "Medals.glb";
    data.setUrls({QUrl::fromLocalFile(QString::fromStdU16String(file.u16string()))});
    MedalScene fixture;
    fixture.doc["materials"][1]["doubleSided"] = true;
    fixture.doc["materials"][1]["alphaMode"] = "INVALID";
    fixture.Write(file);
    ASSERT_TRUE(drop());
    ASSERT_TRUE(wait());
    EXPECT_EQ(scene->Entities().size(), before);
    EXPECT_EQ(workspace.Project()->sources.size(), sources);
    EXPECT_EQ(refreshed, 0);

    fixture.doc["materials"][1].erase("alphaMode");
    fixture.Write(file);
    ASSERT_TRUE(drop());
    ASSERT_TRUE(wait());
    const auto& entities = scene->Entities();
    ASSERT_EQ(entities.size(), before + 6);
    EXPECT_EQ(workspace.Project()->sources.size(), sources + 3);
    EXPECT_EQ(refreshed, 1);
    const auto group = entities[before].entityId;
    EXPECT_EQ(selection.GetPrimary(), SagaEditor::SceneSelectionId(scene->SceneId(), group));
    EXPECT_EQ(entities[before + 1].parentEntityId, group);
    EXPECT_EQ(entities[before + 2].parentEntityId, entities[before + 1].entityId);
    EXPECT_EQ(entities[before + 3].name, "Copper");
    EXPECT_EQ(entities[before + 4].parentEntityId, entities[before + 1].entityId);
    EXPECT_EQ(entities[before + 5].parentEntityId, group);

    const auto render = SagaEditor::BuildEditorRenderSceneSnapshot(*scene);
    ASSERT_TRUE(render.Succeeded());
    // Draws are sorted by id, independently of the scene tree's insertion order.
    std::map<std::string, SagaEditor::EditorRenderEntitySnapshot> draws;
    for (const auto& draw : render.snapshot.entities) draws.emplace(draw.sceneEntityId, draw);
    ASSERT_EQ(draws.size(), 4u);
    const auto& front = draws.at(entities[before + 2].entityId);
    const auto& back = draws.at(entities[before + 3].entityId);
    const auto& badge = draws.at(entities[before + 4].entityId);
    const auto& copy = draws.at(entities[before + 5].entityId);
    EXPECT_NE(front.materialArtifactId, back.materialArtifactId);
    EXPECT_EQ(badge.materialArtifactId, copy.materialArtifactId);
    EXPECT_EQ(badge.meshArtifactId, copy.meshArtifactId);
    EXPECT_NEAR(badge.worldTransform.position.x - front.worldTransform.position.x, -4, 1e-4);
    EXPECT_NEAR(badge.worldTransform.position.y - front.worldTransform.position.y, 3, 1e-4);
    EXPECT_NEAR(badge.worldTransform.xAxis.x, 2, 1e-4);

    const auto backpack = root / "MyKit";
    ASSERT_EQ(SagaEditor::SaveToBackpack(workspace, group, "Assembly", backpack), "");
    const auto saved = SagaEditor::LoadBackpack(backpack);
    ASSERT_EQ(saved.size(), 1u);
    ASSERT_EQ(saved[0].models.size(), 3u);
    EXPECT_EQ(saved[0].objects.size(), 6u);
    const auto source = [&](const auto& draw)
    {
        const auto& mesh = draw.meshArtifactId;
        const auto id = mesh.substr(0, mesh.size() - 5);
        EXPECT_EQ(draw.materialArtifactId, id + ".material");
        EXPECT_TRUE(workspace.HasImportedModel(id));
        return Json::parse(std::ifstream(root / "Content" / "Models" / id / "model.asset.json"));
    };
    const auto satin = source(front), copper = source(back), plain = source(badge);
    EXPECT_TRUE(satin["geometry"]["indicesU32"] != copper["geometry"]["indicesU32"]);
    const auto indexBytes = [](const Json& model)
    {
        const auto& encoded = model.at("geometry").at("indicesU32").get_ref<const std::string&>();
        return QByteArray::fromBase64(QByteArray::fromStdString(encoded)).size();
    };
    ASSERT_GT(indexBytes(satin), 0);
    EXPECT_EQ(indexBytes(copper), 2 * indexBytes(satin));
    EXPECT_TRUE(satin["material"].contains("albedo"));
    EXPECT_FALSE(copper["material"].contains("albedo"));
    EXPECT_EQ(copper["material"]["baseColor"], Json::array({0.8, 0.3, 0.1, 1}));
    EXPECT_EQ(copper["material"]["metallic"], 0.9);
    EXPECT_EQ(copper["material"]["roughness"], 0.25);
    EXPECT_EQ(plain["material"]["baseColor"], Json::array({1, 1, 1, 1}));
    journal.Undo();
    EXPECT_EQ(scene->Entities().size(), before);
    journal.Redo();
    EXPECT_EQ(scene->Entities().size(), before + 6);
    EXPECT_TRUE(scene->FindEntity(group));
    ASSERT_TRUE(drop());
    ASSERT_TRUE(wait());
    EXPECT_EQ(scene->Entities().size(), before + 12);
    EXPECT_EQ(workspace.Project()->sources.size(), sources + 3);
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
    auto* progress = frame->findChild<QFrame*>("SagaModelImportStrip");
    ASSERT_NE(progress, nullptr);
    EXPECT_TRUE(progress->isHidden());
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
