// SPDX-License-Identifier: MPL-2.0
/// @file ProjectDrawingTests.cpp
/// @brief Project drawing tests: making, opening and saving drawings.

#include "SagaEditor/Workspace/EditorDocumentWorkspace.h"
#include "EditorDocumentWorkspaceTestsSupport.h"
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
using namespace EditorDocumentWorkspaceTestsSupport;

namespace
{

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

} // namespace
