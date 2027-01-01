// SPDX-License-Identifier: MPL-2.0
/// @file ProjectDrawingUseTests.cpp
/// @brief Project drawing tests: using drawings in scenes, parts and costumes.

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
