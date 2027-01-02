// SPDX-License-Identifier: MPL-2.0

#include "SagaRuntime/Play/RuntimePlayContracts.hpp"
#include "RuntimePlayContractsTestsSupport.h"
#include "SagaRuntime/Play/ExportRunPaths.hpp"

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <chrono>
#include <algorithm>
#include <fstream>
#include <iterator>
using namespace RuntimePlayContractsTestsSupport;

namespace
{
using namespace SagaRuntime::Play;

TEST(RuntimePlayContracts, IsolatedRunAcceptsOnlyANewDirectoryOrAnEarlyStop)
{
    const std::string id(32, 'a');
    EXPECT_FALSE(ExportRunPaths::ForId("../" + id));
    EXPECT_FALSE(ExportRunPaths::ForId(id + "0"));
    EXPECT_FALSE(ExportRunPaths::ForId(std::string(32, 'A')));
    EXPECT_FALSE(ExportRunPaths::ForId(""));
    const auto generated = ExportRunPaths::ForId(id);
    ASSERT_TRUE(generated);
    EXPECT_EQ(generated->directory.filename(), "Saga-export-" + id);
    const auto root = Temporary("export-run");
    ExportRunPaths paths{root, root / "ready.json", root / "result.json", root / "stop.json", root / "game.log"};
    EXPECT_FALSE(paths.CanStart());
    ASSERT_TRUE(std::filesystem::create_directory(root));
    EXPECT_TRUE(paths.CanStart());
    Write(paths.stop, "{}");
    EXPECT_TRUE(paths.CanStart());
    Write(paths.result, "{}");
    EXPECT_FALSE(paths.CanStart());
    std::filesystem::remove_all(root);
}

CanonicalRuntimeLaunchManifest Launch()
{
    const auto hash = "sha256:" + std::string(64, 'a');
    CanonicalRuntimeLaunchManifest manifest;
    manifest.projectId = "project";
    manifest.projectHash = hash;
    manifest.playSessionId = "session";
    manifest.scene = {"scene", hash};
    manifest.input = {"input", hash};
    manifest.scriptAssembly = {"scripts.assembly", hash};
    manifest.scriptRuntimeConfig = {"scripts.runtime-config", hash};
    manifest.scriptAssemblyManifest = {"scripts.assembly-manifest", hash};
    manifest.scriptReferenceManifest = {"scripts.reference-manifest", hash};
    manifest.behaviors = {"scripts.behaviors", hash};
    manifest.namedActions = {"scripts.named-actions", hash};
    manifest.capabilities = {"scripts.capabilities", hash};
    manifest.packageGeneration = {"packages", hash};
    manifest.packageGraphHash = hash;
    manifest.scriptSourceRevision = hash;
    manifest.scriptSourceSetHash = hash;
    manifest.runtimeBridge = {"runtime.bridge", hash,
                              "NativeCallbackTable.v20+NamedAction.v1",
                              "net10.0", "0.0.11", "TrustedEngineDistribution"};
    manifest.requiredRuntimeCapabilities = {"World.Transform.ReadWrite"};
    manifest.toolVersions = {{"sagapack", "0.0.11"}, {"sagascript", "0.0.11"}};
    return manifest;
}

std::string RuntimeResultBytes(std::string session = "session",
                               std::string manifestHash = "sha256:" + std::string(64, 'a'),
                               std::string status = "Succeeded", int exitCode = 0)
{
    CanonicalGameplayState gameplay;
    gameplay.scenarioIdentity = "project";
    gameplay.completionPoint = "Completed";
    gameplay.collectibles = {{"core-a", "Collected"}, {"core-b", "Active"}};
    gameplay.phases = {"PreStart", "Running", "Won"};
    gameplay.score = 10;
    gameplay.activeCollectibles = 1;
    gameplay.objectiveMatchResult = "ChallengeAccepted";
    gameplay.packageGenerationId = "generation";
    gameplay.packageGenerationHash = "sha256:" + std::string(64, 'b');
    gameplay.packageGraphHash = "sha256:" + std::string(64, 'c');
    gameplay.activeImplementationIdentity = "project-scripts";
    const auto gameplayBytes = SerializeCanonicalGameplayState(gameplay);
    return Json({{"canonicalGameplayState", gameplayBytes},
        {"canonicalGameplayStateHash", Sha256Bytes(gameplayBytes)},
        {"canonicalLaunchManifestHash", std::move(manifestHash)},
        {"crashArtifactPath", nullptr}, {"exitClassification", "Completed"},
        {"exitCode", exitCode}, {"framesExecuted", 350},
        {"interactionActionCount", 2}, {"logPath", "runtime.log"},
        {"observedState", {{"transition", "ClosedOpenClosed"}}},
        {"playSessionId", std::move(session)}, {"runtimeDiagnostics", Json::array()},
        {"schemaVersion", 1}, {"shutdownClassification", "Clean"},
        {"startupDiagnostics", Json::array()}, {"status", std::move(status)}}).dump(2) + "\n";
}

TEST(ContentPackTests, LoadsWithoutLooseFilesAndRejectsCorruptOrUnboundBytes)
{
    const auto root = Temporary("packed");
    const auto objects = root / "Content/objects";
    const auto file = root / "Content.pak";
    const auto scene = ArtifactBytes("game.scene", "runtime.scene", ScenePayload());
    const auto hash = Sha256Bytes(scene);
    const auto path = objects / (hash.substr(7) + ".json");
    const auto otherHash = Sha256Bytes("other");
    const auto other = objects / (otherHash.substr(7) + ".json");
    Write(path, scene);
    Write(other, "other");
    const auto index = ContentPack::Write(file, objects, {hash, otherHash, hash});
    ASSERT_TRUE(IsSha256(index));
    EXPECT_TRUE(ContentPack::Write(root / "cancelled.pak", objects, {hash}, [] { return true; }).empty());
    EXPECT_FALSE(std::filesystem::exists(root / "cancelled.pak"));
    EXPECT_EQ(index, ContentPack::Write(root / "copy.pak", objects, {otherHash, hash}));
    EXPECT_FALSE(ContentPack::Open(file, objects, Sha256Bytes("wrong index")));
    const auto pack = ContentPack::Open(file, objects, index);
    ASSERT_TRUE(pack);
    EXPECT_EQ(pack->Count(), 2U);
    std::filesystem::remove_all(objects);
    ASSERT_TRUE(LoadRuntimeSceneArtifact(path, pack.get()).Succeeded());
    EXPECT_FALSE(LoadRuntimeSceneArtifact(path).Succeeded());
    std::error_code error;
    EXPECT_EQ(pack->Read(other, error), "other");
    EXPECT_FALSE(error);
    EXPECT_TRUE(pack->Read(objects / ".." / path.filename(), error).empty());
    EXPECT_TRUE(error);

    // A valid loose copy must never mask damage to the selected pack.
    Write(path, scene);
    Write(other, "other");
    const auto size = std::filesystem::file_size(file);
    {
        std::fstream out(file, std::ios::binary | std::ios::in | std::ios::out);
        out.seekp(-1, std::ios::end);
        out.put('\0');
        ASSERT_TRUE(out);
    }
    const auto changed = ContentPack::Open(file, objects, index);
    ASSERT_TRUE(changed);
    EXPECT_TRUE(changed->Read(hash > otherHash ? path : other, error).empty());
    EXPECT_TRUE(error);
    EXPECT_FALSE(changed->Read(hash > otherHash ? other : path, error).empty());
    EXPECT_FALSE(error);
    std::filesystem::resize_file(file, size + 1);
    EXPECT_FALSE(ContentPack::Open(file, objects, index));
    std::filesystem::resize_file(file, size - 1);
    EXPECT_FALSE(ContentPack::Open(file, objects, index));
    Write(file, "GCPACK01" + std::string(8, static_cast<char>(0xff)));
    EXPECT_FALSE(ContentPack::Open(file, objects, index));
    Write(path, "modified");
    EXPECT_TRUE(ContentPack::Write(file, objects, {hash}).empty());
    std::filesystem::remove_all(root);
}

TEST(RuntimeLaunchCompatibilityTests, WrongRuntimeBridgeAbiIsRejectedByRuntimeContract)
{
    auto launch = Launch();
    launch.runtimeBridge.abi = "NativeCallbackTable.v14+NamedAction.v1";
    const auto parsed = ParseCanonicalManifest(SerializeCanonical(launch));
    ASSERT_FALSE(parsed.Succeeded());
    EXPECT_TRUE(std::any_of(parsed.diagnostics.begin(), parsed.diagnostics.end(),
        [](const auto& diagnostic)
        { return diagnostic.code == "Runtime.Launch.RuntimeBridgeInvalid"; }));
}

TEST(RuntimeLaunchCompatibilityTests, AGameBuiltForAnotherContentVersionSaysWhichOne)
{
    auto launch = Launch();
    launch.runtimeBridge.runtimeCompatibility = "0.0.9";
    const auto parsed = ParseCanonicalManifest(SerializeCanonical(launch));
    ASSERT_FALSE(parsed.Succeeded());
    const auto found = std::find_if(parsed.diagnostics.begin(), parsed.diagnostics.end(),
        [](const auto& diagnostic) { return diagnostic.code == "Runtime.Launch.ContentVersionMismatch"; });
    ASSERT_NE(found, parsed.diagnostics.end());
    EXPECT_NE(found->message.find("0.0.9"), std::string::npos) << found->message;
    EXPECT_NE(found->message.find(std::string(kContentContractVersion)), std::string::npos) << found->message;
}

TEST(RuntimeLaunchCompatibilityTests, TheContentVersionIsTheSameEverywhereItIsWritten)
{
    // The tools write the version and the player reads it: one copy each,
    // and this test keeps them equal.
    const std::filesystem::path root(SAGA_SOURCE_ROOT);
    std::ifstream kit(root / "Tools" / "SagaProjectKit" / "Core" / "PackageCompatibility.cs");
    ASSERT_TRUE(kit.good());
    const std::string text((std::istreambuf_iterator<char>(kit)), std::istreambuf_iterator<char>());
    EXPECT_NE(text.find("RuntimeVersion = \"" + std::string(kContentContractVersion) + "\""), std::string::npos)
        << "PackageCompatibility.RuntimeVersion must be " << kContentContractVersion;
    for (const auto* package : {"com.saga.gameplay.foundation", "com.saga.net", "com.saga.physics",
                                "com.saga.foldlight", "com.saga.audio", "com.saga.microphone", "com.saga.camera",
                                "com.saga.webcam", "com.saga.animation", "com.saga.windows",
                                "com.saga.graphics", "com.saga.save", "com.saga.json", "com.saga.http",
                                "com.saga.clone", "com.saga.subscene", "com.saga.time", "com.saga.math", "com.saga.tween"})
        EXPECT_TRUE(std::filesystem::exists(root / "Engine" / "Distribution" / "Packages" / package /
            std::string(kContentContractVersion) / "package.json")) << package;
    // The packager has no copy of its own any more.
    for (const auto* file : {"ContentCompiler.cs", "AudioContentCompiler.cs", "UiContentCompiler.cs",
                             "ContentPublication.cs"})
    {
        std::ifstream source(root / "Tools" / "SagaPackager" / "src" / file);
        ASSERT_TRUE(source.good()) << file;
        const std::string code((std::istreambuf_iterator<char>(source)), std::istreambuf_iterator<char>());
        EXPECT_EQ(code.find("\"" + std::string(kContentContractVersion) + "\""), std::string::npos) << file;
    }
}

} // namespace

TEST(RuntimeLaunchManifestDeterminismTests, CanonicalBytesRoundTripAndRejectAbsoluteFields)
{
    const auto bytes = SerializeCanonical(Launch());
    const auto parsed = ParseCanonicalManifest(bytes, Sha256Bytes(bytes));
    ASSERT_TRUE(parsed.Succeeded());
    EXPECT_EQ(parsed.canonicalBytes, bytes);
    EXPECT_EQ(parsed.hash, Sha256Bytes(bytes));

    auto json = Json::parse(bytes);
    json["workingDirectory"] = "/tmp/escaped";
    const auto rejected = ParseCanonicalManifest(json.dump(2) + "\n");
    EXPECT_FALSE(rejected.Succeeded());
    EXPECT_EQ(rejected.diagnostics.front().code, "Runtime.Launch.ManifestSchemaInvalid");
}

TEST(RuntimeLaunchManifestDeterminismTests, PackageGraphChangesTheLaunchIdentity)
{
    auto launch = Launch();
    const auto original = ParseCanonicalManifest(SerializeCanonical(launch));
    ASSERT_TRUE(original.Succeeded());

    // Keep the generation and session unchanged to isolate the package graph.
    launch.packageGraphHash = "sha256:" + std::string(64, 'b');
    const auto bytes = SerializeCanonical(launch);
    const auto changed = ParseCanonicalManifest(bytes);
    ASSERT_TRUE(changed.Succeeded());
    EXPECT_EQ(changed.manifest->packageGraphHash, launch.packageGraphHash);
    EXPECT_NE(changed.hash, original.hash);

    const auto stale = ParseCanonicalManifest(bytes, original.hash);
    EXPECT_FALSE(stale.Succeeded());
    ASSERT_FALSE(stale.diagnostics.empty());
    EXPECT_EQ(stale.diagnostics.front().code, "Runtime.Launch.ManifestHashMismatch");
}

TEST(RuntimeLaunchManifestDeterminismTests, SchemaThreePinsGenericBehaviorCatalogs)
{
    auto launch = Launch();
    const auto hash = "sha256:" + std::string(64, 'b');
    launch.schemaVersion = 3;
    launch.uiSet = {"ui", hash};
    launch.behaviorModules = {"behavior.modules", hash};
    launch.behaviorArtifacts = {"behavior.artifacts", hash};
    const auto bytes = SerializeCanonical(launch);
    const auto parsed = ParseCanonicalManifest(bytes, Sha256Bytes(bytes));
    ASSERT_TRUE(parsed.Succeeded());
    EXPECT_EQ(parsed.manifest->behaviorModules.logicalId, "behavior.modules");
    EXPECT_EQ(parsed.manifest->behaviorArtifacts.logicalId, "behavior.artifacts");
}

TEST(RuntimeLaunchManifestDeterminismTests, SchemaFourPinsSemanticOperationCatalog)
{
    auto launch = Launch();
    const auto hash = "sha256:" + std::string(64, 'c');
    launch.schemaVersion = 4;
    launch.uiSet = {"ui", hash};
    launch.behaviorModules = {"behavior.modules", hash};
    launch.behaviorArtifacts = {"behavior.artifacts", hash};
    launch.apiOperations = {"api.operations", hash};
    const auto parsed = ParseCanonicalManifest(SerializeCanonical(launch));
    ASSERT_TRUE(parsed.Succeeded());
    EXPECT_EQ(parsed.manifest->apiOperations.logicalId, "api.operations");
}

TEST(RuntimeLaunchManifestDeterminismTests, ProjectWithoutInputOrUiLaunchesWithoutThem)
{
    auto launch = Launch();
    const auto hash = "sha256:" + std::string(64, 'd');
    launch.schemaVersion = 4;
    launch.input = {};
    launch.behaviorModules = {"behavior.modules", hash};
    launch.behaviorArtifacts = {"behavior.artifacts", hash};
    launch.apiOperations = {"api.operations", hash};
    const auto bytes = SerializeCanonical(launch);
    const auto json = Json::parse(bytes);
    EXPECT_FALSE(json["artifacts"].contains("input"));
    EXPECT_FALSE(json["artifacts"].contains("uiSet"));
    const auto parsed = ParseCanonicalManifest(bytes, Sha256Bytes(bytes));
    ASSERT_TRUE(parsed.Succeeded()) << parsed.diagnostics.front().code;
    EXPECT_TRUE(parsed.manifest->input.logicalId.empty());
    EXPECT_TRUE(parsed.manifest->uiSet.logicalId.empty());

    auto halfPresent = json;
    halfPresent["artifacts"]["uiSet"] = {{"hash", ""}, {"logicalId", ""}};
    EXPECT_FALSE(ParseCanonicalManifest(halfPresent.dump()).Succeeded())
        << "an absent artifact is left out, not written empty";
}

TEST(RuntimeLaunchManifestDeterminismTests, SoundBanksAreOptionalInEverySchema)
{
    const auto hash = "sha256:" + std::string(64, 'e');
    for (const std::uint32_t schema : {1u, 2u})
    {
        auto launch = Launch();
        launch.schemaVersion = schema;
        // A game without sound banks keeps the bytes it had before sound existed.
        const auto silent = SerializeCanonical(launch);
        EXPECT_FALSE(Json::parse(silent)["artifacts"].contains("audioSet"));
        launch.audioSet = {"audio.banks", hash};
        const auto bytes = SerializeCanonical(launch);
        EXPECT_NE(bytes, silent);
        const auto parsed = ParseCanonicalManifest(bytes, Sha256Bytes(bytes));
        ASSERT_TRUE(parsed.Succeeded()) << parsed.diagnostics.front().code;
        EXPECT_EQ(parsed.manifest->audioSet.logicalId, "audio.banks");
        EXPECT_EQ(parsed.manifest->audioSet.hash, hash);
    }
}

TEST(RuntimeAudioSetArtifactTests, LoadsBanksAndClipsAndRejectsAChangedClip)
{
    const auto root = Temporary("audio");
    const std::string bank = R"({"version":1,"events":{"door.open":{"clips":["open.wav"]}}})";
    const std::string clip = "RIFF-not-really-a-wave";
    const auto folder = std::string("audio/generations/0123456789abcdef/resources/Content/Audio/");
    Write(root / (folder + "door.bank.json"), bank);
    Write(root / (folder + "open.wav"), clip);
    const Json payload = {
        {"aggregateManifestHash", "sha256:" + std::string(64, '2')},
        {"banks", Json::array({{{"bankId", "game.sounds"}, {"hash", Sha256Bytes(bank)},
                                {"path", folder + "door.bank.json"}}})},
        {"clips", Json::array({{{"hash", Sha256Bytes(clip)}, {"path", folder + "open.wav"}}})},
        {"events", Json::array({"door.open"})},
        {"schemaVersion", 1},
        {"tool", {{"name", "sagapack"}, {"version", "0.0.11"}}},
    };
    const auto artifact = root / "objects" / "audio.json";
    Write(artifact, ArtifactBytes("audio.banks", "runtime.audio-set", payload));
    const auto loaded = LoadRuntimeAudioSetArtifact(artifact);
    ASSERT_TRUE(loaded.Succeeded()) << loaded.diagnostics.front().code;
    ASSERT_EQ(loaded.value->banks.size(), 1u);
    EXPECT_EQ(loaded.value->banks.front().bankId, "game.sounds");
    EXPECT_EQ(loaded.value->banks.front().path, root / (folder + "door.bank.json"));
    EXPECT_EQ(loaded.value->events, std::vector<std::string>{"door.open"});

    Write(root / (folder + "open.wav"), clip + "!");
    const auto changed = LoadRuntimeAudioSetArtifact(artifact);
    ASSERT_FALSE(changed.Succeeded());
    EXPECT_EQ(changed.diagnostics.front().code, "Runtime.Audio.ResourceHashMismatch");

    auto escaping = payload;
    escaping["clips"][0]["path"] = "../outside.wav";
    Write(artifact, ArtifactBytes("audio.banks", "runtime.audio-set", escaping));
    EXPECT_FALSE(LoadRuntimeAudioSetArtifact(artifact).Succeeded());
    std::error_code ignored;
    std::filesystem::remove_all(root, ignored);
}

TEST(RuntimeLaunchManifestDeterminismTests, SingleSceneLaunchHasNoSceneList)
{
    const auto bytes = SerializeCanonical(Launch());
    const auto json = Json::parse(bytes);
    EXPECT_FALSE(json.contains("sceneName"));
    EXPECT_FALSE(json.contains("otherScenes"));
    const auto parsed = ParseCanonicalManifest(bytes, Sha256Bytes(bytes));
    ASSERT_TRUE(parsed.Succeeded());
    EXPECT_TRUE(parsed.manifest->otherScenes.empty());

    auto named = Launch();
    named.sceneName = "Level1";
    const auto namedParsed = ParseCanonicalManifest(SerializeCanonical(named));
    ASSERT_TRUE(namedParsed.Succeeded());
    EXPECT_EQ(namedParsed.manifest->sceneName, "Level1");
}

TEST(RuntimeLaunchManifestDeterminismTests, SeveralScenesRoundTripInStableOrder)
{
    const auto hash = "sha256:" + std::string(64, 'e');
    auto launch = Launch();
    launch.sceneName = "Level1";
    launch.otherScenes = {{{"menu.scene", hash}, "Menu"}, {{"level-2.scene", hash}, "Level2"}};
    const auto bytes = SerializeCanonical(launch);
    const auto parsed = ParseCanonicalManifest(bytes, Sha256Bytes(bytes));
    ASSERT_TRUE(parsed.Succeeded()) << parsed.diagnostics.front().code;
    EXPECT_EQ(parsed.manifest->sceneName, "Level1");
    ASSERT_EQ(parsed.manifest->otherScenes.size(), 2U);
    EXPECT_EQ(parsed.manifest->otherScenes[0].artifact.logicalId, "level-2.scene");
    EXPECT_EQ(parsed.manifest->otherScenes[0].artifact.hash, hash);
    EXPECT_EQ(parsed.manifest->otherScenes[0].name, "Level2");
    EXPECT_EQ(parsed.manifest->otherScenes[1].name, "Menu");
    std::swap(launch.otherScenes[0], launch.otherScenes[1]);
    EXPECT_EQ(SerializeCanonical(launch), bytes);
}

TEST(RuntimeLaunchManifestDeterminismTests, RejectsBrokenSceneLists)
{
    const auto hash = "sha256:" + std::string(64, 'e');
    auto launch = Launch();
    launch.sceneName = "Level1";
    launch.otherScenes = {{{launch.scene.logicalId, hash}, "Again"}};
    EXPECT_FALSE(ParseCanonicalManifest(SerializeCanonical(launch)).Succeeded())
        << "the start scene is not also another scene";
    launch.otherScenes = {{{"level-2.scene", "not-a-hash"}, "Level2"}};
    EXPECT_FALSE(ParseCanonicalManifest(SerializeCanonical(launch)).Succeeded());
    launch.otherScenes = {{{"level-2.scene", hash}, ""}};
    EXPECT_FALSE(ParseCanonicalManifest(SerializeCanonical(launch)).Succeeded());
    launch.otherScenes = {{{"level-2.scene", hash}, "Level2"}};
    launch.sceneName.clear();
    EXPECT_FALSE(ParseCanonicalManifest(SerializeCanonical(launch)).Succeeded());
}

TEST(GameScreenSettingsTests, AProjectWithoutScreenSettingsPlaysAsBefore)
{
    std::string problem;
    const auto screen = ParseGameScreenSettings("{}", problem);
    ASSERT_TRUE(screen) << problem;
    EXPECT_EQ(*screen, GameScreenSettings{});
    EXPECT_EQ(screen->width, 1280U);
    EXPECT_EQ(screen->height, 720U);
    EXPECT_EQ(screen->scaling, GameScreenScaling::Fill);
    EXPECT_EQ(screen->window, GameWindowMode::Windowed);
    EXPECT_TRUE(screen->resizable);
    EXPECT_FALSE(Json::parse(SerializeCanonical(Launch())).contains("screen"));
}

TEST(GameScreenSettingsTests, ReadsEveryFieldAndWritesThemBack)
{
    std::string problem;
    const auto screen = ParseGameScreenSettings(
        R"({"height":1920,"resizable":false,"scaling":"keepAspect","width":1080,"window":"fullscreen"})",
        problem);
    ASSERT_TRUE(screen) << problem;
    EXPECT_EQ(screen->width, 1080U);
    EXPECT_EQ(screen->height, 1920U);
    EXPECT_EQ(screen->scaling, GameScreenScaling::KeepAspect);
    EXPECT_EQ(screen->window, GameWindowMode::Fullscreen);
    EXPECT_FALSE(screen->resizable);
    EXPECT_DOUBLE_EQ(screen->Aspect(), 1080.0 / 1920.0);
    const auto again = ParseGameScreenSettings(GameScreenSettingsJson(*screen), problem);
    ASSERT_TRUE(again);
    EXPECT_EQ(*again, *screen);
}

TEST(GameScreenSettingsTests, SaysWhatIsWrongWithBadSettings)
{
    std::string problem;
    EXPECT_FALSE(ParseGameScreenSettings(R"({"width":100})", problem));
    EXPECT_NE(problem.find("160"), std::string::npos) << problem;
    EXPECT_FALSE(ParseGameScreenSettings(R"({"height":1.5})", problem));
    EXPECT_FALSE(ParseGameScreenSettings(R"({"scaling":"stretch"})", problem));
    EXPECT_NE(problem.find("keepAspect"), std::string::npos);
    EXPECT_FALSE(ParseGameScreenSettings(R"({"window":true})", problem));
    EXPECT_FALSE(ParseGameScreenSettings(R"({"resizable":"yes"})", problem));
    EXPECT_FALSE(ParseGameScreenSettings(R"({"aspect":"16:9"})", problem));
    EXPECT_FALSE(ParseGameScreenSettings("[]", problem));
    EXPECT_FALSE(ParseGameScreenSettings("{", problem));
}

TEST(RuntimeLaunchManifestDeterminismTests, TheScreenTravelsWithTheLaunch)
{
    auto launch = Launch();
    GameScreenSettings screen;
    screen.width = 1920;
    screen.height = 1080;
    screen.scaling = GameScreenScaling::KeepAspect;
    launch.screen = screen;
    const auto bytes = SerializeCanonical(launch);
    const auto parsed = ParseCanonicalManifest(bytes, Sha256Bytes(bytes));
    ASSERT_TRUE(parsed.Succeeded()) << parsed.diagnostics.front().message;
    ASSERT_TRUE(parsed.manifest->screen);
    EXPECT_EQ(*parsed.manifest->screen, screen);

    // Only the full object the editor writes is canonical.
    auto json = Json::parse(bytes);
    json["screen"].erase("resizable");
    EXPECT_FALSE(ParseCanonicalManifest(json.dump(2) + "\n").Succeeded());
    json["screen"]["resizable"] = true;
    json["screen"]["width"] = 99999;
    const auto wrong = ParseCanonicalManifest(json.dump(2) + "\n");
    ASSERT_FALSE(wrong.Succeeded());
    EXPECT_TRUE(std::any_of(wrong.diagnostics.begin(), wrong.diagnostics.end(),
        [](const RuntimeDiagnostic& diagnostic) { return diagnostic.code == "Runtime.Launch.ScreenInvalid"; }));
}

TEST(RuntimeResultV1Tests, AcceptsSuccessfulSessionBoundResult)
{
    const auto hash = "sha256:" + std::string(64, 'a');
    const auto parsed = ParseRuntimeResultV1(RuntimeResultBytes("session", hash),
                                              "session", hash);
    ASSERT_TRUE(parsed.Valid());
    EXPECT_TRUE(parsed.result->Successful());
    EXPECT_EQ(parsed.result->framesExecuted, 350U);
    EXPECT_EQ(parsed.result->interactionActionCount, 2U);
}

TEST(CanonicalGameplayStateTests, RoundTripsExactSchemaAndRejectsHostMetadata)
{
    CanonicalGameplayState state;
    state.scenarioIdentity = "arena-rush";
    state.completionPoint = "DeterministicEndpoint";
    state.collectibles = {{"core-1", "Collected"}, {"core-2", "Respawned"}};
    state.phases = {"PreStart", "Running", "Won"};
    state.score = 100;
    state.activeCollectibles = 2;
    state.objectiveMatchResult = "Won";
    state.packageGenerationId = "generation";
    state.packageGenerationHash = "sha256:" + std::string(64, 'd');
    state.packageGraphHash = "sha256:" + std::string(64, 'e');
    state.activeImplementationIdentity = "project-scripts";
    const auto bytes = SerializeCanonicalGameplayState(state);
    const auto parsed = ParseCanonicalGameplayState(bytes, Sha256Bytes(bytes));
    ASSERT_TRUE(parsed.Valid());
    EXPECT_EQ(parsed.canonicalBytes, bytes);
    EXPECT_EQ(parsed.state->collectibles[1].collectibleId, "core-2");

    auto extra = Json::parse(bytes);
    extra["hostPath"] = "/tmp/not-semantic";
    EXPECT_FALSE(ParseCanonicalGameplayState(extra.dump(2) + "\n").Valid());
}

TEST(CanonicalGameplayStateTests, SerializesUnavailableIdentityAndScoreAsExplicitNull)
{
    const auto bytes = SerializeCanonicalGameplayState({});
    const auto json = Json::parse(bytes);
    EXPECT_TRUE(json["scenarioIdentity"].is_null());
    EXPECT_TRUE(json["score"].is_null());
    EXPECT_TRUE(json["packageGeneration"]["generationId"].is_null());
    const auto parsed = ParseCanonicalGameplayState(bytes, Sha256Bytes(bytes));
    ASSERT_TRUE(parsed.Valid());
    EXPECT_FALSE(parsed.state->scenarioIdentity.has_value());
}

TEST(RuntimeStartupReadyV1Tests, AcceptsCanonicalSessionBoundRecord)
{
    const auto hash = "sha256:" + std::string(64, 'a');
    const RuntimeStartupReadyV1 ready{1, "session", hash, "Ready"};
    const auto bytes = SerializeRuntimeStartupReadyV1(ready);
    const auto parsed = ParseRuntimeStartupReadyV1(bytes, "session", hash);
    ASSERT_TRUE(parsed.Valid());
    EXPECT_EQ(parsed.ready->playSessionId, "session");
    EXPECT_EQ(parsed.ready->canonicalLaunchManifestHash, hash);
}

TEST(RuntimeStartupReadyV1Tests, RejectsMissingMalformedAndUnsupportedRecords)
{
    const auto hash = "sha256:" + std::string(64, 'a');
    EXPECT_FALSE(ParseRuntimeStartupReadyV1({}, "session", hash).Valid());
    EXPECT_FALSE(ParseRuntimeStartupReadyV1("not-json", "session", hash).Valid());
    auto unsupported = Json::parse(SerializeRuntimeStartupReadyV1(
        {1, "session", hash, "Ready"}));
    unsupported["status"] = true;
    EXPECT_FALSE(ParseRuntimeStartupReadyV1(unsupported.dump(), "session", hash).Valid());
    unsupported["status"] = "Ready";
    unsupported["schemaVersion"] = "1";
    EXPECT_FALSE(ParseRuntimeStartupReadyV1(unsupported.dump(), "session", hash).Valid());
    unsupported["schemaVersion"] = 2;
    EXPECT_FALSE(ParseRuntimeStartupReadyV1(
        unsupported.dump(2) + "\n", "session", hash).Valid());
}

TEST(RuntimeStartupReadyV1Tests, RejectsWrongSessionAndCanonicalManifestHash)
{
    const auto hash = "sha256:" + std::string(64, 'a');
    const auto otherHash = "sha256:" + std::string(64, 'b');
    EXPECT_FALSE(ParseRuntimeStartupReadyV1(SerializeRuntimeStartupReadyV1(
        {1, "old-session", hash, "Ready"}), "session", hash).Valid());
    EXPECT_FALSE(ParseRuntimeStartupReadyV1(SerializeRuntimeStartupReadyV1(
        {1, "session", otherHash, "Ready"}), "session", hash).Valid());
}

TEST(RuntimeResultV1Tests, RejectsWrongSessionManifestMalformedAndUnsupportedSchema)
{
    const auto hash = "sha256:" + std::string(64, 'a');
    EXPECT_FALSE(ParseRuntimeResultV1(RuntimeResultBytes("old", hash), "current", hash).Valid());
    EXPECT_FALSE(ParseRuntimeResultV1(RuntimeResultBytes("session",
        "sha256:" + std::string(64, 'b')), "session", hash).Valid());
    EXPECT_FALSE(ParseRuntimeResultV1("not-json", "session", hash).Valid());
    auto unsupported = Json::parse(RuntimeResultBytes("session", hash));
    unsupported["schemaVersion"] = 2;
    EXPECT_FALSE(ParseRuntimeResultV1(unsupported.dump(2) + "\n", "session", hash).Valid());
    auto unknownClassification = Json::parse(RuntimeResultBytes("session", hash));
    unknownClassification["exitClassification"] = "Anything";
    EXPECT_FALSE(ParseRuntimeResultV1(
        unknownClassification.dump(2) + "\n", "session", hash).Valid());
}

TEST(RuntimeResultV1Tests, KeepsStructuredFailureValidButNotSuccessful)
{
    const auto hash = "sha256:" + std::string(64, 'a');
    const auto parsed = ParseRuntimeResultV1(
        RuntimeResultBytes("session", hash, "Failed", 17), "session", hash);
    ASSERT_TRUE(parsed.Valid());
    EXPECT_FALSE(parsed.result->Successful());
    EXPECT_EQ(parsed.result->exitCode, 17);
}

TEST(RuntimeResultV1Tests, RejectsNonCanonicalGameplayBytesEvenWithMatchingHash)
{
    const auto hash = "sha256:" + std::string(64, 'a');
    auto result = Json::parse(RuntimeResultBytes("session", hash));
    auto gameplay = result["canonicalGameplayState"].get<std::string>();
    gameplay.insert(gameplay.find('{') + 1, " ");
    result["canonicalGameplayState"] = gameplay;
    result["canonicalGameplayStateHash"] = Sha256Bytes(gameplay);
    const auto parsed = ParseRuntimeResultV1(result.dump(2) + "\n", "session", hash);
    ASSERT_FALSE(parsed.Valid());
    EXPECT_EQ(parsed.diagnostics.front().code, "Runtime.Result.GameplayStateInvalid");
}

TEST(RuntimeResultV1Tests, SuccessfulResultRequiresCompleteGameplayIdentity)
{
    const auto hash = "sha256:" + std::string(64, 'a');
    auto result = Json::parse(RuntimeResultBytes("session", hash));
    const auto absent = SerializeCanonicalGameplayState({});
    result["canonicalGameplayState"] = absent;
    result["canonicalGameplayStateHash"] = Sha256Bytes(absent);
    const auto parsed = ParseRuntimeResultV1(result.dump(2) + "\n", "session", hash);
    ASSERT_FALSE(parsed.Valid());
    EXPECT_EQ(parsed.diagnostics.front().code, "Runtime.Result.GameplayIdentityMissing");
}

TEST(RuntimeLaunchEnvelopeResolutionTests, RejectsTraversalAndUnallowlistedEnvironment)
{
    const auto root = Temporary("envelope");
    const auto manifestPath = root / "launch.json";
    const auto bytes = SerializeCanonical(Launch());
    Write(manifestPath, bytes);
    ResolvedLocalLaunchEnvelope envelope;
    envelope.playSessionId = "session";
    envelope.canonicalManifestPath = manifestPath;
    envelope.canonicalManifestHash = Sha256Bytes(bytes);
    envelope.runtimeExecutable = root / "bin/SagaRuntime";
    envelope.workingDirectory = root / "work";
    envelope.resultPath = root / "result.json";
    envelope.logPath = root / "runtime.log";
    envelope.stopPath = root / "stop.json";
    envelope.startupReadyPath = root / "startup-ready.json";
    envelope.artifacts["scene"] = root / "objects/scene.json";
    EXPECT_TRUE(ValidateLocalEnvelope(envelope, {root}).empty());
    envelope.artifacts["scene"] = root / "../escaped.json";
    envelope.environment["LD_PRELOAD"] = "untrusted";
    const auto diagnostics = ValidateLocalEnvelope(envelope, {root});
    EXPECT_EQ(diagnostics.size(), 2U);
    std::error_code ignored;
    std::filesystem::remove_all(root, ignored);
}

TEST(RuntimePlayWarningsFileTests, SitsBesideTheResultAndKeepsAPlayerWindowsTag)
{
    const std::filesystem::path root = "Build/Editor/Play/game";
    EXPECT_EQ(PlayWarningsPathFor(root / "runtime-result-v1.json"), root / "play-warnings-v1.jsonl");
    EXPECT_EQ(PlayWarningsPathFor(root / "runtime-result-v1.player-2.json"),
              root / "play-warnings-v1.player-2.jsonl");
}

TEST(RuntimePlayWarningsFileTests, ReadsWholeLinesAndLeavesTheOneBeingWritten)
{
    const RuntimeDiagnostic first{"Runtime.Input.ReadUnavailable", "Player reads \"Move\".\nIt reads as zero.", "Player"};
    const RuntimeDiagnostic second{"Runtime.Render.PrimaryCameraMissing", "The scene has no camera.", ""};
    const auto firstLine = SerializePlayWarningLine(first);
    ASSERT_EQ(firstLine.back(), '\n');
    EXPECT_EQ(std::count(firstLine.begin(), firstLine.end(), '\n'), 1) << "a message's own newline stays inside its line";
    const auto secondLine = SerializePlayWarningLine(second);
    const auto text = firstLine + "not a warning\n" + secondLine.substr(0, 10);
    std::size_t consumed = 0;
    auto warnings = ParsePlayWarningLines(text, &consumed);
    ASSERT_EQ(warnings.size(), 1u);
    EXPECT_EQ(warnings[0].code, first.code);
    EXPECT_EQ(warnings[0].message, first.message);
    EXPECT_EQ(warnings[0].subject, first.subject);
    EXPECT_EQ(consumed, firstLine.size() + std::string("not a warning\n").size());
    warnings = ParsePlayWarningLines(text.substr(consumed) + secondLine.substr(10), &consumed);
    ASSERT_EQ(warnings.size(), 1u);
    EXPECT_EQ(warnings[0].code, second.code);
}

TEST(RuntimePlayWarningsFileTests, ABrokenMessageIsStillOneLine)
{
    const auto line = SerializePlayWarningLine({"Runtime.Script.BehaviorFailed", std::string("bad \xff byte"), {}});
    const auto warnings = ParsePlayWarningLines(line);
    ASSERT_EQ(warnings.size(), 1u);
    EXPECT_EQ(warnings[0].code, "Runtime.Script.BehaviorFailed");
}
