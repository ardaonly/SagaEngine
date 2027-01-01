// SPDX-License-Identifier: MPL-2.0

#include "SagaRuntime/Play/RuntimePlayContracts.hpp"
#include "SagaRuntime/Play/ExportRunPaths.hpp"

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <chrono>
#include <algorithm>
#include <fstream>
#include <iterator>

namespace
{
using Json = nlohmann::json;
using namespace SagaRuntime::Play;

std::filesystem::path Temporary(std::string_view name)
{
    return std::filesystem::temp_directory_path() /
        ("saga-runtime-play-" + std::string(name) + "-" + std::to_string(
            std::chrono::steady_clock::now().time_since_epoch().count()));
}

void Write(const std::filesystem::path& path, const std::string& bytes)
{
    std::filesystem::create_directories(path.parent_path());
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
}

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

std::string ArtifactBytes(std::string_view id, std::string_view type, Json payload)
{
    const auto payloadBytes = payload.dump(2) + "\n";
    Json artifact = {
        {"artifactId", id}, {"artifactType", type},
        {"contentHash", Sha256Bytes(payloadBytes)},
        {"cooker", {{"name", "sagapack"}, {"version", "0.0.11"}}},
        {"dependencies", Json::array()}, {"payload", std::move(payload)},
        {"provenance", nullptr}, {"schemaVersion", 1},
        {"sourceHash", "sha256:" + std::string(64, '1')},
    };
    return artifact.dump(2) + "\n";
}

Json ScenePayload()
{
    return {
        {"entities", Json::array({
            {{"components", Json::array({
                {{"position", {0, 0, 0}}, {"rotation", {0, 0, 0, 1}},
                 {"scale", {1, 1, 1}}, {"type", "Transform"}},
                {{"behaviorTypeId", "Game.Door"}, {"instanceConfiguration", Json::object()},
                 {"requiredCapabilities", {"World.Transform.ReadWrite"}},
                 {"scriptArtifactLogicalId", "scripts.assembly"}, {"type", "ScriptBehavior"}},
                {{"behaviorTypeId", "Game.Door"}, {"inputActionId", "Interact"},
                 {"namedActionId", "Interact"}, {"type", "ScriptActionBinding"}},
            })}, {"entityId", "door"}, {"name", "Door"}, {"parentEntityId", nullptr}},
        })},
        {"sceneId", "game.scene"},
    };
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
    for (const auto* package : {"com.saga.gameplay.foundation", "com.saga.net", "com.saga.physics", "com.saga.foldlight"})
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

class Target final : public INamedActionTarget
{
public:
    bool InvokeNamedAction(std::string_view behavior, std::string_view action,
                           std::string_view entity) override
    {
        invoked = std::string(behavior) + ":" + std::string(action) + ":" + std::string(entity);
        invocations.push_back(invoked);
        return accept;
    }
    bool accept = true;
    std::string invoked;
    std::vector<std::string> invocations;
};
}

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

TEST(RuntimeSceneArtifactLoaderTests, ValidatesHashAndBuildsGenericActionBinding)
{
    const auto root = Temporary("scene");
    const auto scenePath = root / "scene.json";
    Write(scenePath, ArtifactBytes("game.scene", "runtime.scene", ScenePayload()));
    const auto loaded = LoadRuntimeSceneArtifact(scenePath);
    ASSERT_TRUE(loaded.Succeeded());
    ASSERT_EQ(loaded.value->entities.size(), 1U);
    ASSERT_EQ(loaded.value->entities[0].scriptBehaviors.size(), 1U);
    EXPECT_EQ(loaded.value->entities[0].scriptBehaviors[0].scriptArtifactLogicalId,
              "scripts.assembly");

    Target target;
    ScriptActionBindingDispatcher dispatcher(target);
    EXPECT_TRUE(dispatcher.Build(*loaded.value).empty());
    EXPECT_TRUE(dispatcher.Dispatch("Interact").empty());
    EXPECT_EQ(target.invoked, "Game.Door:Interact:door");
    EXPECT_EQ(dispatcher.DispatchCount(), 1U);
    // A key nobody bound (movement a script polls, say) is ignored, not fatal.
    EXPECT_TRUE(dispatcher.Dispatch("MoveForward").empty());
    EXPECT_EQ(dispatcher.DispatchCount(), 1U);

    auto tampered = Json::parse(ArtifactBytes("game.scene", "runtime.scene", ScenePayload()));
    tampered["payload"]["entities"][0]["name"] = "Changed";
    Write(scenePath, tampered.dump(2) + "\n");
    const auto rejected = LoadRuntimeSceneArtifact(scenePath);
    ASSERT_FALSE(rejected.Succeeded());
    EXPECT_EQ(rejected.diagnostics.front().code, "Runtime.Artifact.ContentHashMismatch");
    std::error_code ignored;
    std::filesystem::remove_all(root, ignored);
}

TEST(ScriptActionBindingDispatcherTests, SameBehaviorTypeOnMultipleEntitiesKeepsExactIdentity)
{
    auto payload = ScenePayload();
    auto second = payload["entities"].front();
    second["entityId"] = "door-two";
    second["name"] = "Door Two";
    payload["entities"].push_back(second);
    const auto root = Temporary("multi-instance-binding");
    const auto path = root / "scene.json";
    Write(path, ArtifactBytes("game.scene", "runtime.scene", payload));
    const auto loaded = LoadRuntimeSceneArtifact(path);
    ASSERT_TRUE(loaded.Succeeded());
    Target target;
    ScriptActionBindingDispatcher dispatcher(target);
    ASSERT_TRUE(dispatcher.Build(*loaded.value).empty());
    EXPECT_TRUE(dispatcher.Dispatch("Interact").empty());
    EXPECT_EQ(target.invocations, (std::vector<std::string>{
        "Game.Door:Interact:door", "Game.Door:Interact:door-two"}));
    EXPECT_EQ(dispatcher.DispatchCount(), 2U);
    std::filesystem::remove_all(root);
}

Json Attachment(std::string attachmentId, std::string moduleId)
{
    return {
        {"attachmentId", std::move(attachmentId)},
        {"behaviorModuleId", std::move(moduleId)},
        {"enabled", true},
        {"instanceConfiguration", Json::object()},
        {"requiredCapabilities", {"World.Transform.ReadWrite"}},
        {"scriptArtifactLogicalId", "scripts.assembly"},
        {"type", "BehaviorAttachment"},
    };
}

TEST(ScriptActionBindingDispatcherTests, OneEntityRunsSeveralBehaviorsAndBindsEachByAttachment)
{
    auto payload = ScenePayload();
    auto& components = payload["entities"][0]["components"];
    components[1] = Attachment("attachment://game/door/opener", "behavior://game/door");
    components[2] = {
        {"behaviorModuleId", "behavior://game/sound"},
        {"inputActionId", "Interact"},
        {"namedActionId", "Play"},
        {"targetAttachmentId", "attachment://game/door/sound"},
        {"type", "ScriptActionBinding"},
    };
    components.push_back(Attachment("attachment://game/door/sound", "behavior://game/sound"));
    const auto root = Temporary("several-behaviors");
    const auto path = root / "scene.json";
    Write(path, ArtifactBytes("game.scene", "runtime.scene", payload));
    const auto loaded = LoadRuntimeSceneArtifact(path);
    ASSERT_TRUE(loaded.Succeeded());
    const auto& behaviors = loaded.value->entities[0].scriptBehaviors;
    ASSERT_EQ(behaviors.size(), 2U) << "both behaviors stay on the one door";
    EXPECT_EQ(behaviors[0].behaviorModuleId, "behavior://game/door");
    EXPECT_EQ(behaviors[1].behaviorModuleId, "behavior://game/sound");
    Target target;
    ScriptActionBindingDispatcher dispatcher(target);
    ASSERT_TRUE(dispatcher.Build(*loaded.value).empty());
    EXPECT_TRUE(dispatcher.Dispatch("Interact").empty());
    EXPECT_EQ(target.invoked, "behavior://game/sound:Play:door");

    // A binding may not name an attachment of another module.
    components[2]["targetAttachmentId"] = "attachment://game/door/opener";
    Write(path, ArtifactBytes("game.scene", "runtime.scene", payload));
    const auto mismatched = LoadRuntimeSceneArtifact(path);
    ASSERT_TRUE(mismatched.Succeeded());
    EXPECT_FALSE(dispatcher.Build(*mismatched.value).empty());

    // The same module twice on one entity would share one instance identity.
    components[2] = Attachment("attachment://game/door/opener-two", "behavior://game/door");
    Write(path, ArtifactBytes("game.scene", "runtime.scene", payload));
    EXPECT_FALSE(LoadRuntimeSceneArtifact(path).Succeeded());
    std::filesystem::remove_all(root);
}

TEST(ScriptActionBindingDispatcherTests, OneModuleSupportsMultipleCanonicalAttachments)
{
    auto payload = ScenePayload();
    auto second = payload["entities"].front();
    second["entityId"] = "door-two";
    second["name"] = "Door Two";
    payload["entities"].push_back(second);
    for (auto& entity : payload["entities"])
    {
        const auto attachmentId = "attachment://game/" +
            entity["entityId"].get<std::string>();
        entity["components"][1] = {
            {"attachmentId", attachmentId},
            {"behaviorModuleId", "behavior://game/door"},
            {"enabled", true},
            {"instanceConfiguration", Json::object()},
            {"requiredCapabilities", {"World.Transform.ReadWrite"}},
            {"scriptArtifactLogicalId", "scripts.assembly"},
            {"type", "BehaviorAttachment"},
        };
        entity["components"][2] = {
            {"behaviorModuleId", "behavior://game/door"},
            {"inputActionId", "Interact"},
            {"namedActionId", "Interact"},
            {"targetAttachmentId", attachmentId},
            {"type", "ScriptActionBinding"},
        };
    }
    const auto root = Temporary("canonical-multi-attachment");
    const auto path = root / "scene.json";
    Write(path, ArtifactBytes("game.scene", "runtime.scene", payload));
    const auto loaded = LoadRuntimeSceneArtifact(path);
    ASSERT_TRUE(loaded.Succeeded());
    Target target;
    ScriptActionBindingDispatcher dispatcher(target);
    ASSERT_TRUE(dispatcher.Build(*loaded.value).empty());
    EXPECT_TRUE(dispatcher.Dispatch("Interact").empty());
    EXPECT_EQ(target.invocations, (std::vector<std::string>{
        "behavior://game/door:Interact:door",
        "behavior://game/door:Interact:door-two"}));
    payload["entities"][1]["components"][1]["attachmentId"] =
        payload["entities"][0]["components"][1]["attachmentId"];
    Write(path, ArtifactBytes("game.scene", "runtime.scene", payload));
    EXPECT_FALSE(LoadRuntimeSceneArtifact(path).Succeeded());
    std::filesystem::remove_all(root);
}

TEST(ScriptActionBindingDispatcherTests, MultipleBehaviorTypesResolveExactEntityAndAction)
{
    auto payload = ScenePayload();
    auto second = payload["entities"].front();
    second["entityId"] = "switch";
    second["name"] = "Switch";
    second["components"][1]["behaviorTypeId"] = "Game.Switch";
    second["components"][2]["behaviorTypeId"] = "Game.Switch";
    second["components"][2]["namedActionId"] = "Toggle";
    payload["entities"].push_back(second);
    const auto root = Temporary("multi-behavior-binding");
    const auto path = root / "scene.json";
    Write(path, ArtifactBytes("game.scene", "runtime.scene", payload));
    const auto loaded = LoadRuntimeSceneArtifact(path);
    ASSERT_TRUE(loaded.Succeeded());
    Target target;
    ScriptActionBindingDispatcher dispatcher(target);
    ASSERT_TRUE(dispatcher.Build(*loaded.value).empty());

    EXPECT_TRUE(dispatcher.Dispatch("Interact").empty());
    EXPECT_EQ(target.invocations, (std::vector<std::string>{
        "Game.Door:Interact:door", "Game.Switch:Toggle:switch"}));
    std::filesystem::remove_all(root);
}

TEST(RuntimeInputMapArtifactLoaderTests, AcceptsMultipleDevicesAndRejectsWrongControlFamily)
{
    Json bindings = Json::array();
    for (const auto& [device, control] : std::vector<std::pair<std::string, std::string>>{
            {"Gamepad", "South"}, {"Keyboard", "7"}, {"Mouse", "Left"}})
        bindings.push_back({{"control", control}, {"device", device},
            {"displayLabel", control}, {"displayName", device + " " + control}});
    Json payload = {{"actions", Json::array({
        {{"actionId", "Interact"}, {"bindings", bindings},
         {"displayName", "Interact"}, {"runtimeRole", "Gameplay"}}})},
        {"inputMapId", "game.input"}};
    const auto root = Temporary("multi-input");
    const auto path = root / "input.json";
    Write(path, ArtifactBytes("game.input", "runtime.input-map", payload));
    const auto loaded = LoadRuntimeInputMapArtifact(path);
    ASSERT_TRUE(loaded.Succeeded());
    EXPECT_EQ(loaded.value->actions.front().bindings.size(), 3U);
    auto& first = payload["actions"][0]["bindings"][0];
    first["device"] = "Mouse";
    first["displayName"] = "Mouse South";
    Write(path, ArtifactBytes("game.input", "runtime.input-map", payload));
    EXPECT_FALSE(LoadRuntimeInputMapArtifact(path).Succeeded());
    std::filesystem::remove_all(root);
}

TEST(RuntimeInputMapArtifactLoaderTests, ValidatesContextReferencesAndScopedBindings)
{
    const Json binding = {{"control", "E"}, {"device", "Keyboard"},
                          {"displayLabel", "E"}, {"displayName", "Keyboard E"}};
    const Json menu = {{"contextId", "Menu"}, {"priority", 100}, {"enabled", false}, {"exclusive", true}};
    Json payload = {{"inputMapId", "game.input"}, {"contexts", Json::array({menu})},
        {"actions", Json::array({
            {{"actionId", "Confirm"}, {"bindings", Json::array({binding})}, {"context", "Menu"},
             {"consumeInput", false}, {"displayName", "Confirm"}, {"runtimeRole", "Gameplay"}},
            {{"actionId", "Use"}, {"bindings", Json::array({binding})},
             {"displayName", "Use"}, {"runtimeRole", "Gameplay"}}})}};
    const auto root = Temporary("input-contexts");
    const auto path = root / "input.json";
    const auto load = [&] {
        Write(path, ArtifactBytes("game.input", "runtime.input-map", payload));
        return LoadRuntimeInputMapArtifact(path);
    };
    const auto loaded = load();
    ASSERT_TRUE(loaded.Succeeded());
    ASSERT_EQ(loaded.value->contexts.size(), 1U);
    EXPECT_EQ(loaded.value->contexts.front().priority, 100);
    EXPECT_TRUE(loaded.value->contexts.front().exclusive);
    EXPECT_FALSE(loaded.value->actions.front().consumeInput);
    EXPECT_TRUE(loaded.value->actions.back().consumeInput);
    payload["actions"][1]["context"] = "Menu";
    EXPECT_FALSE(load().Succeeded());
    payload["actions"][1]["context"] = "Missing";
    EXPECT_FALSE(load().Succeeded());
    payload["actions"][1].erase("context");
    payload["contexts"].push_back(menu);
    EXPECT_FALSE(load().Succeeded());
    payload["contexts"] = Json::array({menu});
    payload["contexts"][0]["priority"] = 2147483648LL;
    EXPECT_FALSE(load().Succeeded());
    payload["contexts"][0]["priority"] = -10;
    EXPECT_TRUE(load().Succeeded());
    payload["actions"][0]["consumeInput"] = "false";
    EXPECT_FALSE(load().Succeeded());
    std::filesystem::remove_all(root);
}

TEST(RuntimeInputMapArtifactLoaderTests, ValidatesTypedSourcesAndPhysicalStickOverlap)
{
    const Json stick = {{"control", "LeftStick"}, {"device", "Gamepad"},
        {"displayLabel", "LeftStick"}, {"displayName", "Gamepad LeftStick"},
        {"processor", {{"deadZone", 0.2}, {"saturation", 0.95}, {"exponent", 2}, {"invertY", true}}}};
    const Json key = {{"control", "W"}, {"device", "Keyboard"}, {"displayLabel", "W"},
                      {"displayName", "Keyboard W"}, {"direction", "NegativeY"}};
    Json payload = {{"inputMapId", "game.input"}, {"actions", Json::array({
        {{"actionId", "Move"}, {"displayName", "Move"}, {"runtimeRole", "Gameplay"},
         {"valueType", "Axis2D"}, {"bindings", Json::array({key, stick})}}})}};
    const auto root = Temporary("typed-input");
    const auto path = root / "input.json";
    const auto load = [&] {
        Write(path, ArtifactBytes("game.input", "runtime.input-map", payload));
        return LoadRuntimeInputMapArtifact(path);
    };
    const auto result = load();
    ASSERT_TRUE(result.Succeeded());
    const auto& move = result.value->actions.front();
    EXPECT_EQ(move.valueType, "Axis2D");
    EXPECT_EQ(move.bindings.front().direction, "NegativeY");
    EXPECT_FLOAT_EQ(move.bindings.back().exponent, 2.f);
    EXPECT_TRUE(move.bindings.back().invertY);
    auto& bindings = payload["actions"][0]["bindings"];
    bindings[1]["processor"]["deadZone"] = 0.95;
    EXPECT_FALSE(load().Succeeded());
    bindings[1] = stick;
    bindings[1]["processor"]["invertY"] = 1;
    EXPECT_FALSE(load().Succeeded());
    bindings[1] = stick;
    bindings[0].erase("direction");
    EXPECT_FALSE(load().Succeeded());
    bindings[0] = key;
    payload["actions"].push_back({{"actionId", "X"}, {"displayName", "X"},
        {"runtimeRole", "Gameplay"}, {"valueType", "Axis1D"}, {"bindings", Json::array({
            {{"control", "LeftX"}, {"device", "Gamepad"}, {"displayLabel", "LeftX"},
             {"displayName", "Gamepad LeftX"}}})}});
    EXPECT_FALSE(load().Succeeded());
    std::filesystem::remove_all(root);
}

TEST(RuntimeInputMapArtifactLoaderTests, InteractionOutputsAreUniqueAndReferencePhysicalButtons)
{
    const Json source = {{"actionId", "Use"}, {"displayName", "Use"}, {"runtimeRole", "Gameplay"},
        {"bindings", Json::array({{{"device", "Keyboard"}, {"control", "E"},
                                    {"displayName", "Keyboard E"}, {"displayLabel", "E"}}})}};
    const Json rule = {{"actionId", "Pair"}, {"type", "DoubleTap"}, {"inputs", {"Use"}},
                       {"durationMs", 100}, {"windowMs", 300}};
    Json payload = {{"inputMapId", "game.input"}, {"actions", Json::array({source})},
                    {"interactions", Json::array({rule})}};
    const auto root = Temporary("interactions");
    const auto path = root / "input.json";
    const auto load = [&] {
        Write(path, ArtifactBytes("game.input", "runtime.input-map", payload));
        return LoadRuntimeInputMapArtifact(path);
    };
    const auto loaded = load();
    ASSERT_TRUE(loaded.Succeeded());
    ASSERT_EQ(loaded.value->interactions.size(), 1U);
    EXPECT_EQ(loaded.value->interactions[0].windowMs, 300U);
    auto& item = payload["interactions"][0];
    for (const Json& invalid : Json::array({0, -1, 60001, 1.5, true, "10", nullptr}))
    {
        item["windowMs"] = invalid;
        EXPECT_FALSE(load().Succeeded()) << invalid;
    }
    item = rule;
    item["inputs"] = {"Missing"};
    EXPECT_FALSE(load().Succeeded());
    item = rule;
    item["actionId"] = "Use";
    EXPECT_FALSE(load().Succeeded());
    item = {{"actionId", "Chord"}, {"type", "Chord"}, {"inputs", {"Use", "Use"}}};
    EXPECT_FALSE(load().Succeeded());
    item = {{"actionId", "Chain"}, {"type", "Combo"}, {"inputs", {"Use", "Use"}}, {"windowMs", 150}};
    EXPECT_TRUE(load().Succeeded());
    payload["interactions"].push_back({{"actionId", "Nested"}, {"type", "Tap"},
                                      {"inputs", {"Chain"}}, {"durationMs", 150}});
    EXPECT_FALSE(load().Succeeded());
    std::filesystem::remove_all(root);
}

TEST(RuntimeInputMapArtifactLoaderTests, RejectsDuplicatePhysicalBindings)
{
    Json payload = {{"actions", Json::array({
        {{"actionId", "Interact"}, {"bindings", Json::array({
            {{"control", "E"}, {"device", "Keyboard"}, {"displayLabel", "E"},
             {"displayName", "Keyboard E"}}})},
         {"displayName", "Interact"}, {"runtimeRole", "Gameplay"}},
        {{"actionId", "Use"}, {"bindings", Json::array({
            {{"control", "E"}, {"device", "Keyboard"}, {"displayLabel", "E"},
             {"displayName", "Keyboard E"}}})},
         {"displayName", "Use"}, {"runtimeRole", "Gameplay"}},
    })}, {"inputMapId", "game.input"}};
    const auto root = Temporary("input");
    const auto path = root / "input.json";
    Write(path, ArtifactBytes("game.input", "runtime.input-map", payload));
    const auto result = LoadRuntimeInputMapArtifact(path);
    ASSERT_FALSE(result.Succeeded());
    EXPECT_TRUE(std::any_of(result.diagnostics.begin(), result.diagnostics.end(),
        [](const auto& diagnostic) { return diagnostic.code == "Runtime.Input.BindingAmbiguous"; }));
    std::error_code ignored;
    std::filesystem::remove_all(root, ignored);
}

TEST(RuntimeSceneArtifactLoaderTests, RejectsDuplicateIdsMissingParentsAndCycles)
{
    const auto root = Temporary("scene-structure");
    const auto path = root / "scene.json";
    auto duplicate = ScenePayload();
    duplicate["entities"].push_back(duplicate["entities"].front());
    Write(path, ArtifactBytes("game.scene", "runtime.scene", duplicate));
    auto result = LoadRuntimeSceneArtifact(path);
    EXPECT_TRUE(std::any_of(result.diagnostics.begin(), result.diagnostics.end(),
        [](const auto& diagnostic) { return diagnostic.code == "Runtime.Scene.EntityDuplicate"; }));

    auto missing = ScenePayload();
    missing["entities"][0]["parentEntityId"] = "missing";
    Write(path, ArtifactBytes("game.scene", "runtime.scene", missing));
    result = LoadRuntimeSceneArtifact(path);
    EXPECT_TRUE(std::any_of(result.diagnostics.begin(), result.diagnostics.end(),
        [](const auto& diagnostic) { return diagnostic.code == "Runtime.Scene.ParentMissing"; }));

    auto cycle = ScenePayload();
    auto second = cycle["entities"].front();
    second["entityId"] = "parent";
    second["name"] = "Parent";
    second["parentEntityId"] = "door";
    cycle["entities"][0]["parentEntityId"] = "parent";
    cycle["entities"].push_back(second);
    Write(path, ArtifactBytes("game.scene", "runtime.scene", cycle));
    result = LoadRuntimeSceneArtifact(path);
    EXPECT_TRUE(std::any_of(result.diagnostics.begin(), result.diagnostics.end(),
        [](const auto& diagnostic) { return diagnostic.code == "Runtime.Scene.ParentCycle"; }));
    std::error_code ignored;
    std::filesystem::remove_all(root, ignored);
}

namespace
{
Json PhysicsScenePayload()
{
    auto payload = ScenePayload();
    payload["schemaVersion"] = 2;
    auto& components = payload["entities"][0]["components"];
    components = Json::array({components[0]});  // keep the Transform only
    components.push_back({{"angularDamping", 0.1}, {"bodyType", "Dynamic"},
        {"fixedRotation", true}, {"gravityScale", 0.5}, {"linearDamping", 0.02},
        {"mass", 3.0}, {"type", "RigidBody"}});
    components.push_back({{"center", {0, 0.5, 0}}, {"friction", 0.8}, {"isTrigger", false},
        {"layer", 4}, {"restitution", 0.25}, {"shape", "Capsule"}, {"size", {1, 2, 1}},
        {"type", "Collider"}});
    components.push_back({{"color", {1, 0.5, 0.25}}, {"innerConeDegrees", 30},
        {"intensity", 4}, {"outerConeDegrees", 45}, {"range", 12}, {"type", "SpotLight"}});
    return payload;
}

bool HasDiagnostic(const ArtifactLoadResult<RuntimeSceneArtifact>& result, std::string_view code)
{
    return std::any_of(result.diagnostics.begin(), result.diagnostics.end(),
        [&](const auto& diagnostic) { return diagnostic.code == code; });
}
} // namespace

TEST(RuntimeSceneArtifactLoaderTests, ReadsRigidBodyColliderAndSpotLight)
{
    const auto root = Temporary("scene-physics");
    const auto path = root / "scene.json";
    Write(path, ArtifactBytes("game.scene", "runtime.scene", PhysicsScenePayload()));
    const auto loaded = LoadRuntimeSceneArtifact(path);
    ASSERT_TRUE(loaded.Succeeded()) << loaded.diagnostics.front().code;
    const auto& entity = loaded.value->entities.front();
    ASSERT_TRUE(entity.rigidBody && entity.collider && entity.localLight);
    EXPECT_EQ(entity.rigidBody->bodyType, "Dynamic");
    EXPECT_DOUBLE_EQ(entity.rigidBody->mass, 3.0);
    EXPECT_TRUE(entity.rigidBody->fixedRotation);
    EXPECT_DOUBLE_EQ(entity.rigidBody->gravityScale, 0.5);
    EXPECT_EQ(entity.collider->shape, "Capsule");
    EXPECT_EQ(entity.collider->layer, 4u);
    EXPECT_DOUBLE_EQ(entity.collider->size[1], 2.0);
    EXPECT_DOUBLE_EQ(entity.collider->center[1], 0.5);
    EXPECT_DOUBLE_EQ(entity.collider->restitution, 0.25);
    EXPECT_TRUE(entity.localLight->spot);
    EXPECT_DOUBLE_EQ(entity.localLight->outerConeDegrees, 45.0);
    std::error_code ignored;
    std::filesystem::remove_all(root, ignored);
}

TEST(RuntimeSceneArtifactLoaderTests, RejectsMalformedPhysicsAndLightComponents)
{
    const auto root = Temporary("scene-physics-invalid");
    const auto path = root / "scene.json";
    const auto load = [&](Json payload)
    {
        Write(path, ArtifactBytes("game.scene", "runtime.scene", std::move(payload)));
        return LoadRuntimeSceneArtifact(path);
    };

    auto schemaOne = PhysicsScenePayload();
    schemaOne.erase("schemaVersion");
    EXPECT_FALSE(load(schemaOne).Succeeded());

    auto badBody = PhysicsScenePayload();
    badBody["entities"][0]["components"][1]["bodyType"] = "Floating";
    EXPECT_TRUE(HasDiagnostic(load(badBody), "Runtime.Scene.RigidBodyInvalid"));
    auto noMass = PhysicsScenePayload();
    noMass["entities"][0]["components"][1]["mass"] = 0;
    EXPECT_TRUE(HasDiagnostic(load(noMass), "Runtime.Scene.RigidBodyInvalid"));

    auto badShape = PhysicsScenePayload();
    badShape["entities"][0]["components"][2]["shape"] = "Cone";
    EXPECT_TRUE(HasDiagnostic(load(badShape), "Runtime.Scene.ColliderInvalid"));
    auto badLayer = PhysicsScenePayload();
    badLayer["entities"][0]["components"][2]["layer"] = 32;
    EXPECT_TRUE(HasDiagnostic(load(badLayer), "Runtime.Scene.ColliderInvalid"));
    auto extraField = PhysicsScenePayload();
    extraField["entities"][0]["components"][2]["radius"] = 1;
    EXPECT_TRUE(HasDiagnostic(load(extraField), "Runtime.Scene.ColliderInvalid"));

    auto badCone = PhysicsScenePayload();
    badCone["entities"][0]["components"][3]["innerConeDegrees"] = 60;
    EXPECT_TRUE(HasDiagnostic(load(badCone), "Runtime.Scene.LocalLightInvalid"));
    auto twoLights = PhysicsScenePayload();
    twoLights["entities"][0]["components"].push_back({{"color", {1, 1, 1}},
        {"intensity", 1}, {"range", 5}, {"type", "PointLight"}});
    EXPECT_TRUE(HasDiagnostic(load(twoLights), "Runtime.Scene.ComponentDuplicate"));
    std::error_code ignored;
    std::filesystem::remove_all(root, ignored);
}

TEST(RuntimeSceneArtifactLoaderTests, FoldlightUsesTheSceneDimensionAndTheCookedRenderer)
{
    const auto root = Temporary("scene-foldlight");
    const auto path = root / "scene.json";
    auto payload = PhysicsScenePayload();
    const auto load = [&]
    {
        Write(path, ArtifactBytes("game.scene", "runtime.scene", payload));
        return LoadRuntimeSceneArtifact(path);
    };
    payload["schemaVersion"] = 3;
    payload["dimension"] = "2D";
    auto& actor = payload["entities"][0];
    actor["kind"] = "Character";
    actor["place"] = "World";
    auto& components = actor["components"];
    components.push_back({{"type", "Foldlight"}, {"depth", -1.5}});
    const auto at = components.size() - 1;
    EXPECT_TRUE(HasDiagnostic(load(), "Runtime.Scene.FoldlightTarget"));
    const auto hash = "sha256:" + std::string(64, 'b');
    components.push_back({{"type", "MeshRenderer"}, {"meshAssetId", "actor.mesh"}, {"meshHash", hash},
                          {"materialAssetId", "actor.material"}, {"materialHash", hash}});
    const auto model = load();
    ASSERT_TRUE(model.Succeeded() && model.value->entities.front().foldlight);
    EXPECT_FLOAT_EQ(model.value->entities.front().foldlight->depth, -1.5f);
    EXPECT_DOUBLE_EQ(model.value->entities.front().transform.position[2], 0);
    components[at]["depth"] = 1.e60;
    EXPECT_TRUE(HasDiagnostic(load(), "Runtime.Scene.FoldlightInvalid"));
    components[at] = {{"type", "Foldlight"}, {"upright", true}};
    EXPECT_TRUE(HasDiagnostic(load(), "Runtime.Scene.FoldlightInvalid"));
    payload["dimension"] = "3D";
    EXPECT_TRUE(HasDiagnostic(load(), "Runtime.Scene.FoldlightTarget"));
    components.push_back({{"color", {1, 1, 1, 1}}, {"flipX", true}, {"flipY", false},
                          {"layer", 1}, {"order", 0}, {"type", "Sprite"}});
    const auto sprite = load();
    ASSERT_TRUE(sprite.Succeeded() && sprite.value->entities.front().foldlight);
    EXPECT_TRUE(sprite.value->entities.front().foldlight->upright);
    EXPECT_TRUE(sprite.value->entities.front().collider);
    components[at]["extra"] = false;
    EXPECT_TRUE(HasDiagnostic(load(), "Runtime.Scene.FoldlightInvalid"));
    std::error_code ignored;
    std::filesystem::remove_all(root, ignored);
}

TEST(RuntimeSceneArtifactLoaderTests, ReadsSpritesAndTwoDimensionalColliderShapes)
{
    const auto root = Temporary("scene-sprite");
    const auto path = root / "scene.json";
    const auto load = [&](Json payload)
    {
        Write(path, ArtifactBytes("game.scene", "runtime.scene", std::move(payload)));
        return LoadRuntimeSceneArtifact(path);
    };
    auto payload = PhysicsScenePayload();
    auto& components = payload["entities"][0]["components"];
    components[2]["shape"] = "Polygon";
    components[2]["points"] = {{-0.5, -0.5}, {0.5, -0.5}, {0, 0.5}};
    components[2]["oneWay"] = true;
    components.push_back({{"color", {1, 0.5, 0.25, 1}}, {"flipX", true}, {"flipY", false},
        {"layer", 2}, {"order", -4}, {"type", "Sprite"}});
    const auto loaded = load(payload);
    ASSERT_TRUE(loaded.Succeeded()) << loaded.diagnostics.front().code;
    const auto& entity = loaded.value->entities.front();
    ASSERT_TRUE(entity.sprite && entity.collider);
    EXPECT_TRUE(entity.sprite->flipX);
    EXPECT_FALSE(entity.sprite->flipY);
    EXPECT_EQ(entity.sprite->layer, 2);
    EXPECT_EQ(entity.sprite->order, -4);
    EXPECT_DOUBLE_EQ(entity.sprite->color[1], 0.5);
    EXPECT_EQ(entity.collider->shape, "Polygon");
    ASSERT_EQ(entity.collider->points.size(), 3u);
    EXPECT_DOUBLE_EQ(entity.collider->points[2][1], 0.5);
    EXPECT_TRUE(entity.collider->oneWay);

    auto badLayer = payload;
    badLayer["entities"][0]["components"][4]["layer"] = 3;
    EXPECT_TRUE(HasDiagnostic(load(badLayer), "Runtime.Scene.SpriteInvalid"));
    auto badOrder = payload;
    badOrder["entities"][0]["components"][4]["order"] = 0.5;
    EXPECT_TRUE(HasDiagnostic(load(badOrder), "Runtime.Scene.SpriteInvalid"));
    auto extra = payload;
    extra["entities"][0]["components"][4]["tiled"] = true;
    EXPECT_TRUE(HasDiagnostic(load(extra), "Runtime.Scene.SpriteInvalid"));
    auto twoPoints = payload;
    twoPoints["entities"][0]["components"][2]["points"] = {{0, 0}, {1, 0}};
    EXPECT_TRUE(HasDiagnostic(load(twoPoints), "Runtime.Scene.ColliderInvalid"));
    auto boxWithPoints = payload;
    boxWithPoints["entities"][0]["components"][2]["shape"] = "Box";
    EXPECT_TRUE(HasDiagnostic(load(boxWithPoints), "Runtime.Scene.ColliderInvalid"));

    // A flipbook: each frame is a picture, as a MeshRenderer names one.
    const auto hash = "sha256:" + std::string(64, 'a');
    const Json frame = {{"materialAssetId", "hero-1.material"}, {"materialHash", hash},
                        {"meshAssetId", "hero-1.mesh"}, {"meshHash", hash}};
    auto animated = payload;
    animated["entities"][0]["components"].push_back({{"type", "SpriteAnimation"}, {"playing", "idle"},
        {"followMotion", true}, {"faceMovement", true},
        {"clips", Json::array({{{"name", "idle"}, {"framesPerSecond", 8}, {"loop", true},
                                {"frames", Json::array({frame, frame})}},
                               {{"name", "run"}, {"framesPerSecond", 12}, {"loop", false},
                                {"frames", Json::array({frame})}}})}});
    const auto withClips = load(animated);
    ASSERT_TRUE(withClips.Succeeded()) << withClips.diagnostics.front().code;
    const auto& clips = withClips.value->entities.front().spriteAnimation;
    ASSERT_TRUE(clips);
    ASSERT_EQ(clips->clips.size(), 2u);
    EXPECT_EQ(clips->playing, "idle");
    EXPECT_TRUE(clips->followMotion);
    EXPECT_EQ(clips->clips[0].frames.size(), 2u);
    EXPECT_EQ(clips->clips[0].frames[1].mesh.logicalId, "hero-1.mesh");
    EXPECT_FALSE(clips->clips[1].loop);
    auto unknownClip = animated;
    unknownClip["entities"][0]["components"][5]["playing"] = "swim";
    EXPECT_TRUE(HasDiagnostic(load(unknownClip), "Runtime.Scene.SpriteAnimationInvalid"));
    auto sameName = animated;
    sameName["entities"][0]["components"][5]["clips"][1]["name"] = "idle";
    EXPECT_TRUE(HasDiagnostic(load(sameName), "Runtime.Scene.SpriteAnimationInvalid"));
    auto noFrames = animated;
    noFrames["entities"][0]["components"][5]["clips"][1]["frames"] = Json::array();
    EXPECT_TRUE(HasDiagnostic(load(noFrames), "Runtime.Scene.SpriteAnimationInvalid"));

    // A 2D camera's following and a far layer's parallax.
    auto camera = payload;
    camera["entities"][0]["components"].push_back({{"type", "Camera2D"}, {"followEntityId", "hero"},
        {"smoothing", 0.25}, {"offset", {0, 1}}, {"deadZone", {2, 1}}, {"pixelsPerUnit", 16},
        {"bounds", {{"min", {0, 0}}, {"max", {40, 12}}}}});
    camera["entities"][0]["components"].push_back({{"type", "Parallax"}, {"factor", {0.3, 1}}});
    const auto followed = load(camera);
    ASSERT_TRUE(followed.Succeeded()) << followed.diagnostics.front().code;
    const auto& lens = followed.value->entities.front().camera2D;
    ASSERT_TRUE(lens);
    EXPECT_EQ(lens->followEntityId, "hero");
    EXPECT_DOUBLE_EQ(lens->pixelsPerUnit, 16.0);
    EXPECT_TRUE(lens->bounded);
    EXPECT_DOUBLE_EQ(lens->boundsMax[0], 40.0);
    ASSERT_TRUE(followed.value->entities.front().parallax);
    EXPECT_DOUBLE_EQ((*followed.value->entities.front().parallax)[0], 0.3);
    auto badBounds = camera;
    badBounds["entities"][0]["components"][5]["bounds"]["min"] = {50, 0};
    EXPECT_TRUE(HasDiagnostic(load(badBounds), "Runtime.Scene.Camera2DInvalid"));
    auto badFactor = camera;
    badFactor["entities"][0]["components"][6]["factor"] = {-1, 1};
    EXPECT_TRUE(HasDiagnostic(load(badFactor), "Runtime.Scene.ParallaxInvalid"));

    // How the screen fades out of the scene and into the next.
    auto faded = payload;
    faded["entities"][0]["components"].push_back({{"type", "SceneFade"}, {"fadeOut", 0.4},
        {"fadeIn", 0.6}, {"color", {0, 0, 0.2}}});
    const auto fading = load(faded);
    ASSERT_TRUE(fading.Succeeded()) << fading.diagnostics.front().code;
    const auto* fade = SceneFadeOf(*fading.value);
    ASSERT_NE(fade, nullptr);
    EXPECT_DOUBLE_EQ(fade->fadeOut, 0.4);
    EXPECT_DOUBLE_EQ(fade->fadeIn, 0.6);
    EXPECT_DOUBLE_EQ(fade->color[2], 0.2);
    EXPECT_EQ(SceneFadeOf(*load(payload).value), nullptr);
    auto slowFade = faded;
    slowFade["entities"][0]["components"][5]["fadeOut"] = 9;
    EXPECT_TRUE(HasDiagnostic(load(slowFade), "Runtime.Scene.SceneFadeInvalid"));
    auto noColor = faded;
    noColor["entities"][0]["components"][5].erase("color");
    EXPECT_TRUE(HasDiagnostic(load(noColor), "Runtime.Scene.SceneFadeInvalid"));

    // Seen from above: lower sprites in front, clips by the way it walks,
    // named moments on frames and nothing falling.
    auto above = animated;
    above["entities"][0]["components"][4]["sortByY"] = true;
    above["entities"][0]["components"][5]["view"] = "TopDown";
    above["entities"][0]["components"][5]["clips"][0]["events"] =
        Json::array({{{"frame", 2}, {"name", "step"}}});
    above["entities"][0]["components"].push_back({{"type", "Gravity2D"}, {"gravity", {0, 0}}});
    const auto fromAbove = load(above);
    ASSERT_TRUE(fromAbove.Succeeded()) << fromAbove.diagnostics.front().code;
    const auto& seen = fromAbove.value->entities.front();
    EXPECT_TRUE(seen.sprite->sortByY);
    EXPECT_TRUE(seen.spriteAnimation->topDown);
    ASSERT_EQ(seen.spriteAnimation->clips[0].events.size(), 1u);
    EXPECT_EQ(seen.spriteAnimation->clips[0].events[0].frame, 2u);
    EXPECT_EQ(seen.spriteAnimation->clips[0].events[0].name, "step");
    EXPECT_EQ(Gravity2DOf(*fromAbove.value)[1], 0.0);
    EXPECT_FALSE(load(animated).value->entities.front().spriteAnimation->topDown);
    EXPECT_DOUBLE_EQ(Gravity2DOf(*load(payload).value)[1], -9.81);
    auto pastTheEnd = above;
    pastTheEnd["entities"][0]["components"][5]["clips"][0]["events"][0]["frame"] = 3;
    EXPECT_TRUE(HasDiagnostic(load(pastTheEnd), "Runtime.Scene.SpriteAnimationInvalid"));
    auto sideways = above;
    sideways["entities"][0]["components"][5]["view"] = "Isometric";
    EXPECT_TRUE(HasDiagnostic(load(sideways), "Runtime.Scene.SpriteAnimationInvalid"));
    auto notABool = above;
    notABool["entities"][0]["components"][4]["sortByY"] = 1;
    EXPECT_TRUE(HasDiagnostic(load(notABool), "Runtime.Scene.SpriteInvalid"));
    auto heavy = above;
    heavy["entities"][0]["components"][6]["gravity"] = {0, -5000};
    EXPECT_TRUE(HasDiagnostic(load(heavy), "Runtime.Scene.Gravity2DInvalid"));
    std::error_code ignored;
    std::filesystem::remove_all(root, ignored);
}

TEST(RuntimeSceneArtifactLoaderTests, ReadsAnOrthographicCameraForTwoDimensionalGames)
{
    const auto root = Temporary("scene-orthographic");
    const auto path = root / "scene.json";
    const auto load = [&](Json camera)
    {
        auto payload = ScenePayload();
        payload["entities"][0]["components"].push_back(std::move(camera));
        Write(path, ArtifactBytes("game.scene", "runtime.scene", std::move(payload)));
        return LoadRuntimeSceneArtifact(path);
    };
    const Json orthographic = {{"farClip", 100}, {"nearClip", 0.1}, {"orthographicSize", 6},
        {"primary", true}, {"projection", "Orthographic"}, {"type", "Camera"}};
    const auto loaded = load(orthographic);
    ASSERT_TRUE(loaded.Succeeded()) << loaded.diagnostics.front().code;
    EXPECT_TRUE(loaded.value->entities.front().primaryCamera);
    EXPECT_DOUBLE_EQ(loaded.value->entities.front().orthographicSize, 6.0);

    auto noSize = orthographic;
    noSize["orthographicSize"] = 0;
    EXPECT_TRUE(HasDiagnostic(load(noSize), "Runtime.Scene.CameraInvalid"));
    auto fieldOfView = orthographic;
    fieldOfView["verticalFovDegrees"] = 60;
    EXPECT_TRUE(HasDiagnostic(load(fieldOfView), "Runtime.Scene.CameraInvalid"));

    const Json perspective = {{"farClip", 100}, {"nearClip", 0.1}, {"verticalFovDegrees", 60},
        {"primary", true}, {"projection", "Perspective"}, {"type", "Camera"}};
    const auto perspectiveLoaded = load(perspective);
    ASSERT_TRUE(perspectiveLoaded.Succeeded());
    EXPECT_DOUBLE_EQ(perspectiveLoaded.value->entities.front().orthographicSize, 0.0);
    std::error_code ignored;
    std::filesystem::remove_all(root, ignored);
}

TEST(RuntimeSceneArtifactLoaderTests, ReadsKindsPlacesAndTheSceneDimension)
{
    const auto root = Temporary("scene-kinds");
    const auto path = root / "scene.json";
    const auto load = [&](Json payload)
    {
        Write(path, ArtifactBytes("game.scene", "runtime.scene", std::move(payload)));
        return LoadRuntimeSceneArtifact(path);
    };
    auto payload = PhysicsScenePayload();
    payload["schemaVersion"] = 3;
    payload["dimension"] = "2D";
    payload["entities"][0]["kind"] = "PhysicsBody";
    payload["entities"][0]["place"] = "ServerStorage";
    const auto loaded = load(payload);
    ASSERT_TRUE(loaded.Succeeded()) << loaded.diagnostics.front().code;
    EXPECT_TRUE(loaded.value->twoDimensional);
    EXPECT_EQ(loaded.value->entities.front().kind, "PhysicsBody");
    EXPECT_EQ(loaded.value->entities.front().place, RuntimeScenePlace::ServerStorage);
    // Bodies and colliders are as welcome in schema 3 as in schema 2.
    EXPECT_TRUE(loaded.value->entities.front().rigidBody.has_value());

    auto flat = payload;
    flat["dimension"] = "3D";
    flat["entities"][0]["place"] = "PlayerTemplate";
    const auto threeD = load(flat);
    ASSERT_TRUE(threeD.Succeeded());
    EXPECT_FALSE(threeD.value->twoDimensional);
    EXPECT_EQ(threeD.value->entities.front().place, RuntimeScenePlace::PlayerTemplate);

    auto noKind = payload;
    noKind["entities"][0].erase("kind");
    EXPECT_TRUE(HasDiagnostic(load(noKind), "Runtime.Scene.EntityInvalid"));
    auto badKind = payload;
    badKind["entities"][0]["kind"] = "Spaceship";
    EXPECT_TRUE(HasDiagnostic(load(badKind), "Runtime.Scene.EntityInvalid"));
    auto badPlace = payload;
    badPlace["entities"][0]["place"] = "Attic";
    EXPECT_TRUE(HasDiagnostic(load(badPlace), "Runtime.Scene.EntityInvalid"));
    auto noDimension = payload;
    noDimension.erase("dimension");
    EXPECT_TRUE(HasDiagnostic(load(noDimension), "Runtime.Scene.PayloadInvalid"));
    // Schema 2 knows neither field.
    auto older = payload;
    older["schemaVersion"] = 2;
    older.erase("dimension");
    EXPECT_TRUE(HasDiagnostic(load(older), "Runtime.Scene.EntityInvalid"));
    older["entities"][0].erase("kind");
    older["entities"][0].erase("place");
    const auto two = load(older);
    ASSERT_TRUE(two.Succeeded());
    EXPECT_EQ(two.value->entities.front().place, RuntimeScenePlace::World);
    EXPECT_TRUE(two.value->entities.front().kind.empty());
    std::error_code ignored;
    std::filesystem::remove_all(root, ignored);
}

TEST(RuntimeSceneArtifactLoaderTests, ReadsTwoDimensionalJoints)
{
    const auto root = Temporary("scene-joints");
    const auto path = root / "scene.json";
    const auto load = [&](Json payload)
    {
        Write(path, ArtifactBytes("game.scene", "runtime.scene", std::move(payload)));
        return LoadRuntimeSceneArtifact(path);
    };
    auto payload = PhysicsScenePayload();
    payload["schemaVersion"] = 3;
    payload["dimension"] = "2D";
    payload["entities"][0]["kind"] = "PhysicsBody";
    payload["entities"][0]["place"] = "World";
    const auto id = payload["entities"][0]["entityId"].get<std::string>();
    auto& components = payload["entities"][0]["components"];
    components.push_back({{"type", "Joint2D"}, {"joint", "Hinge"}, {"connectedEntityId", ""},
        {"anchor", {-0.5, 0}}, {"limit", {-1.5, 1.5}}, {"motor", {2, 50}}, {"breakForce", 300}});
    components.push_back({{"type", "Joint2D"}, {"joint", "Slider"}, {"connectedEntityId", ""},
        {"anchor", {0, 0}}, {"axis", {0, 1}}, {"spring", {2, 0.5}}, {"collideConnected", true}});
    const auto loaded = load(payload);
    ASSERT_TRUE(loaded.Succeeded()) << loaded.diagnostics.front().code;
    const auto& joints = loaded.value->entities.front().joints2D;
    ASSERT_EQ(joints.size(), 2u);
    EXPECT_EQ(joints[0].joint, "Hinge");
    EXPECT_TRUE(joints[0].connectedEntityId.empty());
    EXPECT_DOUBLE_EQ(joints[0].anchor[0], -0.5);
    ASSERT_TRUE(joints[0].limit.has_value());
    EXPECT_DOUBLE_EQ((*joints[0].limit)[1], 1.5);
    EXPECT_DOUBLE_EQ((*joints[0].motor)[1], 50.0);
    EXPECT_DOUBLE_EQ(joints[0].breakForce, 300.0);
    EXPECT_FALSE(joints[0].spring.has_value());
    EXPECT_EQ(joints[1].joint, "Slider");
    EXPECT_DOUBLE_EQ(joints[1].axis[1], 1.0);
    EXPECT_TRUE(joints[1].collideConnected);

    const auto broken = [&](const char* key, Json value)
    {
        auto changed = payload;
        changed["entities"][0]["components"].back()[key] = std::move(value);
        return HasDiagnostic(load(changed), "Runtime.Scene.Joint2DInvalid");
    };
    EXPECT_TRUE(broken("joint", "Rope"));
    EXPECT_TRUE(broken("limit", Json::array({1, -1})));
    EXPECT_TRUE(broken("axis", Json::array({0, 0})));
    EXPECT_TRUE(broken("connectedAnchor", Json::array({0, 1}))) << "only a Distance joint has a far end";
    EXPECT_TRUE(broken("connectedEntityId", id)) << "an object can't hold on to itself";
    EXPECT_TRUE(broken("spring", Json::array({100, 0.5})));
    EXPECT_TRUE(broken("breakForce", -1));
    EXPECT_TRUE(broken("colour", "red"));
    auto missing = payload;
    missing["entities"][0]["components"].back()["connectedEntityId"] = "nowhere";
    EXPECT_TRUE(HasDiagnostic(load(missing), "Runtime.Scene.Joint2DTargetMissing"));
    auto threeD = payload;
    threeD["dimension"] = "3D";
    EXPECT_TRUE(HasDiagnostic(load(threeD), "Runtime.Scene.Joint2DInvalid")) << "joints are for 2D scenes";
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
