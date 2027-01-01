// SPDX-License-Identifier: MPL-2.0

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
