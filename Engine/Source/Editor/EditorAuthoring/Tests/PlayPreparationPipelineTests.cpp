// SPDX-License-Identifier: MPL-2.0

#include "SagaEditor/Play/PlayPreparationPipeline.h"
#include "SagaEditor/Project/GenerationPaths.h"
#include "SagaEditor/Project/SagaProjectKitClient.h"
#include "SagaEditor/Scripting/ScriptAnalysisCoordinator.h"
#include "SagaEditor/Workspace/EditorDocumentWorkspace.h"
#include "SagaRuntime/Play/RuntimePlayContracts.hpp"
#include "TestSourceRoot.h"

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <filesystem>
#include <fstream>
#include <chrono>
#include <memory>
#include <algorithm>
#include <map>

namespace
{
std::filesystem::path StarterArenaProject()
{
    return TestSourceRoot() /
        "Samples/StarterArena/StarterArena.sagaproj";
}

std::filesystem::path ArenaRushProject()
{
    return TestSourceRoot() /
        "Samples/ArenaRush/ArenaRush.sagaproj";
}

std::filesystem::path RuntimeExecutable()
{
    return std::filesystem::path(SAGA_BUILD_ROOT) / "bin/SagaRuntime";
}

std::string ReadFile(const std::filesystem::path& path)
{
    std::ifstream input(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}

nlohmann::json ReadJson(const std::filesystem::path& path)
{
    std::ifstream input(path, std::ios::binary);
    return nlohmann::json::parse(input);
}

std::map<std::string, std::string> ArtifactHashes(
    const std::filesystem::path& currentManifest)
{
    std::map<std::string, std::string> hashes;
    const auto manifest = ReadJson(currentManifest); // The loop only borrows it.
    for (const auto& artifact : manifest.at("artifacts"))
    {
        const auto id = artifact.at("artifactId").get<std::string>();
        for (const auto* field : {"artifactHash", "fileHash", "contentHash"})
            if (artifact.contains(field))
            {
                hashes[id] = artifact.at(field).get<std::string>();
                break;
            }
    }
    return hashes;
}

std::filesystem::path ArtifactPath(const std::filesystem::path& currentManifest,
                                   std::string_view artifactId)
{
    const auto manifest = ReadJson(currentManifest);
    for (const auto& artifact : manifest.at("artifacts"))
        if (artifact.at("artifactId").get<std::string>() == artifactId)
            return currentManifest.parent_path().parent_path() /
                artifact.at("path").get<std::string>();
    return {};
}

std::filesystem::path CleanStarterCopy(const std::filesystem::path& parent,
                                       std::string_view name)
{
    const auto root = parent / name;
    std::filesystem::create_directories(parent);
    CopyProjectTree(StarterArenaProject().parent_path(), root, {"Build/Editor", ".saga"});
    return root;
}

class SnapshotProjectClient final : public SagaEditor::IProjectToolClient
{
public:
    SagaEditor::ProjectToolResult result;
    SagaEditor::ProjectToolResult Validate(const std::filesystem::path&) const override
    { return result; }
    SagaEditor::ProjectToolResult CreateStarterArena(
        const SagaEditor::ProjectTemplateRequest&) const override { return result; }
};

std::pair<std::filesystem::path, std::shared_ptr<SnapshotProjectClient>> SnapshotFixture()
{
    const auto root = std::filesystem::temp_directory_path() / ("saga-play-snapshot-" +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::filesystem::create_directories(root / "Scripts");
    std::ofstream(root / "Project.sagaproj") << "{}\n";
    std::ofstream(root / "SagaPackage.lock") << "{\"schemaVersion\":1}\n";
    std::ofstream(root / "Scripts/Game.cs") << "public class Game {}\n";
    auto client = std::make_shared<SnapshotProjectClient>();
    client->result.passed = true;
    client->result.project.projectId = "d486de91-a99f-4430-a791-ef2a4fdc8d2b";
    client->result.project.projectRoot = root;
    client->result.project.manifestPath = root / "Project.sagaproj";
    client->result.project.sources = {
        {"scriptFolder", "scripts", "csharp", "Scripts", root / "Scripts"}};
    return {root, client};
}
}

TEST(PlayUnsavedDocumentPolicyTests, DirtySourceBlocksPreparationWithoutSaving)
{
    SagaEditor::EditorDocumentWorkspace workspace;
    ASSERT_TRUE(workspace.OpenProject(StarterArenaProject()));
    ASSERT_EQ(workspace.Scripts().size(), 1U);
    const auto original = workspace.Scripts().front()->Text();
    ASSERT_TRUE(workspace.Scripts().front()->ReplaceText(original + "\n"));

    const auto result = SagaEditor::PlayPreparationPipeline{}.Prepare(workspace,
        {"dirty-policy", RuntimeExecutable(), {}, {}, {}});

    EXPECT_FALSE(result.passed);
    ASSERT_EQ(result.diagnostics.size(), 1U);
    EXPECT_EQ(result.diagnostics.front().code, "Play.Prepare.UnsavedDocuments");
    EXPECT_EQ(workspace.Scripts().front()->Text(), original + "\n");
}

TEST(PlayPreparationPipelineTests, PublishesVerifiedCanonicalLaunchFromSavedSource)
{
    SagaEditor::EditorDocumentWorkspace workspace;
    ASSERT_TRUE(workspace.OpenProject(StarterArenaProject()));
    const auto sessionRoot = StarterArenaProject().parent_path() /
        "Build/Editor/Play/preparation-contract";
    std::error_code ignored;
    std::filesystem::remove_all(sessionRoot, ignored);

    std::vector<std::string> progress;
    const auto lockPath = StarterArenaProject().parent_path() / "SagaPackage.lock";
    const auto lockBefore = ReadFile(lockPath);
    const auto sourceSnapshot = SagaEditor::CapturePlaySourceSnapshot(workspace, "preparation-contract");
    ASSERT_TRUE(sourceSnapshot.Succeeded());
    EXPECT_NE(std::find_if(sourceSnapshot.snapshot->sources.begin(),
                           sourceSnapshot.snapshot->sources.end(), [](const auto& source)
        { return source.projectRelativePath == std::filesystem::path("Assets/Door.asset.json"); }),
        sourceSnapshot.snapshot->sources.end());
    std::map<std::filesystem::path, std::string> sourceBytes;
    for (const auto& entry : std::filesystem::recursive_directory_iterator(
             StarterArenaProject().parent_path()))
    {
        if (!entry.is_regular_file()) continue;
        const auto relative = std::filesystem::relative(
            entry.path(), StarterArenaProject().parent_path());
        if (*relative.begin() == std::filesystem::path("Build")) continue;
        sourceBytes.emplace(entry.path(), ReadFile(entry.path()));
    }
    const auto result = SagaEditor::PlayPreparationPipeline{}.Prepare(workspace,
        {"preparation-contract", RuntimeExecutable(), {},
         [&](std::string_view stage) { progress.emplace_back(stage); }, {}});

    ASSERT_TRUE(result.passed) << (result.diagnostics.empty() ? "" :
        result.diagnostics.front().code + ": " + result.diagnostics.front().message);
    EXPECT_FALSE(result.cancelled);
    EXPECT_FALSE(result.stale);
    EXPECT_TRUE(std::filesystem::is_regular_file(result.canonicalManifestPath));
    EXPECT_TRUE(std::filesystem::is_regular_file(result.localEnvelopePath));
    EXPECT_TRUE(SagaRuntime::Play::IsSha256(result.canonicalManifestHash));
    EXPECT_EQ(progress.back(), "Prepared");
    EXPECT_NE(std::find(progress.begin(), progress.end(), "ValidateProject"), progress.end());
    EXPECT_NE(std::find(progress.begin(), progress.end(), "VerifyingPackages"), progress.end());
    EXPECT_EQ(std::find(progress.begin(), progress.end(), "ResolvingPackages"), progress.end());
    EXPECT_EQ(ReadFile(lockPath), lockBefore);
    for (const auto& [path, bytes] : sourceBytes)
        EXPECT_EQ(ReadFile(path), bytes) << path;
    for (const auto& [name, hash] : result.canonicalHashes)
    {
        EXPECT_FALSE(name.empty());
        EXPECT_TRUE(SagaRuntime::Play::IsSha256(hash)) << name << "=" << hash;
    }
}

TEST(PlayPreparationPipelineTests, ArenaRushPublishesContractOnlyFoundation)
{
    SagaEditor::EditorDocumentWorkspace workspace;
    ASSERT_TRUE(workspace.OpenProject(ArenaRushProject()));
    const auto sessionRoot = ArenaRushProject().parent_path() /
        "Build/Editor/Play/arena-rush-contract-foundation";
    std::error_code ignored;
    std::filesystem::remove_all(sessionRoot, ignored);

    const auto result = SagaEditor::PlayPreparationPipeline{}.Prepare(
        workspace,
        {"arena-rush-contract-foundation", RuntimeExecutable(), {}, {}, {}});

    ASSERT_TRUE(result.passed) << (result.diagnostics.empty() ? "" :
        result.diagnostics.front().code + ": " + result.diagnostics.front().message);
    EXPECT_TRUE(std::filesystem::is_regular_file(result.canonicalManifestPath));
    EXPECT_TRUE(std::filesystem::is_regular_file(
        ArenaRushProject().parent_path() /
        "Build/Editor/Scripting/Artifacts/manifests/current.json"));
}

TEST(PlayPreparationPipelineTests, ProjectWithoutScriptsInputOrUiPreparesALaunch)
{
    // The Empty template has a scene and nothing else: no scripts, no input map, no UI.
    const auto parent = std::filesystem::temp_directory_path() / ("saga-play-empty-" +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    const auto root = parent / "EmptyProject";
    std::filesystem::create_directories(parent);
    const auto product = std::filesystem::path(SAGA_BUILD_ROOT) / "bin/Saga";
    SagaEditor::EditorDocumentWorkspace workspace(
        std::make_shared<SagaEditor::SagaProjectKitClient>(
            SagaEditor::ResolveEditorToolchain(product).managedRuntime,
            std::chrono::minutes(2)));
    const auto created = workspace.CreateProject(SagaEditor::MakeProjectTemplateRequest(
        SagaEditor::ProjectTemplateId::Empty, root, "Empty Project", product));
    ASSERT_TRUE(created.passed) << (created.diagnostics.empty() ? "" :
        created.diagnostics.front().code + ": " + created.diagnostics.front().message);
    ASSERT_TRUE(workspace.Scripts().empty());
    const auto result = SagaEditor::PlayPreparationPipeline{}.Prepare(
        workspace, {"empty-project-play", RuntimeExecutable(), {}, {}, {}});

    ASSERT_TRUE(result.passed) << (result.diagnostics.empty() ? "" :
        result.diagnostics.front().code + ": " + result.diagnostics.front().message);
    const auto launch = ReadJson(result.canonicalManifestPath);
    EXPECT_TRUE(launch.at("artifacts").contains("scene"));
    EXPECT_FALSE(launch.at("artifacts").contains("input"));
    EXPECT_FALSE(launch.at("artifacts").contains("uiSet"));
    EXPECT_FALSE(launch.at("artifacts").contains("audioSet"));
    EXPECT_FALSE(result.canonicalHashes.contains("input"));
    EXPECT_FALSE(result.canonicalHashes.contains("uiSet"));
    EXPECT_FALSE(result.canonicalHashes.contains("audioSet"));
    std::error_code ignored;
    std::filesystem::remove_all(parent, ignored);
}

TEST(PlayPreparationPipelineTests, LockMutationAtPublicationBarrierCannotReplaceLaunch)
{
    const auto root = std::filesystem::temp_directory_path() / ("saga-play-lock-race-" +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    CopyProjectTree(StarterArenaProject().parent_path(), root, {"Build/Editor"});
    const auto projectPath = root / "StarterArena.sagaproj";
    SagaEditor::EditorDocumentWorkspace workspace;
    ASSERT_TRUE(workspace.OpenProject(projectPath));
    const auto launchPath = root / "Build/Editor/Play/lock-race/launch/runtime-launch-v1.json";
    std::filesystem::create_directories(launchPath.parent_path());
    const std::string previous = "previous-current-launch\n";
    std::ofstream(launchPath, std::ios::binary | std::ios::trunc) << previous;
    const auto lockPath = root / "SagaPackage.lock";

    SagaEditor::PlayPreparationRequest request{"lock-race", RuntimeExecutable(), {}, {}, {}};
    request.beforeLaunchPublication = [&]
    {
        std::ofstream(lockPath, std::ios::binary | std::ios::app) << " ";
    };
    const auto result = SagaEditor::PlayPreparationPipeline{}.Prepare(workspace, request);

    EXPECT_FALSE(result.passed);
    EXPECT_TRUE(result.stale);
    ASSERT_FALSE(result.diagnostics.empty());
    EXPECT_EQ(result.diagnostics.front().code, "Play.Prepare.StaleSource");
    EXPECT_EQ(ReadFile(launchPath), previous);
    std::filesystem::remove_all(root);
}

TEST(PlayPreparationPipelineTests, RuntimeBridgeMutationAtPublicationBarrierCannotReplaceLaunch)
{
    const auto root = std::filesystem::temp_directory_path() / ("saga-play-bridge-race-" +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    CopyProjectTree(StarterArenaProject().parent_path(), root, {"Build/Editor"});
    SagaEditor::EditorDocumentWorkspace workspace;
    ASSERT_TRUE(workspace.OpenProject(root / "StarterArena.sagaproj"));
    const auto launchPath = root / "Build/Editor/Play/bridge-race/launch/runtime-launch-v1.json";
    std::filesystem::create_directories(launchPath.parent_path());
    const std::string previous = "previous-current-launch\n";
    std::ofstream(launchPath, std::ios::binary | std::ios::trunc) << previous;
    std::ifstream currentInput(root / "Build/Packages/manifests/current.json");
    const auto current = nlohmann::json::parse(currentInput);
    const auto generation = root / "Build/Packages/generations" /
        SagaEditor::GenerationDirectoryName(current.at("generationId").get<std::string>());
    std::ifstream referencesInput(generation / "csharp_references_v1.json");
    const auto references = nlohmann::json::parse(referencesInput);
    const auto bridgePath = generation /
        references.at("references").at(0).at("resolvedAssemblyLogicalPath").get<std::string>();

    SagaEditor::PlayPreparationRequest request{"bridge-race", RuntimeExecutable(), {}, {}, {}};
    request.beforeLaunchPublication = [&]
    {
        std::ofstream(bridgePath, std::ios::binary | std::ios::app) << "x";
    };
    const auto result = SagaEditor::PlayPreparationPipeline{}.Prepare(workspace, request);

    EXPECT_FALSE(result.passed);
    EXPECT_TRUE(result.stale);
    ASSERT_FALSE(result.diagnostics.empty());
    EXPECT_EQ(result.diagnostics.front().code, "Play.Prepare.StaleDependency");
    EXPECT_EQ(ReadFile(launchPath), previous);
    // Windows cannot delete files that are still open.
    currentInput.close();
    referencesInput.close();
    workspace.Close();
    std::filesystem::remove_all(root);
}

TEST(PlaySourceSnapshotTests, CloseReplacementAndDocumentDestructionInvalidateFenceSafely)
{
    const auto [root, client] = SnapshotFixture();
    SagaEditor::PlaySourceSnapshot snapshot;
    {
        SagaEditor::EditorDocumentWorkspace workspace(client);
        ASSERT_TRUE(workspace.OpenProject(root / "Project.sagaproj"));
        const auto captured = SagaEditor::CapturePlaySourceSnapshot(workspace, "lifetime");
        ASSERT_TRUE(captured.Succeeded());
        snapshot = *captured.snapshot;
        workspace.Close();
        ASSERT_FALSE(SagaEditor::VerifyPlaySourceSnapshot(snapshot).empty());
        ASSERT_TRUE(workspace.OpenProject(root / "Project.sagaproj"));
    }
    EXPECT_FALSE(SagaEditor::VerifyPlaySourceSnapshot(snapshot).empty());
    std::filesystem::remove_all(root);
}

TEST(PlaySourceSnapshotTests, MutationAndSaveAllInvalidateCapturedWorkspaceGeneration)
{
    const auto [root, client] = SnapshotFixture();
    SagaEditor::EditorDocumentWorkspace workspace(client);
    ASSERT_TRUE(workspace.OpenProject(root / "Project.sagaproj"));
    const auto captured = SagaEditor::CapturePlaySourceSnapshot(workspace, "save-all");
    ASSERT_TRUE(captured.Succeeded());
    ASSERT_TRUE(workspace.Scripts().front()->ReplaceText("public class Changed {}\n"));
    ASSERT_TRUE(workspace.SaveAll());
    const auto stale = SagaEditor::VerifyPlaySourceSnapshot(*captured.snapshot);
    ASSERT_FALSE(stale.empty());
    EXPECT_EQ(stale.front().code, "Play.Prepare.StaleSource");
    std::filesystem::remove_all(root);
}

TEST(PlayPreparationPipelineTests, WorkspaceAndSavedSnapshotPublishIdenticalCanonicalArtifacts)
{
    const auto parent = std::filesystem::temp_directory_path() / ("saga-play-parity-" +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    const auto editorRoot = CleanStarterCopy(parent, "editor");
    const auto snapshotRoot = CleanStarterCopy(parent, "snapshot");
    SagaEditor::EditorDocumentWorkspace editorWorkspace;
    SagaEditor::EditorDocumentWorkspace snapshotWorkspace;
    ASSERT_TRUE(editorWorkspace.OpenProject(editorRoot / "StarterArena.sagaproj"));
    ASSERT_TRUE(snapshotWorkspace.OpenProject(snapshotRoot / "StarterArena.sagaproj"));
    constexpr std::string_view session = "fixed-source-parity";
    const auto captured = SagaEditor::CapturePlaySourceSnapshot(snapshotWorkspace,
        std::string(session));
    ASSERT_TRUE(captured.Succeeded());

    const SagaEditor::PlayPreparationPipeline pipeline;
    const SagaEditor::PlayPreparationRequest request{std::string(session),
        RuntimeExecutable(), {}, {}, {}};
    const auto editor = pipeline.Prepare(editorWorkspace, request);
    const auto snapshot = pipeline.Prepare(*captured.snapshot, request);
    ASSERT_TRUE(editor.passed) << (editor.diagnostics.empty() ? "" :
        editor.diagnostics.front().code + ": " + editor.diagnostics.front().message + " " +
        editor.diagnostics.front().path.string());
    ASSERT_TRUE(snapshot.passed) << (snapshot.diagnostics.empty() ? "" :
        snapshot.diagnostics.front().code + ": " + snapshot.diagnostics.front().message);

    EXPECT_EQ(editor.canonicalManifestHash, snapshot.canonicalManifestHash);
    EXPECT_EQ(editor.canonicalHashes, snapshot.canonicalHashes);
    EXPECT_EQ(ReadFile(editor.canonicalManifestPath), ReadFile(snapshot.canonicalManifestPath));
    EXPECT_EQ(ReadFile(editorRoot / "SagaPackage.lock"),
              ReadFile(snapshotRoot / "SagaPackage.lock"));
    EXPECT_EQ(ArtifactHashes(editorRoot / "Build/Editor/Scripting/Artifacts/manifests/current.json"),
              ArtifactHashes(snapshotRoot / "Build/Editor/Scripting/Artifacts/manifests/current.json"));
    EXPECT_EQ(ArtifactHashes(editor.buildRoot / "Content/manifests/current.json"),
              ArtifactHashes(snapshot.buildRoot / "Content/manifests/current.json"));
    std::filesystem::remove_all(parent);
}

TEST(PlayPreparationPipelineTests, InputDisplayLabelChangeLeavesUnrelatedArtifactsStable)
{
    const auto parent = std::filesystem::temp_directory_path() / ("saga-play-input-variant-" +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    const auto eRoot = CleanStarterCopy(parent, "e");
    const auto fRoot = CleanStarterCopy(parent, "f");
    const auto fInputPath = fRoot / "Input/Input.saga.json";
    auto fInput = ReadJson(fInputPath);
    auto& binding = fInput.at("actions").at(0).at("bindings").at(0);
    binding["control"] = "F";
    binding["displayName"] = "Keyboard F";
    std::ofstream(fInputPath, std::ios::binary | std::ios::trunc) << fInput.dump(2) << '\n';

    SagaEditor::EditorDocumentWorkspace eWorkspace;
    SagaEditor::EditorDocumentWorkspace fWorkspace;
    ASSERT_TRUE(eWorkspace.OpenProject(eRoot / "StarterArena.sagaproj"));
    ASSERT_TRUE(fWorkspace.OpenProject(fRoot / "StarterArena.sagaproj"));
    constexpr std::string_view session = "fixed-input-variant";
    const SagaEditor::PlayPreparationRequest request{std::string(session),
        RuntimeExecutable(), {}, {}, {}};
    const SagaEditor::PlayPreparationPipeline pipeline;
    const auto eResult = pipeline.Prepare(eWorkspace, request);
    const auto fResult = pipeline.Prepare(fWorkspace, request);
    ASSERT_TRUE(eResult.passed) << (eResult.diagnostics.empty() ? "" :
        eResult.diagnostics.front().code + ": " + eResult.diagnostics.front().message + " " +
        eResult.diagnostics.front().path.string());
    ASSERT_TRUE(fResult.passed) << (fResult.diagnostics.empty() ? "" :
        fResult.diagnostics.front().code + ": " + fResult.diagnostics.front().message);

    std::vector<std::string> changed;
    for (const auto& [name, hash] : eResult.canonicalHashes)
        if (fResult.canonicalHashes.at(name) != hash) changed.push_back(name);
    EXPECT_EQ(changed, (std::vector<std::string>{"input", "launchManifest"}));
    EXPECT_EQ(eResult.canonicalHashes.at("uiSet"), fResult.canonicalHashes.at("uiSet"));
    EXPECT_EQ(ArtifactHashes(eRoot / "Build/Editor/Scripting/Artifacts/manifests/current.json"),
              ArtifactHashes(fRoot / "Build/Editor/Scripting/Artifacts/manifests/current.json"));
    for (const auto& [name, hash] : eResult.canonicalHashes)
        RecordProperty("e_" + name, hash);
    for (const auto& [name, hash] : fResult.canonicalHashes)
        RecordProperty("f_" + name, hash);

    const auto eInput = ReadJson(ArtifactPath(
        eResult.buildRoot / "Content/manifests/current.json", "starter-arena.input"));
    const auto fInputArtifact = ReadJson(ArtifactPath(
        fResult.buildRoot / "Content/manifests/current.json", "starter-arena.input"));
    EXPECT_EQ(eInput.at("payload").at("actions").at(0).at("bindings").at(0).at("displayLabel"), "E");
    EXPECT_EQ(fInputArtifact.at("payload").at("actions").at(0).at("bindings").at(0).at("displayLabel"), "F");
    std::filesystem::remove_all(parent);
}

// A sample whose scripts do not compile breaks Play and Export for every
// project made from it, so each shipped sample with a package lock must
// compile.
TEST(PlayPreparationPipelineTests, EverySampleWithAPackageLockCompilesItsScripts)
{
    const auto toolchain = SagaEditor::DiscoverScriptAnalysisToolchain();
    std::size_t checked = 0;
    for (const auto& sample : std::filesystem::directory_iterator(TestSourceRoot() / "Samples"))
    {
        if (!sample.is_directory()) continue;
        if (!std::filesystem::is_regular_file(sample.path() / "SagaPackage.lock")) continue;
        std::filesystem::path manifest;
        for (const auto& entry : std::filesystem::directory_iterator(sample.path()))
            if (entry.path().extension() == ".sagaproj") manifest = entry.path();
        if (manifest.empty()) continue;

        SagaEditor::EditorDocumentWorkspace workspace;
        ASSERT_TRUE(workspace.OpenProject(manifest)) << manifest;
        if (workspace.Scripts().empty()) continue;
        const auto result = SagaEditor::ScriptAnalysisCoordinator(toolchain).Analyze(workspace);
        std::string problems;
        for (const auto& diagnostic : result.diagnostics)
            problems += "\n  " + diagnostic.code + ": " + diagnostic.message;
        EXPECT_TRUE(result.passed) << sample.path().filename().string() << problems;
        ++checked;
    }
    EXPECT_GE(checked, 1U);
}
