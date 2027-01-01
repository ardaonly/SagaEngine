// SPDX-License-Identifier: MPL-2.0

#include "SagaEditor/Workspace/EditorDocumentWorkspace.h"
#include "SagaEditor/Play/PlaySourceSnapshot.h"
#include "SagaEditor/Commands/UndoRedoStack.h"
#include "SagaEditor/Kit/KitItems.h"
#include "SagaEditor/Kit/KitLibrary.h"
#include "SagaEditor/Kit/DrawingAppearance.h"
#include "SagaEditor/Kit/DrawingAssembly.h"
#include "SagaEditor/Kit/SagaAssets.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <memory>

namespace
{
namespace fs = std::filesystem;

class FakeProjectClient final : public SagaEditor::IProjectToolClient
{
public:
    SagaEditor::ProjectToolResult result;
    SagaEditor::ProjectToolResult Validate(const fs::path&) const override { return result; }
    SagaEditor::ProjectToolResult CreateStarterArena(
        const SagaEditor::ProjectTemplateRequest&) const override { return result; }
};

void Write(const fs::path& path, std::string_view bytes)
{
    fs::create_directories(path.parent_path());
    std::ofstream output(path, std::ios::binary);
    output << bytes;
}

std::string Read(const fs::path& path)
{
    std::ifstream input(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}

fs::path FixtureRoot()
{
    const auto root = fs::temp_directory_path() /
        ("saga-editor-workspace-" + std::to_string(
            std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directories(root);
    Write(root / "Project.sagaproj", "{}\n");
    Write(root / "Scenes/Main.sagascene",
        R"({"schemaVersion":1,"sceneId":"main","entities":[{"entityId":"root","name":"Root","components":[{"type":"Transform","position":[0,0,0],"rotation":[0,0,0,1],"scale":[1,1,1]}]}]})");
    Write(root / "Input/Input.saga.json",
        R"({"schemaVersion":1,"inputMapId":"main","actions":[]})");
    Write(root / "Scripts/Door.cs", "public class Door {}\n");
    Write(root / "Assets/Ground.asset.json", "{}\n");
    Write(root / "SagaPackage.lock", "{}\n");
    return root;
}

SagaEditor::ProjectToolResult ProjectResult(const fs::path& root)
{
    SagaEditor::ProjectToolResult result;
    result.passed = true;
    result.project.projectId = "8f21adcb-0085-4ef0-b54e-c1ed2501cf44";
    result.project.displayName = "Fixture";
    result.project.projectRoot = root;
    result.project.manifestPath = root / "Project.sagaproj";
    result.project.sources = {
        {"scene", "main", "scene", "Scenes/Main.sagascene", root / "Scenes/Main.sagascene"},
        {"inputMap", "main-input", "input-map", "Input/Input.saga.json", root / "Input/Input.saga.json"},
        {"scriptFolder", "scripts", "csharp", "Scripts", root / "Scripts"},
        {"asset", "ground", "primitive", "Assets/Ground.asset.json", root / "Assets/Ground.asset.json"},
    };
    return result;
}
}

TEST(EditorDocumentWorkspaceTests, OpensCanonicalDocumentsAndClassifiesTrackedLock)
{
    const auto root = FixtureRoot();
    auto client = std::make_shared<FakeProjectClient>();
    client->result = ProjectResult(root);
    SagaEditor::EditorDocumentWorkspace workspace(client);

    ASSERT_TRUE(workspace.OpenProject(root));
    ASSERT_NE(workspace.ProjectSource(), nullptr);
    ASSERT_NE(workspace.ActiveScene(), nullptr);
    EXPECT_EQ(workspace.Scenes().size(), 1U);
    EXPECT_EQ(workspace.Scripts().size(), 1U);
    EXPECT_EQ(workspace.InputMaps().size(), 1U);
    const auto lock = std::find_if(workspace.SourceListing().begin(), workspace.SourceListing().end(),
        [](const auto& entry) { return entry.kind == "package-lock"; });
    ASSERT_NE(lock, workspace.SourceListing().end());
    EXPECT_EQ(lock->classification,
              SagaEditor::ProjectSourceClassification::GeneratedStateTrackedException);
    fs::remove_all(root);
}

TEST(EditorDocumentWorkspaceTests, FoldlightRequiresTheCurrentContentVersionAsAString)
{
    const auto root = FixtureRoot();
    auto client = std::make_shared<FakeProjectClient>();
    client->result = ProjectResult(root);
    SagaEditor::EditorDocumentWorkspace workspace(client);
    ASSERT_TRUE(workspace.OpenProject(root));

    const auto manifest = [](const std::string& version)
    {
        return R"({"dependencies":[{"packageId":"com.saga.foldlight","version":)" + version +
            R"(,"modules":["foldlight.scene"]}]})";
    };
    const auto version = std::string(SagaRuntime::Play::kContentContractVersion);
    ASSERT_TRUE(workspace.ProjectSource()->ReplaceText(manifest("\"" + version + "\"")));
    EXPECT_TRUE(workspace.FoldlightEnabled());
    ASSERT_TRUE(workspace.ProjectSource()->ReplaceText(manifest("1")));
    EXPECT_FALSE(workspace.FoldlightEnabled());
    ASSERT_TRUE(workspace.ProjectSource()->ReplaceText(manifest(R"("0.0.0")")));
    EXPECT_FALSE(workspace.FoldlightEnabled());
    fs::remove_all(root);
}

namespace
{
struct ProjectDrawingTest : testing::Test
{
    const fs::path root = FixtureRoot();
    const fs::path file = root / "Content/Models/drawing.star/model.asset.json";
    const std::string id = "drawing.star";
    const std::string source = R"({
        "schemaVersion":2,"kind":"static-model","assetId":"drawing.star",
        "geometry":{"profile":{"layerId":"shape","pivot":[0,0],"closed":true,
            "points":[{"id":"p1","position":[-1,0]},{"id":"p2","position":[1,0]},{"id":"p3","position":[0,1]}]}},
        "material":{"baseColor":[1,0,0,1],"shaderDependency":"renderer.solid"},
        "provenance":{"license":"LicenseRef-Project","author":"Project author","origin":"Saga Studio drawing"}
    })";
    std::shared_ptr<FakeProjectClient> client = std::make_shared<FakeProjectClient>();
    SagaEditor::EditorDocumentWorkspace workspace{client};

    void SetUp() override
    {
        client->result = ProjectResult(root);
        Write(root / "Project.sagaproj", R"({"scenes":[{"id":"main","kind":"scene","path":"Scenes/Main.sagascene"}]})");
        ASSERT_TRUE(workspace.OpenProject(root));
        const auto problem = workspace.SaveDrawing(id, {}, source);
        ASSERT_TRUE(problem.empty()) << problem;
    }

    void TearDown() override { fs::remove_all(root); }
};

TEST_F(ProjectDrawingTest, CatalogVariantsPlaceTheDefaultShownOnTheCard)
{
    const auto catalog = SagaEditor::LoadSagaAssetCatalog(fs::path(SAGA_SOURCE_ROOT) /
        "Engine/Content/Editor/SagaAssets");
    ASSERT_TRUE(catalog);
    const auto* medal = catalog->Find("mix.medal");
    ASSERT_NE(medal, nullptr);
    ASSERT_GT(medal->models.size(), 1u);
    // The importer reads the real GLB. Only the host's PNG decoder is substituted.
    const auto decode = [](const std::vector<std::uint8_t>&) -> std::optional<SagaEditor::SagaModelImage>
    {
        return SagaEditor::SagaModelImage{1, 1, {255, 255, 255, 255}};
    };
    SagaEditor::UndoRedoStack journal;
    const auto placed = SagaEditor::PlaceSagaModel(workspace, journal, *catalog, *medal, decode);
    ASSERT_TRUE(placed.entityId) << placed.failure;
    const auto saved = Read(root / "Content/Models/mix.medal/model.asset.json");
    EXPECT_NE(saved.find(medal->models.front().sha256), std::string::npos);
    EXPECT_EQ(saved.find(medal->models.back().sha256), std::string::npos);
    journal.Undo();
    EXPECT_EQ(workspace.ActiveScene()->FindEntity(*placed.entityId), nullptr);
}

namespace
{
std::optional<SagaEditor::SagaModelImage> WhitePicture(const std::vector<std::uint8_t>&)
{
    return SagaEditor::SagaModelImage{4, 4, std::vector<std::uint8_t>(64, 255)};
}

const SagaEditor::SceneEntityReadModel* Named(const SagaEditor::SceneDocument& scene, std::string_view name)
{
    for (const auto& entity : scene.Entities())
        if (entity.name == name) return &entity;
    return nullptr;
}

std::string Component(const SagaEditor::SceneEntityReadModel& entity, std::string_view type)
{
    for (const auto& component : entity.components)
        if (component.type == type) return component.canonicalProperties;
    return {};
}
} // namespace

TEST_F(ProjectDrawingTest, KitPartsPutWhatTheyKeepOnTheGameScreen)
{
    const auto items = SagaEditor::SagaKitItems();
    const auto find = [&](std::string_view key) -> const SagaEditor::KitItem&
    {
        const auto item = std::find_if(items.begin(), items.end(), [key](const auto& part) { return part.key == key; });
        EXPECT_NE(item, items.end()) << key;
        return *item;
    };
    const auto& library = SagaEditor::KitLibraryParts();
    const auto lives = std::find_if(library.begin(), library.end(), [](const auto& part) { return part.key == "saga/lives"; });
    ASSERT_NE(lives, library.end());
    SagaEditor::UndoRedoStack journal;
    const auto coin = SagaEditor::PlaceKitItem(workspace, journal, find("saga/coin"), std::string("root"));
    ASSERT_TRUE(coin.entityId) << coin.failure;
    const auto* child = workspace.ActiveScene()->FindEntity(*coin.entityId);
    ASSERT_NE(child, nullptr);
    EXPECT_EQ(child->parentEntityId, std::optional<std::string>("root"));
    EXPECT_NE(coin.note.find("The game screen shows its coins."), std::string::npos) << coin.note;
    EXPECT_NE(coin.note.find("Screen object was added"), std::string::npos) << coin.note;
    const auto* screen = Named(*workspace.ActiveScene(), "Screen");
    ASSERT_NE(screen, nullptr);
    EXPECT_NE(Component(*screen, "BehaviorAttachment").find("behavior://project/game-screen"), std::string::npos);

    EXPECT_FALSE(screen->parentEntityId.has_value());
    const auto screenId = screen->entityId;
    journal.Undo();
    EXPECT_FALSE(workspace.ActiveScene()->FindEntity(*coin.entityId));
    EXPECT_FALSE(workspace.ActiveScene()->FindEntity(screenId));
    EXPECT_FALSE(journal.CanUndo());
    journal.Redo();
    ASSERT_TRUE(workspace.ActiveScene()->FindEntity(*coin.entityId));
    ASSERT_TRUE(workspace.ActiveScene()->FindEntity(screenId));

    // A second coin and the lives use the same Screen; each number shows once.
    ASSERT_TRUE(SagaEditor::PlaceKitItem(workspace, journal, find("saga/coin"), std::nullopt).entityId);
    const auto placed = SagaEditor::PlaceKitItem(workspace, journal, *lives, std::nullopt);
    ASSERT_TRUE(placed.entityId) << placed.failure;
    EXPECT_NE(placed.note.find("coins and lives"), std::string::npos) << placed.note;
    EXPECT_EQ(placed.note.find("Screen object was added"), std::string::npos) << placed.note;
    std::size_t screens = 0;
    for (const auto& entity : workspace.ActiveScene()->Entities())
        if (Component(entity, "BehaviorAttachment").find("game-screen") != std::string::npos) ++screens;
    EXPECT_EQ(screens, 1u);

    const auto script = Read(root / "Scripts/GameScreen.cs");
    EXPECT_NE(script.find("Screen.Text(\"saga.say\", Said);"), std::string::npos) << script;
    const auto coins = script.find("Screen.Number(\"coins\"");
    ASSERT_NE(coins, std::string::npos) << script;
    EXPECT_EQ(script.find("Screen.Number(\"coins\"", coins + 1), std::string::npos) << "once";
    EXPECT_GT(script.find("Screen.Number(\"lives\""), coins) << "in the order the parts came";

    const auto screenFile = Read(root / "Content/UI/runtime.ui.json");
    EXPECT_NE(screenFile.find("\"saga-say\""), std::string::npos) << screenFile;
    EXPECT_NE(screenFile.find("\"Coins: {value}\""), std::string::npos) << screenFile;
    EXPECT_NE(screenFile.find("\"Lives: {value}\""), std::string::npos) << screenFile;
    // The project file in the editor names the screen file, so a later save keeps it.
    EXPECT_NE(workspace.ProjectSource()->Text().find("Content/UI/runtime.ui.json"), std::string::npos);
}

TEST_F(ProjectDrawingTest, InATwoDimensionalSceneAKitPartWearsItsPicture)
{
    const auto catalog = SagaEditor::LoadSagaAssetCatalog(fs::path(SAGA_SOURCE_ROOT) /
        "Engine/Content/Editor/SagaAssets");
    ASSERT_TRUE(catalog);
    ASSERT_TRUE(workspace.ActiveScene()->SetDimension(SagaEditor::SceneDimension::TwoD));
    const auto items = SagaEditor::SagaKitItems();
    const auto coin = std::find_if(items.begin(), items.end(), [](const auto& part) { return part.key == "saga/coin"; });
    ASSERT_NE(coin, items.end());
    std::string note;
    const auto dressed = SagaEditor::KitItemInScene(workspace, *coin, &*catalog, WhitePicture, &note);
    EXPECT_TRUE(note.empty()) << note;
    ASSERT_EQ(dressed.models.size(), 1u);
    EXPECT_EQ(dressed.models.front().id.rfind("saga.coin.sprite-", 0), 0u) << dressed.models.front().id;
    EXPECT_EQ(dressed.models.front().assetJson.find("LicenseRef-Unspecified"), std::string::npos)
        << "the picture keeps its license";
    SagaEditor::UndoRedoStack journal;
    const auto placed = SagaEditor::PlaceKitItem(workspace, journal, dressed, std::nullopt);
    ASSERT_TRUE(placed.entityId) << placed.failure;
    const auto* entity = workspace.ActiveScene()->FindEntity(*placed.entityId);
    ASSERT_NE(entity, nullptr);
    EXPECT_NE(Component(*entity, "Sprite").find(dressed.models.front().id), std::string::npos);
    EXPECT_TRUE(Component(*entity, "MeshRenderer").empty()) << "a picture, not a block";
    EXPECT_NE(Component(*entity, "BehaviorAttachment").find("collectible-coin"), std::string::npos)
        << "it keeps its behavior";
    ASSERT_TRUE(entity->transform);
    EXPECT_DOUBLE_EQ(entity->transform->scale[0], entity->transform->scale[1]) << "the picture keeps its shape";
    // A part with no picture of its own keeps its block.
    const auto spikes = SagaEditor::KitLibraryParts();
    const auto block = std::find_if(spikes.begin(), spikes.end(), [](const auto& part) { return part.look.empty() &&
        part.objects.front().componentsJson.find("MeshRenderer") != std::string::npos; });
    ASSERT_NE(block, spikes.end());
    EXPECT_EQ(SagaEditor::KitItemInScene(workspace, *block, &*catalog, WhitePicture).objects.front().componentsJson,
              block->objects.front().componentsJson);
}

TEST_F(ProjectDrawingTest, ANewThreeDimensionalProjectStartsWithTheSagoxModelSaved)
{
    const auto catalog = SagaEditor::LoadSagaAssetCatalog(fs::path(SAGA_SOURCE_ROOT) /
        "Engine/Content/Editor/SagaAssets");
    ASSERT_TRUE(catalog);
    const auto problem = SagaEditor::AddStarterCharacter(workspace, *catalog, WhitePicture);
    ASSERT_TRUE(problem.empty()) << problem;
    const auto* sagox = Named(*workspace.ActiveScene(), "Sagox");
    ASSERT_NE(sagox, nullptr);
    EXPECT_NE(Component(*sagox, "MeshRenderer").find("saga.sagox.mesh"), std::string::npos);
    ASSERT_TRUE(sagox->transform);
    EXPECT_DOUBLE_EQ(sagox->transform->position[2], -2.0) << "behind the player start";
    EXPECT_TRUE(fs::is_regular_file(root / "Content/Models/saga.sagox/model.asset.json"));
    // Saved at once, and the new project has nothing to undo.
    EXPECT_FALSE(workspace.HasDirtyDocuments());
    EXPECT_NE(Read(root / "Scenes/Main.sagascene").find("Sagox"), std::string::npos);
}

TEST_F(ProjectDrawingTest, ANewTwoDimensionalProjectStartsWithTheSagoxPictureAsASprite)
{
    const auto catalog = SagaEditor::LoadSagaAssetCatalog(fs::path(SAGA_SOURCE_ROOT) /
        "Engine/Content/Editor/SagaAssets");
    ASSERT_TRUE(catalog);
    ASSERT_TRUE(workspace.ActiveScene()->SetDimension(SagaEditor::SceneDimension::TwoD));
    const auto problem = SagaEditor::AddStarterCharacter(workspace, *catalog, WhitePicture);
    ASSERT_TRUE(problem.empty()) << problem;
    const auto* sagox = Named(*workspace.ActiveScene(), "Sagox");
    ASSERT_NE(sagox, nullptr);
    EXPECT_NE(Component(*sagox, "Sprite").find("saga.sagox.sprite"), std::string::npos);
    EXPECT_TRUE(Component(*sagox, "MeshRenderer").empty()) << "a 2D scene shows the picture, not the model";
    const auto sprite = Read(root / "Content/Models/saga.sagox.sprite/model.asset.json");
    EXPECT_NE(sprite.find("CC-BY-4.0"), std::string::npos) << "the picture keeps its license";
    EXPECT_NE(sprite.find("Saga/Images/saga.sagox.png"), std::string::npos);
    EXPECT_FALSE(fs::exists(root / "Content/Models/saga.sagox/model.asset.json"));
    EXPECT_FALSE(workspace.HasDirtyDocuments());
}

TEST_F(ProjectDrawingTest, LocalModelCanBeReusedAfterReopeningWithoutTheOriginal)
{
    const auto fileToImport = root / "Bridge.obj";
    Write(fileToImport, "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n");
    std::string problem;
    const auto part = SagaEditor::ImportLocalModelPart(fileToImport, nullptr, problem);
    ASSERT_TRUE(part) << problem;
    const auto modelId = part->models.front().id;
    const auto relative = fs::path("Content/Models") / modelId / "model.asset.json";
    SagaEditor::UndoRedoStack journal;
    const auto placed = SagaEditor::PlaceKitItem(workspace, journal, *part, std::nullopt);
    ASSERT_TRUE(placed.entityId) << placed.failure;
    ASSERT_TRUE(workspace.SaveAll());
    ASSERT_TRUE(fs::remove(fileToImport));
    const auto manifest = Read(root / "Project.sagaproj");
    EXPECT_NE(manifest.find(relative.generic_string()), std::string::npos);
    EXPECT_EQ(Read(root / relative), part->models.front().assetJson);
    client->result.project.sources.push_back({"asset", modelId, "static-model", relative, root / relative});
    SagaEditor::EditorDocumentWorkspace reopened(client);
    ASSERT_TRUE(reopened.OpenProject(root));
    ASSERT_TRUE(reopened.ActiveScene()->FindEntity(*placed.entityId));
    SagaEditor::UndoRedoStack edits;
    const auto copy = SagaEditor::PlaceImportedModel(reopened, edits, modelId, "Bridge");
    ASSERT_TRUE(copy.entityId) << copy.failure;
    EXPECT_NE(copy.entityId, placed.entityId);
    EXPECT_EQ(Read(root / "Project.sagaproj"), manifest);
    edits.Undo();
    EXPECT_FALSE(reopened.ActiveScene()->FindEntity(*copy.entityId));
    edits.Redo();
    EXPECT_TRUE(reopened.ActiveScene()->FindEntity(*copy.entityId));
    ASSERT_TRUE(reopened.ActiveScene()->SetDimension(SagaEditor::SceneDimension::TwoD));
    EXPECT_FALSE(SagaEditor::PlaceImportedModel(reopened, edits, modelId, "Bridge").entityId);
    ASSERT_TRUE(reopened.ActiveScene()->SetDimension(SagaEditor::SceneDimension::ThreeD));
    Write(root / relative, "{}");
    EXPECT_FALSE(SagaEditor::PlaceImportedModel(reopened, edits, modelId, "Bridge").entityId);
    EXPECT_EQ(Read(root / relative), "{}");
}

TEST_F(ProjectDrawingTest, SharedPartsMustDeclareBothHalvesOfAnImportedAppearance)
{
    const auto file = root / "Orphan.sagapart";
    for (const auto* format : {"glb.", "obj."})
        for (const auto* field : {"meshAssetId", "materialAssetId"})
        {
            const auto ref = std::string(format) + "0123456789abcdef0123456789abcdef" +
                (std::string_view(field) == "meshAssetId" ? ".mesh" : ".material");
            Write(file, std::string(R"({"format":"saga-part","schemaVersion":1,"item":{"objects":[{"components":[)") +
                R"({"type":"MeshRenderer",")" + field + R"(":")" + ref + R"("}]}]}})");
            const auto problem = SagaEditor::ImportPartFile(file, root / "Shared");
            EXPECT_NE(problem.find("needs a source"), std::string::npos) << problem;
            EXPECT_FALSE(fs::exists(root / "Shared"));
        }
}

TEST_F(ProjectDrawingTest, EditingOneChildKeepsTheOtherCopyAndItsParentThroughUndoAndReopen)
{
    auto* scene = workspace.ActiveScene();
    ASSERT_TRUE(scene->AddComponent("root", R"({"type":"ScriptBehavior","behaviorTypeId":"Interact",
        "authoringSource":"Scripts/Door.cs","instanceConfiguration":{},"requiredCapabilities":[]})"));
    const std::string components = R"([{"type":"Transform","position":[0,1,0],"rotation":[0,0,0,1],"scale":[1,1,1]},
        {"type":"MeshRenderer","meshAssetId":"drawing.star.mesh","materialAssetId":"drawing.star.material"}])";
    const auto door = scene->CreateEntity("DoorMesh", "root", components);
    const auto other = scene->CreateEntity("Other", "root", components);
    ASSERT_TRUE(door && other);
    const auto parent = scene->FindEntity("root")->components.back().canonicalProperties;
    const auto unchanged = scene->FindEntity(*other)->components.back().canonicalProperties;
    const auto targets = SagaEditor::DrawingTargets(workspace, "root");
    ASSERT_EQ(targets.size(), 2u);
    const auto target = std::find_if(targets.begin(), targets.end(),
        [&](const auto& t) { return t.entityId == *door; });
    ASSERT_NE(target, targets.end());
    EXPECT_EQ(target->modelId, id);
    const auto manifest = Read(root / "Project.sagaproj");
    auto copy = source;
    copy.replace(copy.find(id), id.size(), "drawing.door");
    copy.replace(copy.find("[1,0,0,1]"), 9, "[0,1,0,1]");
    SagaEditor::UndoRedoStack journal;
    const auto result = ApplyDrawingAppearance(workspace, journal, *target, "drawing.door", copy, source);
    ASSERT_TRUE(result.empty()) << result;
    const auto check = [&](const SagaEditor::SceneDocument& doc, const std::string& model)
    {
        EXPECT_EQ(doc.FindEntity("root")->components.back().canonicalProperties, parent);
        EXPECT_EQ(doc.FindEntity(*other)->components.back().canonicalProperties, unchanged);
        const auto* changed = doc.FindEntity(*door);
        EXPECT_EQ(changed->parentEntityId, "root");
        EXPECT_NE(changed->components.back().canonicalProperties.find(model + ".material"), std::string::npos);
        EXPECT_NE(changed->components.back().canonicalProperties.find(model + ".mesh"), std::string::npos);
        EXPECT_EQ(Read(file), source);
    };
    check(*scene, "drawing.door");
    const auto newFile = root / "Content/Models/drawing.door/model.asset.json";
    EXPECT_EQ(Read(newFile), copy);
    Write(file, source + "\n");
    journal.Undo();
    EXPECT_TRUE(journal.CanUndo());
    EXPECT_FALSE(journal.CanRedo());
    EXPECT_EQ(Read(newFile), copy);
    Write(file, source);
    journal.Undo();
    check(*scene, id);
    EXPECT_FALSE(journal.CanUndo());
    EXPECT_FALSE(fs::exists(newFile));
    EXPECT_EQ(Read(root / "Project.sagaproj"), manifest);

    // A foreign file appearing in the meantime cannot be replaced or consume Redo.
    Write(newFile, "other artist");
    journal.Redo();
    EXPECT_TRUE(journal.CanRedo());
    EXPECT_EQ(Read(newFile), "other artist");
    check(*scene, id);
    fs::remove(newFile);
    fs::remove(newFile.parent_path());
    journal.Redo();
    check(*scene, "drawing.door");
    ASSERT_EQ(scene->Save(), SagaEditor::DocumentSaveStatus::Saved);
    journal.Undo();
    check(*scene, id);
    EXPECT_EQ(Read(newFile), copy) << "The saved scene still needs its model.";
    journal.Redo();
    check(*scene, "drawing.door");
    SagaEditor::EditorDocumentWorkspace reopened(client);
    ASSERT_TRUE(reopened.OpenProject(root));
    check(*reopened.ActiveScene(), "drawing.door");
    ASSERT_TRUE(reopened.OpenDrawing("drawing.door"));
    EXPECT_EQ(reopened.OpenDrawing("drawing.door")->source, copy);
}

TEST_F(ProjectDrawingTest, SceneChangeDuringRegistrationRollsBackOnlyThePendingCopy)
{
    auto* scene = workspace.ActiveScene();
    ASSERT_TRUE(scene->SetAppearance("root", id + ".mesh", id + ".material"));
    const auto target = SagaEditor::DrawingTargets(workspace, "root").at(0);
    const auto original = Read(root / "Project.sagaproj");
    auto draft = source;
    draft.replace(draft.find(id), id.size(), "drawing.temp");
    SagaEditor::UndoRedoStack journal;
    bool interrupted = false;
    const auto token = workspace.SubscribeChanges([&]
    {
        if (interrupted || !workspace.OpenDrawing("drawing.temp")) return;
        interrupted = true;
        EXPECT_TRUE(scene->RenameEntity("root", "Concurrent edit"));
    });
    const auto error = ApplyDrawingAppearance(workspace, journal, target, "drawing.temp", draft, source);
    workspace.UnsubscribeChanges(token);
    EXPECT_TRUE(interrupted);
    EXPECT_FALSE(error.empty());
    EXPECT_FALSE(journal.CanUndo());
    EXPECT_FALSE(fs::exists(root / "Content/Models/drawing.temp"));
    EXPECT_EQ(Read(root / "Project.sagaproj"), original);
    EXPECT_EQ(scene->FindEntity("root")->name, "Concurrent edit");
    EXPECT_EQ(SagaEditor::DrawingTargets(workspace, "root").front().modelId, id);
}

TEST_F(ProjectDrawingTest, ApplyingAnExistingDrawingNeverDeletesTheKitSource)
{
    auto* scene = workspace.ActiveScene();
    ASSERT_TRUE(scene->SetAppearance("root", "saga.primitive.cube.mesh", "saga.primitive.cube.material"));
    const auto target = SagaEditor::DrawingTargets(workspace, "root").at(0);
    SagaEditor::UndoRedoStack journal;
    ASSERT_TRUE(ApplyDrawingAppearance(workspace, journal, target, id, {}, source).empty());
    journal.Undo();
    EXPECT_EQ(Read(file), source);
    EXPECT_EQ(SagaEditor::DrawingTargets(workspace, "root").front().modelId, "saga.primitive.cube");
    journal.Redo();
    EXPECT_EQ(SagaEditor::DrawingTargets(workspace, "root").front().modelId, id);
}

TEST_F(ProjectDrawingTest, StaleAppearanceOrExternalChangeLeavesNoDraftOrUndoStep)
{
    auto* scene = workspace.ActiveScene();
    ASSERT_TRUE(scene->SetAppearance("root", id + ".mesh", id + ".material"));
    const auto targets = SagaEditor::DrawingTargets(workspace, "root");
    ASSERT_EQ(targets.size(), 1u);
    const auto original = Read(root / "Project.sagaproj");
    auto draft = source;
    draft.replace(draft.find(id), id.size(), "drawing.next");
    SagaEditor::UndoRedoStack journal;
    Write(file, source + "\n");
    EXPECT_FALSE(ApplyDrawingAppearance(workspace, journal, targets.front(), "drawing.next", draft, source).empty());
    Write(file, source);
    ASSERT_TRUE(scene->RenameEntity("root", "Updated"));
    EXPECT_FALSE(ApplyDrawingAppearance(workspace, journal, targets.front(), "drawing.next", draft, source).empty());
    EXPECT_FALSE(fs::exists(root / "Content/Models/drawing.next"));
    EXPECT_FALSE(journal.CanUndo());
    EXPECT_EQ(Read(root / "Project.sagaproj"), original);
    EXPECT_EQ(SagaEditor::DrawingTargets(workspace, "root").front().modelId, id);
}

TEST_F(ProjectDrawingTest, ReopenAndEditPreservesRegistrationAndRejectsStaleWrites)
{
    const auto manifest = Read(root / "Project.sagaproj");
    client->result.project.sources.push_back({"asset", id, "static-model", "Content/Models/drawing.star/model.asset.json", file});
    SagaEditor::EditorDocumentWorkspace reopened(client);
    ASSERT_TRUE(reopened.OpenProject(root));
    const auto loaded = reopened.OpenDrawing(id);
    ASSERT_TRUE(loaded);
    EXPECT_EQ(loaded->source, source);
    EXPECT_FALSE(loaded->copyOnly);
    EXPECT_FALSE(reopened.OpenDrawing("drawing.../outside"));
    EXPECT_FALSE(reopened.SaveDrawing(id, {}, source).empty());
    EXPECT_FALSE(reopened.SaveDrawing("drawing.other", {}, source).empty());
    auto green = source;
    green.replace(green.find("[1,0,0,1]"), 9, "[0,1,0,1]");
    EXPECT_TRUE(reopened.SaveDrawing(id, source, green).empty());
    EXPECT_EQ(Read(file), green);
    EXPECT_EQ(Read(root / "Project.sagaproj"), manifest);
    Write(file, source + "\n");
    EXPECT_FALSE(reopened.SaveDrawing(id, green, source).empty());
    EXPECT_EQ(Read(file), source + "\n");
    Write(file, "broken");
    EXPECT_FALSE(reopened.OpenDrawing(id));
    EXPECT_FALSE(reopened.SaveDrawing(id, source, green).empty());
    EXPECT_EQ(Read(file), "broken");
}

TEST_F(ProjectDrawingTest, ExternalProfileBecomesAnEditableLocalCopyAndKeepsAttribution)
{
    auto original = source;
    original.replace(original.find(id), id.size(), "arrow.solid");
    original.replace(original.find("Saga Studio drawing"), 19, "Sign example");
    ASSERT_TRUE(workspace.RegisterStaticModel("arrow.solid", original).empty());
    const auto imported = workspace.OpenDrawing("arrow.solid");
    ASSERT_TRUE(imported);
    EXPECT_TRUE(imported->copyOnly);
    EXPECT_FALSE(workspace.SaveDrawing("arrow.solid", original, original).empty());
    auto copy = original;
    copy.replace(copy.find("arrow.solid"), 11, "drawing.my-arrow");
    ASSERT_TRUE(workspace.SaveDrawing("drawing.my-arrow", {}, copy).empty());
    const auto saved = workspace.OpenDrawing("drawing.my-arrow");
    ASSERT_TRUE(saved);
    EXPECT_FALSE(saved->copyOnly);
    EXPECT_NE(saved->source.find("Sign example"), std::string::npos);
    EXPECT_NE(saved->source.find("LicenseRef-Project"), std::string::npos);
    EXPECT_NE(saved->source.find("Project author"), std::string::npos);
    EXPECT_TRUE(workspace.SaveDrawing("drawing.my-arrow", saved->source, saved->source + "\n").empty());
    EXPECT_EQ(Read(root / "Content/Models/arrow.solid/model.asset.json"), original);
}

TEST_F(ProjectDrawingTest, AssemblyIsOneGroupAndKeepsItsSourcesAndIdentitiesAcrossUndoAndReopen)
{
    using namespace SagaEditor;
    UndoRedoStack journal;
    auto draft = OpenDrawingAssembly(workspace);
    ASSERT_TRUE(draft);
    draft->name = "Sign";
    draft->sources[id] = source;
    draft->parts = {{"Body", id, {}, {}}, {"Cap", id, {}, {}}};
    draft->parts[1].transform.position = {0, 3, 0};
    const auto before = workspace.ActiveScene()->Entities().size();
    const auto placed = ApplyDrawingAssembly(workspace, journal, *draft, KitPlacementAt{{7, 1, 2}});
    ASSERT_TRUE(placed.entityId) << placed.failure;
    const auto& group = *placed.entityId;
    const auto* scene = workspace.ActiveScene();
    ASSERT_EQ(scene->Entities().size(), before + 3);
    ASSERT_TRUE(scene->FindEntity(group)->transform);
    EXPECT_EQ(scene->FindEntity(group)->transform->position[0], 7);
    const auto original = OpenDrawingAssembly(workspace, group);
    ASSERT_TRUE(original);
    ASSERT_EQ(original->parts.size(), 2u);
    EXPECT_EQ(original->sources.size(), 1u);
    EXPECT_EQ(original->parts[1].transform.position[1], 3);
    EXPECT_TRUE(workspace.OpenDrawing(id)->copyOnly);
    journal.Undo();
    EXPECT_EQ(scene->Entities().size(), before);
    EXPECT_FALSE(journal.CanUndo());
    journal.Redo();
    auto edit = OpenDrawingAssembly(workspace, group);
    ASSERT_TRUE(edit);
    const auto& body = edit->parts[0].entityId;
    const auto& cap = edit->parts[1].entityId;
    EXPECT_EQ(body, original->parts[0].entityId);
    edit->parts[0].transform.scale[1] = 2;
    edit->parts[1].transform.position[1] = 6;
    ASSERT_EQ(ApplyDrawingAssembly(workspace, journal, *edit).entityId, group);
    EXPECT_EQ(scene->FindEntity(body)->transform->scale[1], 2);
    EXPECT_EQ(scene->FindEntity(cap)->transform->position[1], 6);
    journal.Undo();
    EXPECT_EQ(scene->FindEntity(body)->transform->scale[1], 1);
    EXPECT_EQ(scene->FindEntity(cap)->transform->position[1], 3);
    journal.Redo();
    ASSERT_TRUE(workspace.SaveAll());
    EditorDocumentWorkspace reopened(client);
    ASSERT_TRUE(reopened.OpenProject(root));
    auto loaded = OpenDrawingAssembly(reopened, group);
    ASSERT_TRUE(loaded);
    EXPECT_EQ(loaded->parts[0].entityId, body);
    EXPECT_EQ(loaded->parts[1].entityId, cap);
    EXPECT_EQ(loaded->parts[1].transform.position[1], 6);
    EXPECT_EQ(loaded->parts[0].transform.scale[1], 2);
    EXPECT_EQ(Read(file), source);
}

TEST_F(ProjectDrawingTest, CanvasLayersPublishOnlyUsedDrawingsAndReorderWithoutReplacingChildren)
{
    using namespace SagaEditor;
    auto* scene = workspace.ActiveScene();
    EXPECT_FALSE(OpenDrawingLayers(workspace));
    ASSERT_TRUE(scene->SetDimension(SceneDimension::TwoD));
    auto draft = OpenDrawingLayers(workspace);
    ASSERT_TRUE(draft && draft->layers);
    UndoRedoStack journal;
    draft->sources[id] = source;
    const std::string eye = "drawing.eye";
    const std::string unused = "drawing.unused";
    for (const auto& key : {eye, unused})
    {
        auto bytes = source;
        bytes.replace(bytes.find(id), id.size(), key);
        draft->sources[key] = bytes;
        draft->pendingDrawings.insert(key);
    }
    draft->parts = {{"Eye", eye, {}, {}}, {"Face", id, {}, {}}, {"Tail", id, {}, {}}};
    draft->parts.front().transform.position[0] = 0.75;
    draft->SpaceNewLayers();
    EXPECT_FALSE(workspace.OpenDrawing(eye));
    EXPECT_EQ(draft->parts.back().transform.position[2], 0);
    const auto count = scene->Entities().size();
    const auto placed = ApplyDrawingAssembly(workspace, journal, *draft, KitPlacementAt{{4, 2, 0}, 0, true});
    ASSERT_TRUE(placed.entityId) << placed.failure;
    const auto group = *placed.entityId;
    EXPECT_EQ(scene->Entities().size(), count + 4);
    ASSERT_TRUE(workspace.OpenDrawing(eye));
    EXPECT_FALSE(workspace.OpenDrawing(unused));
    EXPECT_FALSE(fs::exists(root / "Content/Models/drawing.unused"));
    journal.Undo();
    EXPECT_EQ(scene->Entities().size(), count);
    EXPECT_TRUE(workspace.OpenDrawing(eye));
    journal.Redo();
    auto edit = OpenDrawingLayers(workspace, group);
    ASSERT_TRUE(edit);
    ASSERT_EQ(edit->parts.size(), 3u);
    const auto front = edit->parts[0].entityId;
    const auto middle = edit->parts[1].entityId;
    const auto rear = edit->parts[2].entityId;
    EXPECT_FALSE(edit->MoveLayer(0, 3));
    ASSERT_TRUE(edit->MoveLayer(0, 2));
    EXPECT_EQ(edit->parts[0].entityId, middle);
    EXPECT_EQ(edit->parts[1].entityId, rear);
    EXPECT_EQ(edit->parts[2].entityId, front);
    EXPECT_EQ(edit->parts[2].modelId, eye);
    EXPECT_DOUBLE_EQ(edit->parts[2].transform.position[0], 0.75);
    const auto updated = ApplyDrawingAssembly(workspace, journal, *edit);
    ASSERT_EQ(updated.entityId, group) << updated.failure;
    EXPECT_DOUBLE_EQ(scene->FindEntity(front)->transform->position[2], 0);
    journal.Undo();
    EXPECT_DOUBLE_EQ(scene->FindEntity(front)->transform->position[2], 0.02);
    EXPECT_DOUBLE_EQ(scene->FindEntity(middle)->transform->position[2], 0.01);
    journal.Redo();
    ASSERT_TRUE(workspace.SaveAll());
    EditorDocumentWorkspace reopened(client);
    ASSERT_TRUE(reopened.OpenProject(root));
    const auto loaded = OpenDrawingLayers(reopened, group);
    ASSERT_TRUE(loaded);
    ASSERT_EQ(loaded->parts.size(), 3u);
    EXPECT_EQ(loaded->parts.front().entityId, middle);
    EXPECT_EQ(loaded->parts.back().entityId, front);
    EXPECT_DOUBLE_EQ(loaded->parts.back().transform.position[0], 0.75);
    EXPECT_EQ(loaded->sources.at(eye), draft->sources.at(eye));
    EXPECT_EQ(Read(file), source);
}

TEST_F(ProjectDrawingTest, CanvasLayersRejectSolidsStaleSourcesAndAmbiguousDepth)
{
    using namespace SagaEditor;
    UndoRedoStack journal;
    auto* scene = workspace.ActiveScene();
    ASSERT_TRUE(scene->SetDimension(SceneDimension::TwoD));
    auto draft = OpenDrawingLayers(workspace);
    ASSERT_TRUE(draft);
    auto solid = source;
    solid.insert(solid.find("\"layerId\""), "\"thickness\":0.2,");
    EXPECT_FALSE(IsFlatDrawing(id, solid));
    EXPECT_FALSE(IsFlatDrawing(id, "{}"));
    EXPECT_FALSE(IsFlatDrawing("drawing.other", source));
    draft->parts = {{"A", id, {}, {}}, {"B", id, {}, {}}};
    draft->sources[id] = source;
    const auto count = scene->Entities().size();
    EXPECT_FALSE(ApplyDrawingAssembly(workspace, journal, *draft).entityId);
    draft->SpaceNewLayers();
    draft->pendingDrawings.insert(id);
    EXPECT_FALSE(ApplyDrawingAssembly(workspace, journal, *draft).entityId);
    draft->pendingDrawings.clear();
    draft->parts[1].transform.rotation = EulerDegreesToRotation({45, 0, 0});
    EXPECT_FALSE(ApplyDrawingAssembly(workspace, journal, *draft).entityId);
    draft->parts[1].transform.rotation = {0, 0, 0, 1};
    Write(file, source + "\n");
    EXPECT_FALSE(ApplyDrawingAssembly(workspace, journal, *draft).entityId);
    EXPECT_FALSE(journal.CanUndo());
    EXPECT_EQ(scene->Entities().size(), count);
    Write(file, source);
    const auto placed = ApplyDrawingAssembly(workspace, journal, *draft);
    ASSERT_TRUE(placed.entityId);
    auto edit = OpenDrawingLayers(workspace, *placed.entityId);
    ASSERT_TRUE(edit);
    edit->parts[0].entityId = edit->parts[1].entityId;
    EXPECT_FALSE(ApplyDrawingAssembly(workspace, journal, *edit).entityId);
    EXPECT_EQ(Read(file), source);
}

TEST_F(ProjectDrawingTest, AssemblyRejectsChangedFilesStaleDraftsAndHiddenDescendants)
{
    using namespace SagaEditor;
    UndoRedoStack journal;
    auto draft = OpenDrawingAssembly(workspace);
    ASSERT_TRUE(draft);
    draft->sources[id] = source;
    EXPECT_FALSE(ApplyDrawingAssembly(workspace, journal, *draft).entityId);
    draft->parts = {{"First", id, {}, {}}};
    const auto single = ApplyDrawingAssembly(workspace, journal, *draft);
    ASSERT_TRUE(single.entityId) << single.failure;
    ASSERT_TRUE(OpenDrawingAssembly(workspace, *single.entityId));
    journal.Undo();
    draft->generation = workspace.Generation();
    draft->parts.push_back({"Second", id, {}, {}});
    Write(file, source + "\n");
    EXPECT_FALSE(ApplyDrawingAssembly(workspace, journal, *draft).entityId);
    EXPECT_FALSE(journal.CanUndo());
    Write(file, source);
    const auto placed = ApplyDrawingAssembly(workspace, journal, *draft);
    ASSERT_TRUE(placed.entityId) << placed.failure;
    EXPECT_FALSE(ApplyDrawingAssembly(workspace, journal, *draft).entityId);
    auto scene = workspace.ActiveScene();
    auto edit = OpenDrawingAssembly(workspace, *placed.entityId);
    ASSERT_TRUE(edit);
    edit->parts[1].entityId = edit->parts[0].entityId;
    EXPECT_FALSE(ApplyDrawingAssembly(workspace, journal, *edit).entityId);
    ASSERT_TRUE(scene->CreateEntity("Hidden", edit->parts[0].entityId, "[]"));
    EXPECT_FALSE(OpenDrawingAssembly(workspace, *placed.entityId));
    ASSERT_TRUE(scene->SetDimension(SceneDimension::TwoD));
    EXPECT_FALSE(OpenDrawingAssembly(workspace));
    EXPECT_FALSE(OpenDrawingAssembly(workspace, *placed.entityId));
}

TEST_F(ProjectDrawingTest, PlacementIsOneUndoStepAndUsedSourceRequiresACopy)
{
    SagaEditor::UndoRedoStack journal;
    EXPECT_FALSE(SagaEditor::PlaceKitDrawing(workspace, journal, "drawing.missing").entityId);
    const auto placed = SagaEditor::PlaceKitDrawing(workspace, journal, id,
        SagaEditor::KitPlacementAt{{1, 2, 0}, 0.0f, true});
    ASSERT_TRUE(placed.entityId) << placed.failure;
    const auto* object = workspace.ActiveScene()->FindEntity(*placed.entityId);
    ASSERT_NE(object, nullptr);
    ASSERT_EQ(object->components.size(), 2u);
    EXPECT_NE(object->components[1].canonicalProperties.find("drawing.star.mesh"), std::string::npos);
    EXPECT_NE(object->components[1].canonicalProperties.find("drawing.star.material"), std::string::npos);
    auto loaded = workspace.OpenDrawing(id);
    ASSERT_TRUE(loaded);
    EXPECT_TRUE(loaded->copyOnly);
    EXPECT_FALSE(workspace.SaveDrawing(id, source, source + "\n").empty());
    auto copy = source;
    copy.replace(copy.find(id), id.size(), "drawing.copy");
    EXPECT_TRUE(workspace.SaveDrawing("drawing.copy", {}, copy).empty());
    EXPECT_EQ(Read(file), source);
    journal.Undo();
    EXPECT_FALSE(journal.CanUndo());
    EXPECT_EQ(workspace.ActiveScene()->FindEntity(*placed.entityId), nullptr);
    loaded = workspace.OpenDrawing(id);
    ASSERT_TRUE(loaded);
    EXPECT_FALSE(loaded->copyOnly);
    EXPECT_TRUE(workspace.OpenDrawing("drawing.copy"));
    journal.Redo();
    EXPECT_NE(workspace.ActiveScene()->FindEntity(*placed.entityId), nullptr);
}
} // namespace

TEST(EditorDocumentWorkspaceTests, ImportedModelIdsRequireAKnownPrefixAnd32LowercaseHexDigits)
{
    using SagaEditor::EditorDocumentWorkspace;
    const std::string digest = "697b00ab13410c52a542d2e9c63711fc";
    EXPECT_TRUE(EditorDocumentWorkspace::IsImportedModelId("glb." + digest));
    EXPECT_TRUE(EditorDocumentWorkspace::IsImportedModelId("obj." + digest));
    for (const auto* prefix : {"fbx.", "png.", "zip.", "GLB.", "obj/", ""})
        EXPECT_FALSE(EditorDocumentWorkspace::IsImportedModelId(prefix + digest));
    EXPECT_FALSE(EditorDocumentWorkspace::IsImportedModelId("glb." + digest.substr(1)));
    EXPECT_FALSE(EditorDocumentWorkspace::IsImportedModelId("obj." + digest + "0"));
    EXPECT_FALSE(EditorDocumentWorkspace::IsImportedModelId("obj.A" + digest.substr(1)));
    EXPECT_FALSE(EditorDocumentWorkspace::IsImportedModelId("glb.g" + digest.substr(1)));
}

TEST(EditorDocumentWorkspaceTests, ModelRegistrationProtectsProjectSourcesAndRejectsCollisions)
{
    const auto root = FixtureRoot();
    auto client = std::make_shared<FakeProjectClient>();
    client->result = ProjectResult(root);
    SagaEditor::EditorDocumentWorkspace workspace(client);
    const auto project = root / "Project.sagaproj";
    const auto folder = root / "Content" / "Models";
    const auto original = R"({"scenes":[{"id":"main","kind":"scene","path":"Scenes/Main.sagascene"}]})";
    Write(project, original);
    ASSERT_TRUE(workspace.OpenProject(root));
    const auto before = workspace.SourceListing().size();
    EXPECT_FALSE(workspace.RegisterStaticModel("../outside", "{}").empty());
    EXPECT_FALSE(workspace.RegisterStaticModel("main", "{}").empty());
    EXPECT_FALSE(fs::exists(folder));
    ASSERT_TRUE(workspace.ProjectSource()->ReplaceText("{\"draft\":true}"));
    EXPECT_FALSE(workspace.RegisterStaticModel("saga.test", "{}").empty());
    EXPECT_TRUE(workspace.ProjectSource()->Snapshot().dirty);
    ASSERT_TRUE(workspace.ProjectSource()->Reload());
    Write(folder / "saga.test" / "model.asset.json", "mine");
    EXPECT_FALSE(workspace.RegisterStaticModel("saga.test", "{}").empty());
    EXPECT_EQ(Read(folder / "saga.test" / "model.asset.json"), "mine");
    EXPECT_EQ(Read(project), original);
    EXPECT_EQ(workspace.SourceListing().size(), before);

    ASSERT_TRUE(workspace.RegisterStaticModel("saga.other", "{}").empty());
    const auto registered = Read(project);
    ASSERT_TRUE(workspace.RegisterStaticModel("saga.other", "{}").empty());
    EXPECT_FALSE(workspace.RegisterStaticModel("saga.other", "different").empty());
    EXPECT_EQ(Read(project), registered);
    EXPECT_EQ(workspace.SourceListing().size(), before + 1);
    EXPECT_EQ(Read(folder / "saga.other" / "model.asset.json"), "{}");
    fs::remove_all(root);
}

namespace
{
std::string WithModelId(std::string source, const std::string& id)
{
    source.replace(source.find("drawing.star"), std::string("drawing.star").size(), id);
    return source;
}

TEST_F(ProjectDrawingTest, CanvasDropChangesOnlyTheVisibleDoorAndKeepsTheOtherSign)
{
    using namespace SagaEditor;
    auto* scene = workspace.ActiveScene();
    ASSERT_TRUE(scene->AddComponent("root", R"({"type":"ScriptBehavior","behaviorTypeId":"Interact",
        "authoringSource":"Scripts/Door.cs","instanceConfiguration":{},"requiredCapabilities":[]})"));
    const auto door = scene->CreateEntity("DoorMesh", "root", R"([
        {"type":"Transform","position":[0,1,0],"rotation":[0,0,0,1],"scale":[1,2,1]},
        {"type":"MeshRenderer","meshAssetId":"drawing.star.mesh","materialAssetId":"drawing.star.material"}])");
    ASSERT_TRUE(door);
    UndoRedoStack initial;
    const auto sign = PlaceKitDrawing(workspace, initial, id, KitPlacementAt{{5, 2, 0}});
    ASSERT_TRUE(sign.entityId);
    const auto kit = root / "Kit";
    ASSERT_TRUE(SaveToBackpack(workspace, *sign.entityId, "Sign", kit).empty());
    const auto saved = LoadBackpack(kit);
    ASSERT_EQ(saved.size(), 1u);
    const auto controller = scene->FindEntity("root")->components.back().canonicalProperties;
    const auto count = scene->Entities().size();
    const auto check = [&](const EditorDocumentWorkspace& project, const std::string& expected)
    {
        const auto* open = project.ActiveScene();
        ASSERT_TRUE(open);
        EXPECT_EQ(open->Entities().size(), count);
        const auto* parent = open->FindEntity("root");
        ASSERT_TRUE(parent);
        ASSERT_EQ(parent->components.size(), 2u);
        EXPECT_EQ(parent->components.back().canonicalProperties, controller);
        const auto targets = DrawingTargets(project, "root");
        ASSERT_EQ(targets.size(), 1u);
        EXPECT_EQ(targets.front().entityId, *door);
        EXPECT_EQ(targets.front().modelId, expected);
        const auto* child = open->FindEntity(*door);
        ASSERT_TRUE(child && child->transform);
        EXPECT_EQ(child->parentEntityId, "root");
        EXPECT_EQ(child->transform->position[1], 1);
        EXPECT_EQ(child->transform->scale[1], 2);
        const auto other = DrawingTargets(project, *sign.entityId);
        ASSERT_EQ(other.size(), 1u);
        EXPECT_EQ(other.front().modelId, id);
        EXPECT_EQ(Read(file), source);
    };
    UndoRedoStack edits;
    const auto given = GiveKitItemTo(workspace, edits, saved.front(), "root");
    ASSERT_EQ(given.entityId, door) << given.failure;
    check(workspace, "drawing.star-copy");
    edits.Undo();
    EXPECT_FALSE(edits.CanUndo());
    check(workspace, id);
    edits.Redo();
    check(workspace, "drawing.star-copy");
    ASSERT_TRUE(workspace.SaveAll());
    EditorDocumentWorkspace reopened(client);
    ASSERT_TRUE(reopened.OpenProject(root));
    check(reopened, "drawing.star-copy");
}

TEST_F(ProjectDrawingTest, MultipleCanvasTargetsRequireAnExplicitCurrentRendererBeforePublishing)
{
    using namespace SagaEditor;
    UndoRedoStack journal;
    const auto original = PlaceKitDrawing(workspace, journal, id);
    ASSERT_TRUE(original.entityId);
    const auto kit = root / "Kit";
    ASSERT_TRUE(SaveToBackpack(workspace, *original.entityId, "Panel", kit).empty());
    const auto saved = LoadBackpack(kit);
    ASSERT_EQ(saved.size(), 1u);
    auto* scene = workspace.ActiveScene();
    UndoRedoStack edits;
    const auto manifest = Read(root / "Project.sagaproj");
    EXPECT_FALSE(GiveKitItemTo(workspace, edits, saved.front(), "root").entityId);
    EXPECT_FALSE(AttachKitCanvasCopy(workspace, edits, saved.front(), "missing").entityId);
    const std::string fields = R"([
        {"type":"Transform","position":[0,0,0],"rotation":[0,0,0,1],"scale":[1,1,1]},
        {"type":"MeshRenderer","meshAssetId":"drawing.star.mesh","materialAssetId":"drawing.star.material"}])";
    const auto left = scene->CreateEntity("Left", "root", fields);
    const auto right = scene->CreateEntity("Right", "root", fields);
    ASSERT_TRUE(left && right);
    EXPECT_FALSE(GiveKitItemTo(workspace, edits, saved.front(), "root").entityId);
    const auto before = DrawingTargets(workspace, *right);
    ASSERT_EQ(before.size(), 1u);
    ASSERT_TRUE(scene->SetAppearance(*right, "other.mesh", "other.material"));
    EXPECT_FALSE(ApplyKitCanvasLook(workspace, edits, saved.front(), before.front()).entityId);
    EXPECT_FALSE(edits.CanUndo());
    EXPECT_EQ(Read(root / "Project.sagaproj"), manifest);
    EXPECT_FALSE(fs::exists(root / "Content/Models/drawing.star-copy"));

    const auto targets = DrawingTargets(workspace, "root");
    ASSERT_EQ(targets.size(), 2u);
    const auto picked = std::find_if(targets.begin(), targets.end(),
        [&](const auto& t) { return t.entityId == *right; });
    ASSERT_NE(picked, targets.end());
    const auto applied = ApplyKitCanvasLook(workspace, edits, saved.front(), *picked);
    ASSERT_EQ(applied.entityId, right) << applied.failure;
    const auto changed = DrawingTargets(workspace, "root");
    ASSERT_EQ(changed.size(), 2u);
    for (const auto& target : changed)
        EXPECT_EQ(target.modelId, target.entityId == *right ? "drawing.star-copy" : id);
    edits.Undo();
    const auto restored = DrawingTargets(workspace, *right);
    ASSERT_EQ(restored.size(), 1u);
    EXPECT_EQ(restored.front().modelId, "other");
}

TEST_F(ProjectDrawingTest, AttachedLayersKeepLocalOffsetsAndFollowTheirParentAsOneUndoStep)
{
    using namespace SagaEditor;
    auto* scene = workspace.ActiveScene();
    ASSERT_TRUE(scene->SetDimension(SceneDimension::TwoD));
    auto draft = OpenDrawingLayers(workspace);
    ASSERT_TRUE(draft);
    draft->sources[id] = source;
    draft->parts = {{"Badge", id, {}, {}}, {"Plate", id, {}, {}}};
    draft->parts.front().transform.position[0] = 0.75;
    draft->SpaceNewLayers();
    UndoRedoStack initial;
    const auto sign = ApplyDrawingAssembly(workspace, initial, *draft, KitPlacementAt{{7, 3, 0}, 0, true});
    ASSERT_TRUE(sign.entityId);
    const auto kit = root / "Kit";
    ASSERT_TRUE(SaveToBackpack(workspace, *sign.entityId, "Layers", kit).empty());
    const auto saved = LoadBackpack(kit);
    ASSERT_EQ(saved.size(), 1u);
    const auto count = scene->Entities().size();
    UndoRedoStack edits;
    EXPECT_FALSE(GiveKitItemTo(workspace, edits, saved.front(), "root").entityId);
    EXPECT_FALSE(workspace.OpenDrawing("drawing.star-copy"));
    const auto added = AttachKitCanvasCopy(workspace, edits, saved.front(), "root");
    ASSERT_TRUE(added.entityId) << added.failure;
    const auto group = *added.entityId;
    EXPECT_EQ(scene->Entities().size(), count + 3);
    edits.Undo();
    EXPECT_EQ(scene->Entities().size(), count);
    EXPECT_FALSE(edits.CanUndo());
    edits.Redo();
    auto moved = *scene->FindEntity("root")->transform;
    moved.position[1] = 3;
    ASSERT_TRUE(scene->SetTransform("root", moved));
    ASSERT_TRUE(workspace.SaveAll());
    EditorDocumentWorkspace reopened(client);
    ASSERT_TRUE(reopened.OpenProject(root));
    const auto* child = reopened.ActiveScene()->FindEntity(group);
    ASSERT_TRUE(child && child->transform);
    EXPECT_EQ(child->parentEntityId, "root");
    EXPECT_EQ(child->transform->position[0], 0);
    EXPECT_EQ(child->transform->position[1], 0);
    const auto layers = OpenDrawingLayers(reopened, group);
    ASSERT_TRUE(layers);
    ASSERT_EQ(layers->parts.size(), 2u);
    EXPECT_EQ(layers->parts[0].modelId, "drawing.star-copy");
    EXPECT_EQ(layers->parts[1].modelId, layers->parts[0].modelId);
    EXPECT_DOUBLE_EQ(layers->parts[0].transform.position[0], 0.75);
    EXPECT_EQ(reopened.ActiveScene()->FindEntity(*sign.entityId)->transform->position[0], 7);
}

TEST_F(ProjectDrawingTest, IndependentHeroKeepsSharedEyesAcrossProjectsWithoutReplacingTheLocalFace)
{
    using namespace SagaEditor;
    ASSERT_TRUE(workspace.ActiveScene()->SetDimension(SceneDimension::TwoD));
    auto draft = OpenDrawingLayers(workspace);
    ASSERT_TRUE(draft);
    const std::string eye = "drawing.eye";
    auto curve = WithModelId(source, eye);
    curve.insert(curve.find("\"position\""), R"("outHandle":[-0.5,-0.25],)");
    draft->sources[id] = source;
    draft->sources[eye] = curve;
    draft->pendingDrawings.insert(eye);
    draft->parts = {{"Left", eye, {}, {}}, {"Right", eye, {}, {}}, {"Face", id, {}, {}}};
    draft->parts[0].transform.position[0] = -0.5;
    draft->parts[1].transform.position[0] = 0.5;
    draft->SpaceNewLayers();
    UndoRedoStack journal;
    const auto hero = ApplyDrawingAssembly(workspace, journal, *draft, KitPlacementAt{{7, 3, 0}, 0, true});
    ASSERT_TRUE(hero.entityId) << hero.failure;
    const auto kit = root / "Kit";
    const auto package = root / "Hero.sagapart";
    ASSERT_TRUE(SaveToBackpack(workspace, *hero.entityId, "Hero", kit).empty());
    const auto saved = LoadBackpack(kit);
    ASSERT_EQ(saved.size(), 1u);
    ASSERT_TRUE(ExportSavedPart(saved.front(), package).empty());
    const auto original = Read(package);
    ASSERT_TRUE(ImportPartFile(package, root / "OtherKit").empty());
    const auto imported = LoadBackpack(root / "OtherKit");
    ASSERT_EQ(imported.size(), 1u);
    ASSERT_TRUE(CanCopyKitCanvas(imported.front()));

    const auto other = root / "Second";
    Write(other / "Project.sagaproj", "{}");
    for (const auto* path : {"Scenes/Main.sagascene", "Input/Input.saga.json", "Scripts/Door.cs"})
        Write(other / path, Read(root / path));
    Write(other / "Assets/Ground.asset.json", "{}");
    auto second = std::make_shared<FakeProjectClient>();
    second->result = ProjectResult(other);
    EditorDocumentWorkspace project(second);
    ASSERT_TRUE(project.OpenProject(other));
    auto* scene = project.ActiveScene();
    ASSERT_TRUE(scene->SetDimension(SceneDimension::TwoD));
    auto local = source;
    local.replace(local.find("[1,0,0,1]"), 9, "[0,1,0,1]");
    ASSERT_TRUE(project.SaveDrawing(id, {}, local).empty());
    const auto keep = other / "Content/Models/drawing.star-copy/keep.txt";
    Write(keep, "unregistered");
    const std::string reserved = "drawing.star-copy-2";
    ASSERT_TRUE(project.SaveDrawing(reserved, {}, WithModelId(source, reserved)).empty());
    const auto count = scene->Entities().size();
    UndoRedoStack edits;
    EXPECT_FALSE(PlaceKitItem(project, edits, imported.front(), std::nullopt).entityId);
    EXPECT_FALSE(edits.CanUndo());
    EXPECT_FALSE(project.OpenDrawing(eye));
    EXPECT_EQ(scene->Entities().size(), count);

    const auto copy = PlaceKitCanvasCopy(project, edits, imported.front(), KitPlacementAt{{4, 2, 0}, 0, true});
    ASSERT_TRUE(copy.entityId) << copy.failure;
    const auto group = *copy.entityId;
    ASSERT_TRUE(scene->FindEntity(group)->transform);
    EXPECT_EQ(scene->FindEntity(group)->transform->position[0], 4);
    EXPECT_EQ(scene->FindEntity(group)->transform->position[1], 2);
    EXPECT_EQ(scene->Entities().size(), count + 4);
    edits.Undo();
    EXPECT_FALSE(edits.CanUndo());
    EXPECT_EQ(scene->Entities().size(), count);
    EXPECT_TRUE(project.OpenDrawing("drawing.eye-copy"));
    edits.Redo();
    auto edit = OpenDrawingLayers(project, group);
    ASSERT_TRUE(edit);
    ASSERT_EQ(edit->sources.size(), 2u);
    ASSERT_EQ(edit->parts.size(), 3u);
    EXPECT_EQ(edit->parts[0].modelId, "drawing.eye-copy");
    EXPECT_EQ(edit->parts[1].modelId, edit->parts[0].modelId);
    EXPECT_EQ(edit->parts[2].modelId, "drawing.star-copy-3");
    EXPECT_DOUBLE_EQ(edit->parts[0].transform.position[0], -0.5);
    EXPECT_DOUBLE_EQ(edit->parts[1].transform.position[0], 0.5);
    EXPECT_NE(edit->sources.at("drawing.eye-copy").find("\"outHandle\""), std::string::npos);
    ASSERT_TRUE(edit->MoveLayer(0, 2));
    const auto moved = ApplyDrawingAssembly(project, edits, *edit);
    ASSERT_EQ(moved.entityId, group) << moved.failure;
    ASSERT_TRUE(project.SaveAll());
    EditorDocumentWorkspace reopened(second);
    ASSERT_TRUE(reopened.OpenProject(other));
    const auto loaded = OpenDrawingLayers(reopened, group);
    ASSERT_TRUE(loaded);
    ASSERT_EQ(loaded->parts.size(), 3u);
    EXPECT_EQ(loaded->parts[1].modelId, "drawing.star-copy-3");
    EXPECT_EQ(loaded->parts[2].entityId, edit->parts[2].entityId);
    EXPECT_EQ(Read(other / "Content/Models/drawing.star/model.asset.json"), local);
    EXPECT_EQ(Read(other / "Content/Models/drawing.star-copy-2/model.asset.json"), WithModelId(source, reserved));
    EXPECT_EQ(Read(keep), "unregistered");
    EXPECT_EQ(Read(package), original);
    EXPECT_EQ(Read(file), source);
}

TEST_F(ProjectDrawingTest, IndependentHousesKeepTheirOwnEditableAssemblyAndSources)
{
    using namespace SagaEditor;
    auto draft = OpenDrawingAssembly(workspace);
    ASSERT_TRUE(draft);
    draft->name = "House";
    draft->sources[id] = source;
    draft->parts = {{"Wall", id, {}, {}}, {"Roof", id, {}, {}}};
    draft->parts[1].transform.position = {0, 3, 0};
    UndoRedoStack journal;
    const auto house = ApplyDrawingAssembly(workspace, journal, *draft);
    ASSERT_TRUE(house.entityId) << house.failure;
    const auto kit = root / "Kit";
    ASSERT_TRUE(SaveToBackpack(workspace, *house.entityId, "House", kit).empty());
    const auto saved = LoadBackpack(kit);
    ASSERT_EQ(saved.size(), 1u);
    const auto a = PlaceKitCanvasCopy(workspace, journal, saved.front(), KitPlacementAt{{1, 2, 3}});
    ASSERT_TRUE(a.entityId) << a.failure;
    const auto b = PlaceKitCanvasCopy(workspace, journal, saved.front(), KitPlacementAt{{5, 2, 3}});
    ASSERT_TRUE(b.entityId) << b.failure;
    auto first = OpenDrawingAssembly(workspace, *a.entityId);
    ASSERT_TRUE(first);
    ASSERT_EQ(first->parts.size(), 2u);
    EXPECT_EQ(first->parts[0].modelId, "drawing.star-copy");
    EXPECT_EQ(first->parts[1].modelId, "drawing.star-copy");
    first->parts[1].transform.position[1] = 5;
    const auto moved = ApplyDrawingAssembly(workspace, journal, *first);
    ASSERT_EQ(moved.entityId, a.entityId) << moved.failure;
    const auto other = OpenDrawingAssembly(workspace, *b.entityId);
    const auto original = OpenDrawingAssembly(workspace, *house.entityId);
    ASSERT_TRUE(other && original);
    ASSERT_EQ(other->parts.size(), 2u);
    ASSERT_EQ(original->parts.size(), 2u);
    EXPECT_EQ(other->parts[1].modelId, "drawing.star-copy-2");
    EXPECT_EQ(other->parts[1].transform.position[1], 3);
    EXPECT_EQ(original->parts[1].modelId, id);
    EXPECT_EQ(original->parts[1].transform.position[1], 3);
    EXPECT_EQ(Read(file), source);
}

TEST_F(ProjectDrawingTest, IndependentKitCopyRejectsBehaviorAndMismatchedReferencesBeforeWriting)
{
    using namespace SagaEditor;
    UndoRedoStack initial;
    const auto drawn = PlaceKitDrawing(workspace, initial, id);
    ASSERT_TRUE(drawn.entityId);
    const auto kit = root / "Kit";
    ASSERT_TRUE(SaveToBackpack(workspace, *drawn.entityId, "Star", kit).empty());
    const auto saved = LoadBackpack(kit);
    ASSERT_EQ(saved.size(), 1u);
    ASSERT_TRUE(CanCopyKitCanvas(saved.front()));
    const auto manifest = Read(root / "Project.sagaproj");
    const auto count = workspace.ActiveScene()->Entities().size();
    UndoRedoStack journal;
    const auto reject = [&](const KitItem& item)
    {
        EXPECT_FALSE(CanCopyKitCanvas(item));
        const auto result = PlaceKitCanvasCopy(workspace, journal, item);
        EXPECT_FALSE(result.entityId);
        EXPECT_FALSE(result.failure.empty());
    };
    auto broken = saved.front();
    broken.scripts.push_back({"Demo.cs", "class Demo {}"});
    reject(broken);
    broken = saved.front();
    broken.controls.push_back("Jump");
    reject(broken);
    broken = saved.front();
    auto& fields = broken.objects.front().componentsJson;
    const auto material = fields.find(id + ".material");
    ASSERT_NE(material, std::string::npos);
    fields.replace(material, id.size(), "drawing.other");
    reject(broken);
    broken = saved.front();
    broken.models.front().assetJson = "{}";
    reject(broken);
    EXPECT_FALSE(journal.CanUndo());
    EXPECT_FALSE(fs::exists(root / "Content/Models/drawing.star-copy"));
    EXPECT_EQ(workspace.ActiveScene()->Entities().size(), count);
    EXPECT_EQ(Read(root / "Project.sagaproj"), manifest);
}

TEST_F(ProjectDrawingTest, InterruptedIndependentCopyKeepsTheConcurrentSceneEditAndRemovesNewFiles)
{
    using namespace SagaEditor;
    UndoRedoStack initial;
    const auto drawn = PlaceKitDrawing(workspace, initial, id);
    ASSERT_TRUE(drawn.entityId);
    const auto kit = root / "Kit";
    ASSERT_TRUE(SaveToBackpack(workspace, *drawn.entityId, "Star", kit).empty());
    const auto saved = LoadBackpack(kit);
    ASSERT_EQ(saved.size(), 1u);
    auto* scene = workspace.ActiveScene();
    const auto manifest = Read(root / "Project.sagaproj");
    const auto count = scene->Entities().size();
    bool interrupted = false;
    const auto token = workspace.SubscribeChanges([&]
    {
        if (interrupted || !workspace.OpenDrawing("drawing.star-copy")) return;
        interrupted = true;
        EXPECT_TRUE(scene->RenameEntity("root", "Concurrent edit"));
    });
    UndoRedoStack journal;
    const auto result = PlaceKitCanvasCopy(workspace, journal, saved.front());
    workspace.UnsubscribeChanges(token);
    EXPECT_TRUE(interrupted);
    EXPECT_FALSE(result.entityId);
    EXPECT_FALSE(result.failure.empty());
    EXPECT_FALSE(journal.CanUndo());
    EXPECT_EQ(scene->Entities().size(), count);
    EXPECT_EQ(scene->FindEntity("root")->name, "Concurrent edit");
    EXPECT_FALSE(fs::exists(root / "Content/Models/drawing.star-copy"));
    EXPECT_EQ(Read(root / "Project.sagaproj"), manifest);
    EXPECT_EQ(Read(file), source);
}

TEST_F(ProjectDrawingTest, IndependentCopyDoesNotDeleteANewSourceChangedByAnotherEditor)
{
    using namespace SagaEditor;
    UndoRedoStack initial;
    const auto drawn = PlaceKitDrawing(workspace, initial, id);
    ASSERT_TRUE(drawn.entityId);
    const auto kit = root / "Kit";
    ASSERT_TRUE(SaveToBackpack(workspace, *drawn.entityId, "Star", kit).empty());
    const auto saved = LoadBackpack(kit);
    ASSERT_EQ(saved.size(), 1u);
    const auto count = workspace.ActiveScene()->Entities().size();
    const std::string name = "drawing.star-copy";
    const auto path = root / "Content/Models" / name / "model.asset.json";
    const auto changed = WithModelId(source, name) + "\n";
    bool interrupted = false;
    const auto token = workspace.SubscribeChanges([&]
    {
        if (interrupted || !workspace.OpenDrawing(name)) return;
        interrupted = true;
        Write(path, changed);
    });
    UndoRedoStack journal;
    const auto result = PlaceKitCanvasCopy(workspace, journal, saved.front());
    workspace.UnsubscribeChanges(token);
    EXPECT_TRUE(interrupted);
    EXPECT_FALSE(result.entityId);
    EXPECT_NE(result.failure.find(name), std::string::npos);
    EXPECT_FALSE(journal.CanUndo());
    EXPECT_EQ(workspace.ActiveScene()->Entities().size(), count);
    EXPECT_EQ(Read(path), changed);
    EXPECT_TRUE(workspace.OpenDrawing(name));
    EXPECT_EQ(Read(file), source);
}

TEST_F(ProjectDrawingTest, MyKitDoesNotTreatASceneIdAsAnInstalledModel)
{
    const auto manifest = Read(root / "Project.sagaproj");
    const auto count = workspace.ActiveScene()->Entities().size();
    SagaEditor::KitItem part;
    part.models.push_back({"main", WithModelId(source, "main")});
    part.objects.push_back({"Sign",
        R"([{"type":"Transform","position":[0,0,0],"rotation":[0,0,0,1],"scale":[1,1,1]},)"
        R"({"type":"MeshRenderer","meshAssetId":"main.mesh","materialAssetId":"main.material"}])", {}});
    SagaEditor::UndoRedoStack journal;
    const auto placed = SagaEditor::PlaceKitItem(workspace, journal, part, std::nullopt);
    EXPECT_FALSE(placed.entityId);
    EXPECT_NE(placed.failure.find("main"), std::string::npos);
    EXPECT_FALSE(journal.CanUndo());
    EXPECT_EQ(workspace.ActiveScene()->Entities().size(), count);
    EXPECT_EQ(Read(root / "Project.sagaproj"), manifest);
    EXPECT_FALSE(fs::exists(root / "Content/Models/main"));
}

TEST_F(ProjectDrawingTest, MyKitChecksTheWholeSetBeforeRegisteringAnyModel)
{
    const auto manifest = Read(root / "Project.sagaproj");
    const auto count = workspace.SourceListing().size();
    SagaEditor::KitItem part;
    part.models.push_back({"drawing.arrow", WithModelId(source, "drawing.arrow")});
    part.models.push_back({id, source + "\n"});
    EXPECT_FALSE(SagaEditor::PrepareKitItem(workspace, part).empty());
    EXPECT_EQ(Read(root / "Project.sagaproj"), manifest);
    EXPECT_EQ(workspace.ProjectSource()->Text(), manifest);
    EXPECT_EQ(workspace.SourceListing().size(), count);
    EXPECT_FALSE(fs::exists(root / "Content/Models/drawing.arrow"));
    EXPECT_EQ(Read(file), source);

    part.models.back().assetJson = source;
    ASSERT_TRUE(SagaEditor::PrepareKitItem(workspace, part).empty());
    const auto registered = Read(root / "Project.sagaproj");
    EXPECT_TRUE(SagaEditor::PrepareKitItem(workspace, part).empty());
    EXPECT_EQ(Read(root / "Project.sagaproj"), registered);
    EXPECT_EQ(workspace.SourceListing().size(), count + 1);
    EXPECT_TRUE(workspace.OpenDrawing("drawing.arrow"));
}

TEST_F(ProjectDrawingTest, MyKitKeepsForeignFilesAndRollsBackNewModelsOnFailure)
{
    const auto manifest = Read(root / "Project.sagaproj");
    const auto folder = root / "Content/Models";
    Write(folder / "drawing.z" / "note.txt", "mine");
    SagaEditor::KitItem part;
    for (const std::string name : {"drawing.a", "drawing.z"})
        part.models.push_back({name, WithModelId(source, name)});
    EXPECT_FALSE(SagaEditor::PrepareKitItem(workspace, part).empty());
    EXPECT_EQ(Read(root / "Project.sagaproj"), manifest);
    EXPECT_FALSE(fs::exists(folder / "drawing.a"));
    EXPECT_EQ(Read(folder / "drawing.z" / "note.txt"), "mine");
    EXPECT_EQ(Read(file), source);
}

TEST_F(ProjectDrawingTest, FailedScenePlacementLeavesNoNewModelAndKeepsReusedSources)
{
    const auto manifest = Read(root / "Project.sagaproj");
    const auto count = workspace.SourceListing().size();
    const auto sources = workspace.Project()->sources.size();
    const std::string obj = "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n";
    std::string problem;
    auto part = SagaEditor::ImportModelPartBytes("Boat.obj", {obj.begin(), obj.end()}, nullptr, problem);
    ASSERT_TRUE(part) << problem;
    const auto modelId = part->models.front().id;
    part->models.push_back({id, source}); // Already registered by the fixture.
    part->objects.front().parent = 0; // A tree cannot be its own parent.
    SagaEditor::UndoRedoStack journal;
    const auto result = SagaEditor::PlaceKitItem(workspace, journal, *part, std::nullopt);
    EXPECT_FALSE(result.entityId);
    EXPECT_FALSE(result.failure.empty());
    EXPECT_FALSE(journal.CanUndo());
    EXPECT_EQ(workspace.ActiveScene()->Entities().size(), 1u);
    EXPECT_EQ(workspace.SourceListing().size(), count);
    EXPECT_EQ(workspace.Project()->sources.size(), sources);
    EXPECT_EQ(Read(root / "Project.sagaproj"), manifest);
    EXPECT_FALSE(fs::exists(root / "Content/Models" / modelId));
    EXPECT_EQ(Read(file), source);
    EXPECT_TRUE(workspace.OpenDrawing(id));
}

TEST_F(ProjectDrawingTest, AnEditDuringRegistrationCancelsPlacementAndPreservesThatEdit)
{
    const auto manifest = Read(root / "Project.sagaproj");
    const std::string obj = "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n";
    std::string problem;
    const auto part = SagaEditor::ImportModelPartBytes("Boat.obj", {obj.begin(), obj.end()}, nullptr, problem);
    ASSERT_TRUE(part) << problem;
    const auto& modelId = part->models.front().id;
    bool edited = false;
    const auto token = workspace.SubscribeChanges([&]
    {
        if (edited || !workspace.HasImportedModel(modelId)) return;
        edited = true;
        EXPECT_TRUE(workspace.ActiveScene()->RenameEntity("root", "Another edit"));
    });
    SagaEditor::UndoRedoStack journal;
    const auto result = SagaEditor::PlaceKitItem(workspace, journal, *part, std::nullopt);
    workspace.UnsubscribeChanges(token);
    EXPECT_TRUE(edited);
    EXPECT_FALSE(result.entityId);
    EXPECT_FALSE(journal.CanUndo());
    EXPECT_EQ(workspace.ActiveScene()->FindEntity("root")->name, "Another edit");
    EXPECT_EQ(Read(root / "Project.sagaproj"), manifest);
    EXPECT_FALSE(fs::exists(root / "Content/Models" / modelId));
}

TEST_F(ProjectDrawingTest, RollbackNeverRemovesAFileEditedAfterRegistration)
{
    const auto manifest = Read(root / "Project.sagaproj");
    const auto models = root / "Content/Models";
    const auto other = models / "drawing.other/model.asset.json";
    const auto first = WithModelId(source, "drawing.first");
    const auto second = WithModelId(source, "drawing.other");
    const auto problem = workspace.RegisterStaticModels({{"drawing.first", first}, {"drawing.other", second}},
        [&]
        {
            Write(other, "changed outside the editor");
            return std::string("Failed to place the tree.");
        });
    EXPECT_FALSE(problem.empty());
    EXPECT_EQ(Read(root / "Project.sagaproj"), manifest);
    EXPECT_FALSE(fs::exists(models / "drawing.first"));
    EXPECT_EQ(Read(other), "changed outside the editor");
    EXPECT_EQ(Read(file), source);
}

TEST_F(ProjectDrawingTest, AConcurrentManifestChangeStopsRollbackWithoutRemovingReferencedFiles)
{
    const auto project = root / "Project.sagaproj";
    const auto second = WithModelId(source, "drawing.other");
    std::string edited;
    const auto problem = workspace.RegisterStaticModels({{"drawing.other", second}}, [&]
    {
        edited = Read(project) + "\n";
        Write(project, edited);
        return std::string("Failed to place the tree.");
    });
    EXPECT_NE(problem.find("project changed"), std::string::npos);
    EXPECT_EQ(Read(project), edited);
    EXPECT_EQ(Read(root / "Content/Models/drawing.other/model.asset.json"), second);
}

TEST_F(ProjectDrawingTest, MyKitPreservesExternalProjectChanges)
{
    const auto manifest = root / "Project.sagaproj";
    const auto other = Read(manifest) + "\n";
    Write(manifest, other);
    SagaEditor::KitItem part;
    part.models.push_back({"drawing.sign", WithModelId(source, "drawing.sign")});
    EXPECT_FALSE(SagaEditor::PrepareKitItem(workspace, part).empty());
    EXPECT_FALSE(fs::exists(root / "Content/Models/drawing.sign"));
    EXPECT_EQ(Read(manifest), other);
}

TEST_F(ProjectDrawingTest, MyKitRejectsMissingOrMismatchedModelSources)
{
    const auto kit = root / "Backpack";
    const auto shared = root / "Star.sagapart";
    const auto folder = kit / "Star.sagaitem";
    SagaEditor::UndoRedoStack journal;
    const auto placed = SagaEditor::PlaceKitDrawing(workspace, journal, id);
    ASSERT_TRUE(placed.entityId);
    ASSERT_TRUE(SagaEditor::SaveToBackpack(workspace, *placed.entityId, "Star", kit).empty());
    const auto saved = SagaEditor::LoadBackpack(kit);
    ASSERT_EQ(saved.size(), 1u);

    const auto model = folder / "models/drawing.star.asset.json";
    fs::remove(file);
    EXPECT_FALSE(SagaEditor::SaveToBackpack(workspace, *placed.entityId, "Star", kit).empty());
    EXPECT_EQ(Read(model), source);
    Write(model, WithModelId(source, "drawing.other"));
    std::vector<std::string> problems;
    EXPECT_TRUE(SagaEditor::LoadBackpack(kit, &problems).empty());
    EXPECT_FALSE(problems.empty());
    fs::remove(model);
    EXPECT_TRUE(SagaEditor::LoadBackpack(kit).empty());
    EXPECT_FALSE(SagaEditor::ExportSavedPart(saved.front(), shared).empty());
    EXPECT_FALSE(fs::exists(shared));

    const auto item = Read(folder / "item.json");
    Write(shared, R"({"format":"saga-part","schemaVersion":1,"item":)" + item + R"(,"models":{}})");
    EXPECT_FALSE(SagaEditor::ImportPartFile(shared, root / "Imported").empty());
    EXPECT_FALSE(fs::exists(root / "Imported"));

    Write(shared, R"({"format":"saga-part","schemaVersion":1,"item":{"objects":[{"components":[)"
                  R"({"type":"MeshRenderer","meshAssetId":"drawing.star.mesh"}]}]}})");
    EXPECT_FALSE(SagaEditor::ImportPartFile(shared, root / "Imported").empty());
    EXPECT_FALSE(fs::exists(root / "Imported"));
}

TEST_F(ProjectDrawingTest, AFaceModelKeepsItsEditableGeometryThroughMyKit)
{
    const auto geometry = R"({"quadMesh":{
        "vertices":[[-1,-1,-1],[1,-1,-1],[1,1,-1],[-1,1,-1],[-1,-1,1],[1,-1,1],[1,1,1],[-1,1,1]],
        "faces":[[4,5,6,7],[1,0,3,2],[5,1,2,6],[0,4,7,3],[7,6,2,3],[0,1,5,4]]}})";
    auto box = source;
    const auto begin = box.find(R"({"profile")");
    box.replace(begin, box.find("]}}", begin) + 3 - begin, geometry);
    ASSERT_TRUE(workspace.SaveDrawing(id, source, box).empty());
    SagaEditor::UndoRedoStack journal;
    const auto placed = SagaEditor::PlaceKitDrawing(workspace, journal, id);
    ASSERT_TRUE(placed.entityId) << placed.failure;
    const auto kit = root / "Kit";
    ASSERT_TRUE(SagaEditor::SaveToBackpack(workspace, *placed.entityId, "Box", kit).empty());
    const auto saved = SagaEditor::LoadBackpack(kit);
    ASSERT_EQ(saved.size(), 1u);
    ASSERT_EQ(saved[0].models.size(), 1u);
    EXPECT_EQ(saved[0].models[0].assetJson, box);
    const auto shared = root / "Box.sagapart";
    ASSERT_TRUE(SagaEditor::ExportSavedPart(saved[0], shared).empty());
    ASSERT_TRUE(SagaEditor::ImportPartFile(shared, root / "OtherKit").empty());
    auto imported = SagaEditor::LoadBackpack(root / "OtherKit");
    ASSERT_EQ(imported.size(), 1u);
    ASSERT_EQ(imported[0].models.size(), 1u);
    EXPECT_EQ(imported[0].models[0].assetJson, box);
    const auto opened = workspace.OpenDrawing(id);
    ASSERT_TRUE(opened);
    EXPECT_TRUE(opened->copyOnly);
    journal.Undo();
    EXPECT_TRUE(workspace.SaveDrawing(id, box, source).empty());

    const auto copy = SagaEditor::PlaceKitCanvasCopy(workspace, journal, imported.front());
    ASSERT_TRUE(copy.entityId) << copy.failure;
    const auto local = workspace.OpenDrawing("drawing.star-copy");
    ASSERT_TRUE(local);
    EXPECT_NE(local->source.find("\"quadMesh\""), std::string::npos);
    EXPECT_NE(local->source.find("\"faces\""), std::string::npos);
    EXPECT_EQ(Read(file), source);
}

TEST_F(ProjectDrawingTest, MyKitTransfersAnEditableSignAndKeepsItsEarlierVersion)
{
    const auto kit = root / "FirstKit";
    const auto shared = root / "Sign.sagapart";
    auto sign = source;
    const auto points = sign.find("\"points\"");
    sign.replace(points, sign.find("]}}", points) - points + 1, R"("thickness":0.22,"points":[
        {"id":"a","position":[-2,-0.3]},{"id":"b","position":[0,-0.3]},
        {"id":"c","position":[0,-1]},{"id":"d","position":[2,0]},
        {"id":"e","position":[0,1]},{"id":"f","position":[0,0.3]},{"id":"g","position":[-2,0.3]}])");
    ASSERT_TRUE(workspace.SaveDrawing(id, source, sign).empty());
    SagaEditor::UndoRedoStack journal;
    const auto placed = SagaEditor::PlaceKitDrawing(workspace, journal, id);
    ASSERT_TRUE(placed.entityId);
    ASSERT_TRUE(SagaEditor::SaveToBackpack(workspace, *placed.entityId, "Sign", kit).empty());
    const auto saved = SagaEditor::LoadBackpack(kit);
    ASSERT_EQ(saved.size(), 1u);
    ASSERT_TRUE(SagaEditor::ExportSavedPart(saved.front(), shared).empty());
    const auto other = root / "Second";
    const auto target = root / "OtherKit";
    ASSERT_TRUE(SagaEditor::ImportPartFile(shared, target).empty());
    auto imported = SagaEditor::LoadBackpack(target);
    ASSERT_EQ(imported.size(), 1u);
    Write(other / "Project.sagaproj", "{}");
    Write(other / "Scenes/Main.sagascene", Read(root / "Scenes/Main.sagascene"));
    Write(other / "Input/Input.saga.json", Read(root / "Input/Input.saga.json"));
    Write(other / "Scripts/Door.cs", Read(root / "Scripts/Door.cs"));
    Write(other / "Assets/Ground.asset.json", "{}");
    auto second = std::make_shared<FakeProjectClient>();
    second->result = ProjectResult(other);
    SagaEditor::EditorDocumentWorkspace project(second);
    ASSERT_TRUE(project.OpenProject(other));
    SagaEditor::UndoRedoStack edits;
    const auto added = SagaEditor::PlaceKitItem(project, edits, imported.front(), std::nullopt);
    ASSERT_TRUE(added.entityId) << added.failure;
    const auto drawing = project.OpenDrawing(id);
    ASSERT_TRUE(drawing);
    EXPECT_EQ(drawing->source, sign);
    EXPECT_TRUE(drawing->copyOnly);
    auto copy = WithModelId(drawing->source, "drawing.copy");
    copy.replace(copy.find("0.22"), 4, "0.40");
    ASSERT_TRUE(project.SaveDrawing("drawing.copy", {}, copy).empty());
    const auto changed = SagaEditor::PlaceKitDrawing(project, edits, "drawing.copy");
    ASSERT_TRUE(changed.entityId);
    const SagaEditor::KitSaveOptions options{"Sign", {}, {}};
    ASSERT_TRUE(SagaEditor::SaveToBackpack(project, *changed.entityId, options, target, true).empty());
    imported = SagaEditor::LoadBackpack(target);
    ASSERT_EQ(imported.size(), 1u);
    ASSERT_EQ(imported.front().models.size(), 1u);
    EXPECT_EQ(imported.front().models.front().assetJson, copy);
    ASSERT_TRUE(SagaEditor::RestoreSavedVersion(imported.front(), 1).empty());
    const auto restored = SagaEditor::LoadBackpack(target);
    ASSERT_EQ(restored.size(), 1u);
    ASSERT_EQ(restored.front().models.size(), 1u);
    EXPECT_EQ(restored.front().models.front().assetJson, sign);
    ASSERT_TRUE(project.SaveAll());
    for (const auto& name : {id, std::string("drawing.copy")})
    {
        const auto relative = "Content/Models/" + name + "/model.asset.json";
        second->result.project.sources.push_back({"asset", name, "static-model", relative, other / relative});
    }
    SagaEditor::EditorDocumentWorkspace reopened(second);
    ASSERT_TRUE(reopened.OpenProject(other));
    const auto edited = reopened.OpenDrawing("drawing.copy");
    ASSERT_TRUE(edited);
    EXPECT_EQ(edited->source, copy);
    EXPECT_EQ(Read(other / "Content/Models/drawing.copy/model.asset.json"), copy);
    EXPECT_EQ(Read(other / "Content/Models/drawing.star/model.asset.json"), sign);
    EXPECT_EQ(Read(file), sign);
}
} // namespace

TEST(EditorDocumentWorkspaceTests, FailedOpenPreservesCurrentWorkspace)
{
    const auto root = FixtureRoot();
    auto client = std::make_shared<FakeProjectClient>();
    client->result = ProjectResult(root);
    SagaEditor::EditorDocumentWorkspace workspace(client);
    ASSERT_TRUE(workspace.OpenProject(root));
    client->result = {};
    EXPECT_FALSE(workspace.OpenProject(root / "missing"));
    EXPECT_TRUE(workspace.IsOpen());
    EXPECT_EQ(workspace.Project()->name, "Fixture");
    fs::remove_all(root);
}

TEST(EditorDocumentWorkspaceTests, FailedOpenExplainsMissingManifest)
{
    const auto root = FixtureRoot();
    auto client = std::make_shared<FakeProjectClient>();
    SagaEditor::EditorDocumentWorkspace workspace(client);
    EXPECT_FALSE(workspace.OpenProject(root / "missing"));
    ASSERT_FALSE(workspace.LastOpenDiagnostics().empty());
    EXPECT_EQ(workspace.LastOpenDiagnostics().front().code, "Project.Open.ManifestNotFound");
    fs::remove_all(root);
}

TEST(EditorDocumentWorkspaceTests, FailedOpenKeepsValidationDiagnostics)
{
    const auto root = FixtureRoot();
    auto client = std::make_shared<FakeProjectClient>();
    client->result.diagnostics.push_back(
        {"Project.Schema.Invalid", "schemaVersion is missing", root / "Project.sagaproj"});
    SagaEditor::EditorDocumentWorkspace workspace(client);
    EXPECT_FALSE(workspace.OpenProject(root));
    ASSERT_EQ(workspace.LastOpenDiagnostics().size(), 1U);
    EXPECT_EQ(workspace.LastOpenDiagnostics().front().code, "Project.Schema.Invalid");
    fs::remove_all(root);
}

TEST(EditorDocumentWorkspaceTests, FailedOpenNamesUnloadableScene)
{
    const auto root = FixtureRoot();
    Write(root / "Scenes/Main.sagascene", "not json");
    auto client = std::make_shared<FakeProjectClient>();
    client->result = ProjectResult(root);
    SagaEditor::EditorDocumentWorkspace workspace(client);
    EXPECT_FALSE(workspace.OpenProject(root));
    ASSERT_FALSE(workspace.LastOpenDiagnostics().empty());
    EXPECT_FALSE(workspace.LastOpenDiagnostics().front().message.empty());
    EXPECT_FALSE(workspace.IsOpen());
    fs::remove_all(root);
}

TEST(EditorDocumentWorkspaceTests, SuccessfulOpenClearsDiagnostics)
{
    const auto root = FixtureRoot();
    auto client = std::make_shared<FakeProjectClient>();
    SagaEditor::EditorDocumentWorkspace workspace(client);
    EXPECT_FALSE(workspace.OpenProject(root));
    client->result = ProjectResult(root);
    ASSERT_TRUE(workspace.OpenProject(root));
    EXPECT_TRUE(workspace.LastOpenDiagnostics().empty());
    fs::remove_all(root);
}

TEST(EditorDocumentWorkspaceTests, CreationFailurePreservesStructuredDiagnostic)
{
    auto client = std::make_shared<FakeProjectClient>();
    client->result.diagnostics.push_back({
        "Project.Template.SeedMissing", "Template is missing.", "/missing"});
    SagaEditor::EditorDocumentWorkspace workspace(client);

    const auto result = workspace.CreateStarterArena({});

    ASSERT_FALSE(result.passed);
    ASSERT_EQ(result.diagnostics.size(), 1U);
    EXPECT_EQ(result.diagnostics.front().code, "Project.Template.SeedMissing");
}

TEST(EditorDocumentWorkspaceTests, ProjectManifestParticipatesInDirtyInventoryAndSaveAll)
{
    const auto root = FixtureRoot();
    auto client = std::make_shared<FakeProjectClient>();
    client->result = ProjectResult(root);
    SagaEditor::EditorDocumentWorkspace workspace(client);
    ASSERT_TRUE(workspace.OpenProject(root));

    ASSERT_TRUE(workspace.ProjectSource()->ReplaceText("{\"changed\":true}\n"));
    EXPECT_TRUE(workspace.HasDirtyDocuments());
    ASSERT_EQ(workspace.DirtyDocumentIds().size(), 1U);
    EXPECT_EQ(workspace.DirtyDocumentIds().front(), "project:Project.sagaproj");
    ASSERT_TRUE(workspace.SaveAll());
    EXPECT_FALSE(workspace.HasDirtyDocuments());
    EXPECT_TRUE(workspace.DirtyDocumentIds().empty());
    EXPECT_EQ(Read(root / "Project.sagaproj"), "{\"changed\":true}\n");
    fs::remove_all(root);
}

TEST(EditorDocumentWorkspaceTests, UnknownPackageJournalAllowsInspectionButBlocksMutationReadiness)
{
    const auto root = FixtureRoot();
    const auto journal = root /
        ".saga/local/transactions/package/future/journal.v1.json";
    Write(journal, "{\"schemaVersion\":2}\n");
    auto client = std::make_shared<FakeProjectClient>();
    client->result = ProjectResult(root);
    SagaEditor::EditorDocumentWorkspace workspace(client);

    ASSERT_TRUE(workspace.OpenProject(root));
    EXPECT_TRUE(workspace.HasRecoveryRequired());
    ASSERT_EQ(workspace.PackageRecovery().size(), 1U);
    EXPECT_EQ(workspace.PackageRecovery().front().action,
        SagaEditor::ProjectMutationRecoveryAction::UnsupportedJournal);
    EXPECT_NE(workspace.ProjectSource(), nullptr);
    fs::remove_all(root);
}

TEST(EditorDocumentWorkspaceTests, UnsavedSceneEditsSurviveACrashAndCanBeRecovered)
{
    const auto root = FixtureRoot();
    auto client = std::make_shared<FakeProjectClient>();
    client->result = ProjectResult(root);
    {
        // The first session edits and then "crashes": it never saves.
        SagaEditor::EditorDocumentWorkspace crashed(client);
        ASSERT_TRUE(crashed.OpenProject(root));
        ASSERT_TRUE(crashed.ActiveScene()->RenameEntity("root", "World"));
        EXPECT_TRUE(crashed.RecoverableDocumentIds().empty())
            << "edits of the running session are not offered as recovery";
    }

    SagaEditor::EditorDocumentWorkspace reopened(client);
    ASSERT_TRUE(reopened.OpenProject(root));
    EXPECT_EQ(reopened.ActiveScene()->FindEntity("root")->name, "Root");
    ASSERT_EQ(reopened.RecoverableDocumentIds(),
              std::vector<std::string>{"scene:Main.sagascene"});
    ASSERT_TRUE(reopened.RecoverUnsavedChanges());
    EXPECT_EQ(reopened.ActiveScene()->FindEntity("root")->name, "World");
    EXPECT_EQ(reopened.DirtyDocumentIds(),
              std::vector<std::string>{"scene:Main.sagascene"});
    ASSERT_TRUE(reopened.SaveAll());
    EXPECT_NE(Read(root / "Scenes/Main.sagascene").find("\"World\""), std::string::npos);

    SagaEditor::EditorDocumentWorkspace afterSave(client);
    ASSERT_TRUE(afterSave.OpenProject(root));
    EXPECT_TRUE(afterSave.RecoverableDocumentIds().empty()) << "saving removes the copy";
    fs::remove_all(root);
}

TEST(EditorDocumentWorkspaceTests, FlushCapturesEveryLastEditWithoutSavingOrChangingHistory)
{
    const auto root = FixtureRoot();
    auto client = std::make_shared<FakeProjectClient>();
    client->result = ProjectResult(root);
    SagaEditor::EditorDocumentWorkspace workspace(client);
    ASSERT_TRUE(workspace.OpenProject(root));
    auto* project = workspace.ProjectSource();
    auto* scene = workspace.ActiveScene();
    auto* script = workspace.Scripts().front().get();
    auto* input = workspace.InputMaps().front().get();
    for (const std::string name : {"First", "Latest"})
    {
        ASSERT_TRUE(project->ReplaceText("{\"name\":\"" + name + "\"}"));
        ASSERT_TRUE(scene->RenameEntity("root", name));
        ASSERT_TRUE(script->ReplaceText("public class " + name + " {}\n"));
        ASSERT_TRUE(input->ReplaceText("{\"schemaVersion\":1,\"inputMapId\":\"" + name +
            "\",\"actions\":[]}"));
    }
    const auto generation = workspace.Generation();
    ASSERT_TRUE(workspace.FlushRecoveryCopies());
    ASSERT_TRUE(workspace.FlushRecoveryCopies());
    EXPECT_EQ(workspace.Generation(), generation);
    EXPECT_EQ(workspace.DirtyDocumentIds().size(), 4U);
    EXPECT_EQ(Read(root / "Project.sagaproj"), "{}\n");
    EXPECT_EQ(Read(root / "Scripts/Door.cs"), "public class Door {}\n");
    EXPECT_EQ(Read(root / "Input/Input.saga.json").find("Latest"), std::string::npos);
    EXPECT_EQ(Read(root / "Scenes/Main.sagascene").find("Latest"), std::string::npos);

    // Read the journals while the writer is alive. Destructors also flush.
    SagaEditor::EditorDocumentWorkspace reader(client);
    ASSERT_TRUE(reader.OpenProject(root));
    ASSERT_EQ(reader.RecoverableDocumentIds().size(), 4U);
    ASSERT_TRUE(reader.RecoverUnsavedChanges());
    EXPECT_EQ(reader.ActiveScene()->FindEntity("root")->name, "Latest");
    EXPECT_EQ(reader.Scripts().front()->Text(), script->Text());
    EXPECT_EQ(reader.InputMaps().front()->Text(), input->Text());
    EXPECT_EQ(reader.ProjectSource()->Text(), project->Text());
    EXPECT_TRUE(scene->CanUndo());
    fs::remove_all(root);
}

TEST(EditorDocumentWorkspaceTests, FailedRecoveryWriteRetriesWithoutAnotherEdit)
{
    const auto root = FixtureRoot();
    auto client = std::make_shared<FakeProjectClient>();
    client->result = ProjectResult(root);
    SagaEditor::EditorDocumentWorkspace workspace(client);
    ASSERT_TRUE(workspace.OpenProject(root));
    const auto copy = workspace.ActiveScene()->Snapshot().recoveryReference;
    fs::create_directories(copy);
    ASSERT_TRUE(workspace.ActiveScene()->RenameEntity("root", "Latest"));
    EXPECT_FALSE(workspace.FlushRecoveryCopies());
    EXPECT_TRUE(workspace.ActiveScene()->Snapshot().dirty);
    fs::remove(copy);
    EXPECT_TRUE(workspace.FlushRecoveryCopies());
    EXPECT_NE(Read(copy).find("Latest"), std::string::npos);
    EXPECT_EQ(Read(root / "Scenes/Main.sagascene").find("Latest"), std::string::npos);
    fs::remove_all(root);
}

TEST(EditorDocumentWorkspaceTests, RecoveryDiscardSkipsDirtyStaleAndInvalidDocuments)
{
    const auto root = FixtureRoot();
    auto client = std::make_shared<FakeProjectClient>();
    client->result = ProjectResult(root);
    fs::path stale, invalid, offered;
    {
        SagaEditor::EditorDocumentWorkspace first(client);
        ASSERT_TRUE(first.OpenProject(root));
        ASSERT_TRUE(first.Scripts().front()->ReplaceText("public class Draft {}\n"));
        ASSERT_TRUE(first.ActiveScene()->RenameEntity("root", "Draft"));
        stale = first.Scripts().front()->Snapshot().recoveryReference;
        invalid = first.InputMaps().front()->Snapshot().recoveryReference;
        offered = first.ActiveScene()->Snapshot().recoveryReference;
    }
    Write(root / "Scripts/Door.cs", "public class Updated {}\n");
    Write(invalid, "broken");
    const auto previous = Read(stale);
    SagaEditor::EditorDocumentWorkspace reader(client);
    ASSERT_TRUE(reader.OpenProject(root));
    ASSERT_TRUE(reader.ProjectSource()->ReplaceText("{\"draft\":true}"));
    const auto dirty = reader.ProjectSource()->Snapshot().recoveryReference;
    ASSERT_EQ(reader.RecoverableDocumentIds().size(), 1U);
    ASSERT_TRUE(reader.DiscardRecoveryCopies());
    EXPECT_FALSE(fs::exists(offered));
    EXPECT_TRUE(fs::exists(dirty));
    EXPECT_EQ(Read(stale), previous);
    EXPECT_EQ(Read(invalid), "broken");
    fs::remove_all(root);
}

TEST(EditorDocumentWorkspaceTests, DiscardedRecoveryIsNotOfferedAgain)
{
    const auto root = FixtureRoot();
    auto client = std::make_shared<FakeProjectClient>();
    client->result = ProjectResult(root);
    {
        SagaEditor::EditorDocumentWorkspace crashed(client);
        ASSERT_TRUE(crashed.OpenProject(root));
        ASSERT_TRUE(crashed.ActiveScene()->RenameEntity("root", "World"));
    }
    {
        SagaEditor::EditorDocumentWorkspace reopened(client);
        ASSERT_TRUE(reopened.OpenProject(root));
        ASSERT_FALSE(reopened.RecoverableDocumentIds().empty());
        reopened.DiscardRecoveryCopies();
        EXPECT_TRUE(reopened.RecoverableDocumentIds().empty());
    }
    SagaEditor::EditorDocumentWorkspace again(client);
    ASSERT_TRUE(again.OpenProject(root));
    EXPECT_TRUE(again.RecoverableDocumentIds().empty());
    EXPECT_EQ(again.ActiveScene()->FindEntity("root")->name, "Root");
    fs::remove_all(root);
}

TEST(EditorDocumentWorkspaceTests, CreatesANewScriptOnceAndOpensAnExistingOne)
{
    const auto root = FixtureRoot();
    auto client = std::make_shared<FakeProjectClient>();
    client->result = ProjectResult(root);
    SagaEditor::EditorDocumentWorkspace workspace(client);
    ASSERT_TRUE(workspace.OpenProject(root / "Project.sagaproj"));
    int changes = 0;
    const auto subscription = workspace.SubscribeChanges([&changes] { ++changes; });

    auto* created = workspace.CreateOrOpenScript("Spinner.cs", "public class Spinner {}\n");
    ASSERT_NE(created, nullptr);
    EXPECT_EQ(Read(root / "Scripts/Spinner.cs"), "public class Spinner {}\n");
    EXPECT_FALSE(created->Snapshot().dirty);
    ASSERT_EQ(workspace.Scripts().size(), 2u);
    EXPECT_EQ(workspace.Scripts()[1].get(), created); // Kept in path order: Door, Spinner.
    EXPECT_TRUE(std::any_of(workspace.SourceListing().begin(), workspace.SourceListing().end(),
        [](const auto& entry) { return entry.relativePath == fs::path("Scripts/Spinner.cs"); }));
    EXPECT_EQ(changes, 1);

    // Asking again, or for a file that was already there, never overwrites it.
    EXPECT_EQ(workspace.CreateOrOpenScript("Spinner.cs", "changed\n"), created);
    EXPECT_EQ(workspace.CreateOrOpenScript("Door.cs", "changed\n"), workspace.Scripts()[0].get());
    EXPECT_EQ(Read(root / "Scripts/Door.cs"), "public class Door {}\n");
    EXPECT_EQ(workspace.CreateOrOpenScript("../Escape.cs", "x"), nullptr);
    EXPECT_FALSE(fs::exists(root / "Escape.cs"));
    workspace.UnsubscribeChanges(subscription);
    workspace.Close();
    fs::remove_all(root);
}

TEST(EditorDocumentWorkspaceTests, DeletingAScriptMovesItsFileAsideAndKeepsTheDocumentAlive)
{
    const auto root = FixtureRoot();
    auto client = std::make_shared<FakeProjectClient>();
    client->result = ProjectResult(root);
    SagaEditor::EditorDocumentWorkspace workspace(client);
    ASSERT_TRUE(workspace.OpenProject(root / "Project.sagaproj"));
    auto* created = workspace.CreateOrOpenScript("Spinner.cs", "public class Spinner {}\n");
    ASSERT_NE(created, nullptr);
    int changes = 0;
    const auto subscription = workspace.SubscribeChanges([&changes] { ++changes; });

    EXPECT_EQ(workspace.DeleteScript(*created), "");
    EXPECT_FALSE(fs::exists(root / "Scripts/Spinner.cs"));
    EXPECT_EQ(Read(root / ".saga/user/deleted-scripts/Spinner.cs"), "public class Spinner {}\n")
        << "the file can be fetched back by hand";
    ASSERT_EQ(workspace.Scripts().size(), 1u);
    EXPECT_NE(workspace.Scripts()[0].get(), created);
    EXPECT_FALSE(std::any_of(workspace.SourceListing().begin(), workspace.SourceListing().end(),
        [](const auto& entry) { return entry.relativePath == fs::path("Scripts/Spinner.cs"); }));
    EXPECT_GE(changes, 1) << "the panels hear of it";
    // A panel that still points at it reads it safely until the project closes.
    EXPECT_EQ(created->Snapshot().canonicalSourcePath.filename(), fs::path("Spinner.cs"));
    EXPECT_FALSE(workspace.DeleteScript(*created).empty()) << "it is no longer the project's";

    // The same name again keeps both copies.
    auto* again = workspace.CreateOrOpenScript("Spinner.cs", "public class Spinner { int x; }\n");
    ASSERT_NE(again, nullptr);
    EXPECT_EQ(workspace.DeleteScript(*again), "");
    EXPECT_TRUE(fs::exists(root / ".saga/user/deleted-scripts/Spinner 2.cs"));
    EXPECT_FALSE(workspace.HasDirtyDocuments());
    workspace.UnsubscribeChanges(subscription);
    workspace.Close();
    fs::remove_all(root);
}

TEST(EditorDocumentWorkspaceTests, ASceneDoorLeadsToTheOtherSceneOfTheProject)
{
    const auto root = FixtureRoot();
    auto client = std::make_shared<FakeProjectClient>();
    client->result = ProjectResult(root);
    SagaEditor::EditorDocumentWorkspace workspace(client);
    ASSERT_TRUE(workspace.OpenProject(root / "Project.sagaproj"));
    const auto& parts = SagaEditor::SagaKitItems();
    const auto door = std::find_if(parts.begin(), parts.end(),
        [](const auto& part) { return part.key == SagaEditor::kSceneDoorKey; });
    ASSERT_NE(door, parts.end());
    SagaEditor::UndoRedoStack journal;
    // With one scene, the door says how to give it somewhere to go.
    const auto alone = SagaEditor::PlaceKitItem(workspace, journal, *door, std::nullopt);
    ASSERT_TRUE(alone.entityId) << alone.failure;
    EXPECT_NE(alone.note.find("add another with New Scene"), std::string::npos) << alone.note;

    auto* first = workspace.ActiveScene();
    const auto level = workspace.CreateScene("Level 2", SagaEditor::SceneDimension::TwoD);
    ASSERT_NE(level.scene, nullptr) << level.problem;
    ASSERT_TRUE(workspace.SetActiveScene(first->SceneId()));
    const auto placed = SagaEditor::PlaceKitItem(workspace, journal, *door, std::nullopt);
    ASSERT_TRUE(placed.entityId) << placed.failure;
    EXPECT_NE(placed.note.find("It leads to Level2"), std::string::npos) << placed.note;
    const auto* entity = first->FindEntity(*placed.entityId);
    ASSERT_NE(entity, nullptr);
    std::string attachment;
    for (const auto& component : entity->components)
        if (component.type == "BehaviorAttachment") attachment = component.canonicalProperties;
    EXPECT_NE(attachment.find("\"ToScene\":\"Level2\""), std::string::npos) << attachment;

    // The title screen leads into the game too, and shows the project's name.
    const auto title = std::find_if(parts.begin(), parts.end(),
        [](const auto& part) { return part.key == SagaEditor::kTitleScreenKey; });
    ASSERT_NE(title, parts.end());
    const auto shown = SagaEditor::PlaceKitItem(workspace, journal, *title, std::nullopt);
    ASSERT_TRUE(shown.entityId) << shown.failure;
    EXPECT_NE(shown.note.find("Space goes to Level2"), std::string::npos) << shown.note;
    attachment.clear();
    for (const auto& component : first->FindEntity(*shown.entityId)->components)
        if (component.type == "BehaviorAttachment") attachment = component.canonicalProperties;
    EXPECT_NE(attachment.find("\"Title\":\"" + workspace.Project()->name + "\""), std::string::npos) << attachment;
    workspace.Close();
    fs::remove_all(root);
}

TEST(EditorDocumentWorkspaceTests, AddsASceneToTheProjectAndShowsIt)
{
    const auto root = FixtureRoot();
    auto client = std::make_shared<FakeProjectClient>();
    client->result = ProjectResult(root);
    SagaEditor::EditorDocumentWorkspace workspace(client);
    ASSERT_TRUE(workspace.OpenProject(root / "Project.sagaproj"));
    auto* first = workspace.ActiveScene();
    ASSERT_NE(first, nullptr);

    const auto flat = workspace.CreateScene("Level 2", SagaEditor::SceneDimension::TwoD);
    ASSERT_NE(flat.scene, nullptr) << flat.problem;
    EXPECT_EQ(workspace.ActiveScene(), flat.scene);
    EXPECT_EQ(flat.scene->SceneId(), "level-2.scene");
    EXPECT_EQ(flat.scene->Dimension(), SagaEditor::SceneDimension::TwoD);
    EXPECT_FALSE(flat.scene->Snapshot().dirty);
    ASSERT_TRUE(fs::is_regular_file(root / "Scenes/Level2.sagascene"));
    ASSERT_EQ(workspace.Scenes().size(), 2u);

    // The project file lists it on disk straight away, so Play and Export see it.
    EXPECT_FALSE(workspace.ProjectSource()->Snapshot().dirty);
    const auto manifest = Read(root / "Project.sagaproj");
    EXPECT_NE(manifest.find("\"level-2.scene\""), std::string::npos);
    EXPECT_NE(manifest.find("\"Scenes/Level2.sagascene\""), std::string::npos);
    EXPECT_TRUE(std::any_of(workspace.SourceListing().begin(), workspace.SourceListing().end(),
        [](const auto& entry) { return entry.relativePath == fs::path("Scenes/Level2.sagascene"); }));

    const auto deep = workspace.CreateScene("cave", SagaEditor::SceneDimension::ThreeD);
    ASSERT_NE(deep.scene, nullptr) << deep.problem;
    EXPECT_EQ(deep.scene->Dimension(), SagaEditor::SceneDimension::ThreeD);
    EXPECT_NE(deep.scene->FindEntity("ground"), nullptr);
    EXPECT_NE(deep.scene->FindEntity("main-camera"), nullptr);
    EXPECT_TRUE(fs::is_regular_file(root / "Scenes/Cave.sagascene"));

    ASSERT_TRUE(workspace.SetActiveScene("main"));
    EXPECT_EQ(workspace.ActiveScene(), first);
    EXPECT_FALSE(workspace.SetActiveScene("missing"));
    EXPECT_EQ(workspace.ActiveScene(), first);

    // A name that is taken or has nothing to name a file with changes nothing.
    EXPECT_EQ(workspace.CreateScene("level 2", SagaEditor::SceneDimension::TwoD).scene, nullptr);
    EXPECT_FALSE(workspace.CreateScene("!!", SagaEditor::SceneDimension::TwoD).problem.empty());
    EXPECT_EQ(workspace.Scenes().size(), 3u);
    workspace.Close();
    EXPECT_EQ(workspace.ActiveScene(), nullptr);
    fs::remove_all(root);
}

TEST(EditorDocumentWorkspaceTests, AProjectWithoutControlsGetsAControlsFileOnce)
{
    const auto root = FixtureRoot();
    fs::remove_all(root / "Input");
    Write(root / "Project.sagaproj", R"({"inputMaps":[],"scenes":[{"id":"main","kind":"scene","path":"Scenes/Main.sagascene"}]})");
    auto client = std::make_shared<FakeProjectClient>();
    client->result = ProjectResult(root);
    auto& sources = client->result.project.sources;
    sources.erase(std::remove_if(sources.begin(), sources.end(),
        [](const auto& source) { return source.category == "inputMap"; }), sources.end());
    SagaEditor::EditorDocumentWorkspace workspace(client);
    ASSERT_TRUE(workspace.OpenProject(root / "Project.sagaproj"));
    ASSERT_TRUE(workspace.InputMaps().empty());

    std::string problem;
    auto* map = workspace.EnsureInputMap(&problem);
    ASSERT_NE(map, nullptr) << problem;
    ASSERT_EQ(workspace.InputMaps().size(), 1u);
    EXPECT_EQ(workspace.InputMaps().front().get(), map);
    EXPECT_FALSE(map->Snapshot().dirty);
    const auto file = Read(root / "Input/Input.saga.json");
    EXPECT_NE(file.find("\"inputMapId\": \"controls.input\""), std::string::npos) << file;
    EXPECT_NE(file.find("\"actions\": []"), std::string::npos) << file;
    // The project file lists it under the same id, so Play and Export compile it.
    EXPECT_FALSE(workspace.ProjectSource()->Snapshot().dirty);
    const auto manifest = Read(root / "Project.sagaproj");
    EXPECT_NE(manifest.find("\"controls.input\""), std::string::npos) << manifest;
    EXPECT_NE(manifest.find("\"Input/Input.saga.json\""), std::string::npos) << manifest;

    // Asking again hands back the same file and writes nothing new.
    EXPECT_EQ(workspace.EnsureInputMap(), map);
    EXPECT_EQ(Read(root / "Project.sagaproj"), manifest);
    workspace.Close();
    fs::remove_all(root);
}

TEST(EditorDocumentWorkspaceTests, AnySceneCanBecomeTheStartSceneAndStaysOpen)
{
    const auto root = FixtureRoot();
    Write(root / "Project.sagaproj",
        R"({"scenes":[{"id":"main","kind":"scene","path":"Scenes/Main.sagascene"}]})");
    auto client = std::make_shared<FakeProjectClient>();
    client->result = ProjectResult(root);
    SagaEditor::EditorDocumentWorkspace workspace(client);
    ASSERT_TRUE(workspace.OpenProject(root / "Project.sagaproj"));
    auto* main = workspace.ActiveScene();
    auto* level = workspace.CreateScene("Level 2", SagaEditor::SceneDimension::TwoD).scene;
    ASSERT_NE(level, nullptr);
    EXPECT_EQ(workspace.StartScene(), main);

    EXPECT_EQ(workspace.SetStartScene("level-2.scene"), "");
    EXPECT_EQ(workspace.StartScene(), level);
    EXPECT_EQ(workspace.ActiveScene(), level);
    EXPECT_FALSE(workspace.ProjectSource()->Snapshot().dirty);
    const auto manifest = Read(root / "Project.sagaproj");
    ASSERT_NE(manifest.find("\"main\""), std::string::npos);
    EXPECT_LT(manifest.find("level-2.scene"), manifest.find("\"main\""));

    // Showing the other scene leaves the start scene alone.
    ASSERT_TRUE(workspace.SetActiveScene("main"));
    EXPECT_EQ(workspace.StartScene(), level);
    EXPECT_EQ(workspace.SetStartScene("level-2.scene"), "");
    EXPECT_FALSE(workspace.SetStartScene("missing").empty());
    workspace.Close();
    fs::remove_all(root);
}

TEST(EditorDocumentWorkspaceTests, TheProjectScreenIsReadAndSavedInTheProjectFile)
{
    const auto root = FixtureRoot();
    const std::string before =
        R"({"scenes":[{"id":"main","kind":"scene","path":"Scenes/Main.sagascene"}]})";
    Write(root / "Project.sagaproj", before);
    auto client = std::make_shared<FakeProjectClient>();
    client->result = ProjectResult(root);
    SagaEditor::EditorDocumentWorkspace workspace(client);
    ASSERT_TRUE(workspace.OpenProject(root / "Project.sagaproj"));

    // A project from before screen settings has the old window.
    std::string problem;
    auto screen = workspace.ScreenSettings(&problem);
    ASSERT_TRUE(screen) << problem;
    EXPECT_EQ(*screen, SagaRuntime::Play::GameScreenSettings{});
    // Keeping the defaults leaves such a project file untouched.
    EXPECT_EQ(workspace.SetScreenSettings(*screen), "");
    EXPECT_EQ(Read(root / "Project.sagaproj"), before);

    screen->width = 1080;
    screen->height = 1920;
    screen->scaling = SagaRuntime::Play::GameScreenScaling::KeepAspect;
    screen->window = SagaRuntime::Play::GameWindowMode::Fullscreen;
    EXPECT_EQ(workspace.SetScreenSettings(*screen), "");
    EXPECT_FALSE(workspace.ProjectSource()->Snapshot().dirty);
    const auto manifest = Read(root / "Project.sagaproj");
    EXPECT_NE(manifest.find("\"screen\""), std::string::npos) << manifest;
    EXPECT_NE(manifest.find("\"keepAspect\""), std::string::npos) << manifest;
    EXPECT_NE(manifest.find("\"main\""), std::string::npos) << "the rest of the file stays";
    const auto read = workspace.ScreenSettings();
    ASSERT_TRUE(read);
    EXPECT_EQ(*read, *screen);

    // A value no game can use is refused and nothing is written.
    auto wrong = *screen;
    wrong.width = 20;
    EXPECT_FALSE(workspace.SetScreenSettings(wrong).empty());
    EXPECT_EQ(Read(root / "Project.sagaproj"), manifest);

    // Play and export take the screen from the saved project file.
    Write(root / "SagaPackage.lock", "{}\n");
    auto captured = SagaEditor::CapturePlaySourceSnapshot(workspace, "screen");
    ASSERT_TRUE(captured.Succeeded());
    EXPECT_EQ(captured.snapshot->screen, *screen);
    EXPECT_TRUE(captured.snapshot->screenProblem.empty());

    // A screen broken by hand says why; Play stops on it, nothing else does.
    EXPECT_FALSE(SagaEditor::EditorDocumentWorkspace::ReadScreenSettings(
        R"({"screen":{"width":"wide"}})", &problem));
    EXPECT_NE(problem.find("width"), std::string::npos) << problem;
    auto broken = Read(root / "Project.sagaproj");
    const auto at = broken.find("\"keepAspect\"");
    ASSERT_NE(at, std::string::npos);
    broken.replace(at, 12, "\"stretch\"");
    Write(root / "Project.sagaproj", broken);
    ASSERT_TRUE(workspace.ProjectSource()->Reload());
    EXPECT_FALSE(workspace.ScreenSettings(&problem));
    captured = SagaEditor::CapturePlaySourceSnapshot(workspace, "screen-broken");
    ASSERT_TRUE(captured.Succeeded());
    EXPECT_NE(captured.snapshot->screenProblem.find("keepAspect"), std::string::npos);
    // Saving from Project Settings puts a usable screen back.
    EXPECT_EQ(workspace.SetScreenSettings(*screen), "");
    EXPECT_TRUE(workspace.ScreenSettings());
    workspace.Close();
    fs::remove_all(root);
}
