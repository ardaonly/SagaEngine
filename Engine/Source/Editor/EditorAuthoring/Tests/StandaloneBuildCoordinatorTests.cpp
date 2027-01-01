// SPDX-License-Identifier: MPL-2.0

#include "SagaEditor/Standalone/GameExport.h"
#include "StandaloneBuildCoordinatorTestsSupport.h"
#include "SagaEditor/Standalone/ExportedGame.h"
#include "SagaRuntime/Play/ExportRunPaths.hpp"
#include "SagaEditor/Standalone/GameExportPreflight.h"
#include "SagaEditor/Standalone/StandaloneBuildCoordinator.h"
#include "SagaEditor/Project/GenerationPaths.h"

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <atomic>
#include <chrono>
#include <fstream>
#include <iterator>
#include <set>
#include <stdexcept>
namespace SagaEditor::Tests
{
namespace fs = std::filesystem;

TEST_F(StandaloneBuildCoordinatorTests, RunsThePublishedLauncherWithFreshMatchingReportsAndGracefulStop)
{
    request.launcherName = "Night Flight";
    request.outputDirectory = root / "Game folder";
    request.distribution = GameDistribution::GameAndServer;
    const auto build = StandaloneBuildCoordinator{}.Build(request,
        [this](const auto& source, const auto& candidate, const auto& options)
        { return Execute(source, candidate, options); });
    ASSERT_TRUE(build.Succeeded());
    const auto game = ExportedGame::From(build, {});
    EXPECT_EQ(game.launcher, GameLauncherFile(request.launcherName));
    const auto shared = StandaloneDataDirectory(game.folder) / "Project/Build/Editor/Play/standalone-test";
    Write(shared / "stop-server-v1.json", "other server");
    std::set<fs::path> reports;
    for (bool server : {false, true})
    {
        ExportRunOptions options;
        options.server = server;
        options.console = true;
        ExportRunControl control;
        const auto run = RunExportedGame(game, options, control, [&](const ToolProcessRequest& process)
        {
            EXPECT_EQ(process.workingDirectory, game.folder);
            EXPECT_EQ(process.executable, game.folder / (server ? StandaloneServerLauncherPath() : game.launcher));
            EXPECT_TRUE(process.superviseLauncher);
            EXPECT_EQ(process.arguments.at(process.arguments.size() - 2), "--export-run");
#ifdef _WIN32
            EXPECT_EQ(process.arguments.front(), "--console");
#endif
            const auto paths = SagaRuntime::Play::ExportRunPaths::ForId(process.arguments.back()).value();
            EXPECT_TRUE(paths.CanStart());
            EXPECT_TRUE(reports.insert(paths.directory).second);
            nlohmann::json record{{"schemaVersion", 1}, {"status", "Ready"}, {"playSessionId", game.session},
                {"canonicalLaunchManifestHash", game.hashes.at("launchManifest")}};
            Write(paths.ready, record.dump());
            process.onPoll();
            EXPECT_GE(control.readyMs.load(), 0);
            EXPECT_FALSE(process.cancellationRequested());
            control.stop = true;
            EXPECT_TRUE(process.cancellationRequested());
            process.requestCancellation();
            EXPECT_TRUE(fs::is_regular_file(paths.stop));
            record["status"] = "Succeeded";
            record["exitCode"] = 0;
            record["shutdownClassification"] = "GracefulStop";
            record["framesExecuted"] = 42;
            Write(paths.result, record.dump());
            ToolProcessResult result;
            result.exitCode = 0;
            result.classification = ToolProcessExitClassification::Cancelled;
            result.shutdownClassification = ToolProcessShutdownClassification::Graceful;
            return result;
        });
        EXPECT_TRUE(run.succeeded) << run.issue;
        EXPECT_TRUE(run.stopped);
        EXPECT_EQ(run.frames, 42U);
        EXPECT_EQ(Read(shared / "stop-server-v1.json"), "other server");
        if (!run.reports.empty()) fs::remove_all(run.reports);
    }
}

TEST_F(StandaloneBuildCoordinatorTests, RejectsBrokenOrUnrelatedRunsAndChecksEveryRetry)
{
    request.distribution = GameDistribution::Client;
    const auto build = StandaloneBuildCoordinator{}.Build(request,
        [this](const auto& source, const auto& candidate, const auto& options)
        { return Execute(source, candidate, options); });
    ASSERT_TRUE(build.Succeeded());
    const auto game = ExportedGame::From(build, {{}, "Archive full"});
    EXPECT_TRUE(game.zip.empty());
    EXPECT_EQ(game.zipProblem, "Archive full");
    ExportRunOptions options;
    int calls = 0;
    const auto attempt = [&](int scenario)
    {
        ExportRunControl control;
        const auto result = RunExportedGame(game, options, control, [&](const ToolProcessRequest& process)
        {
            ++calls;
#ifdef _WIN32
            EXPECT_EQ(process.arguments.at(0), "--net-join");
            EXPECT_EQ(process.arguments.at(1), options.address);
            EXPECT_EQ(process.arguments.at(3), options.playerName);
#else
            EXPECT_EQ(process.arguments.at(0), options.address);
            EXPECT_EQ(process.arguments.at(1), options.playerName);
#endif
            const auto paths = SagaRuntime::Play::ExportRunPaths::ForId(process.arguments.back()).value();
            nlohmann::json record{{"schemaVersion", 1}, {"playSessionId", "stale"},
                {"canonicalLaunchManifestHash", game.hashes.at("launchManifest")}, {"status", "Ready"}};
            Write(paths.ready, record.dump());
            process.onPoll();
            EXPECT_LT(control.readyMs.load(), 0);
            if (scenario > 0)
            {
                record["playSessionId"] = game.session;
                record["status"] = scenario == 1 ? "Succeeded" : "Failed";
                record["shutdownClassification"] = "Clean";
                record["exitCode"] = 0;
                record["runtimeDiagnostics"] = nlohmann::json::array({
                    {{"code", "Game.Script"}, {"message", "Start failed"}}});
                Write(paths.result, record.dump());
            }
            ToolProcessResult outcome;
            outcome.classification = ToolProcessExitClassification::Succeeded;
            outcome.exitCode = 0;
            return outcome;
        });
        EXPECT_FALSE(result.succeeded);
        if (!result.reports.empty()) fs::remove_all(result.reports);
        return result.issue;
    };
    EXPECT_FALSE(attempt(0).empty());
    options.address = "--console";
    EXPECT_FALSE(attempt(0).empty());
    EXPECT_EQ(calls, 0);
    options.address = "localhost:27111";
    options.playerName = "Night Owl";
    EXPECT_NE(attempt(0).find("startup"), std::string::npos);
    EXPECT_NE(attempt(1).find("startup"), std::string::npos);
    EXPECT_NE(attempt(2).find("Game.Script"), std::string::npos);
    EXPECT_EQ(calls, 3);
    ExportRunControl cancelled;
    cancelled.stop = true;
    auto early = RunExportedGame(game, options, cancelled, [](const ToolProcessRequest&)
    {
        ADD_FAILURE() << "Cancelled before launch";
        return ToolProcessResult{};
    });
    EXPECT_TRUE(early.stopped);
    EXPECT_TRUE(early.reports.empty());
    ExportRunControl forced;
    auto timeout = RunExportedGame(game, options, forced, [](const ToolProcessRequest&)
    {
        ToolProcessResult process;
        process.classification = ToolProcessExitClassification::Cancelled;
        process.shutdownClassification = ToolProcessShutdownClassification::Forced;
        return process;
    });
    EXPECT_FALSE(timeout.succeeded);
    EXPECT_NE(timeout.issue.find("terminated"), std::string::npos);
    if (!timeout.reports.empty()) fs::remove_all(timeout.reports);
    const auto data = StandaloneDataDirectory(game.folder);
    for (const auto& file : {game.folder / game.launcher, data / "StandaloneRun.saga.json",
             data / "bin" / StandaloneRuntimeFileName(),
             data / "Project/Build/Editor/Play/standalone-test/Transport/local-launch-envelope-v1.json"})
    {
        const auto bytes = Read(file);
        Write(file, "replaced");
        EXPECT_NE(attempt(0).find("changed"), std::string::npos);
        Write(file, bytes);
    }
    EXPECT_EQ(calls, 3);
}

TEST_F(StandaloneBuildCoordinatorTests, ExportSettingsAreOptionalAndPreserveOtherProfiles)
{
    const auto path = request.buildProfilesPath;
    fs::remove(path);
    GameExportSettings settings;
    ASSERT_TRUE(ReadGameExportSettings(project, "First Game", settings).empty());
    EXPECT_FALSE(fs::exists(path));
    EXPECT_TRUE(settings.options.createZip);
    EXPECT_EQ(settings.options.mode, GameExportMode::Release);
    EXPECT_EQ(settings.options.distribution, GameDistribution::GameOnly);
    EXPECT_FALSE(settings.options.server.openPort);
    EXPECT_FALSE(settings.options.developmentZip);
    EXPECT_EQ(settings.options.developmentConsole, "Always");
    EXPECT_EQ(settings.options.gameName, "First Game");
    EXPECT_EQ(settings.options.consoleMode, "OnDemand");
    EXPECT_EQ(ResolveGameIdentity(settings.options, "Fallback").title, "First Game");
#ifdef _WIN32
    EXPECT_EQ(GameLauncherFile(GameLauncherStem(settings.options)), "First Game.exe");
#endif
    EXPECT_EQ(GameLauncherFile(settings.options.launcherName), StandaloneLauncherFileName());
    ASSERT_TRUE(SaveGameExportSettings(project, settings).empty());
    const auto initial = nlohmann::json::parse(Read(path));
    EXPECT_EQ(initial.at("profiles").at(0).at("kind"), "Standalone");

    const auto other = R"({"schemaVersion":1,"future":7,"profiles":[{"id":"perf","kind":"Diagnostics","requestedCounters":["memory"]},{"id":"game","kind":"Standalone"}],"gameExport":{"custom":3,"server":{"future":9},"development":{"future":8}}})";
    Write(path, other);
    EXPECT_FALSE(SaveGameExportSettings(project, settings).empty());
    EXPECT_EQ(Read(path), other);
    ASSERT_TRUE(ReadGameExportSettings(project, "First Game", settings).empty());
    EXPECT_EQ(settings.options.distribution, GameDistribution::GameAndServer);
    settings.options = {"Yıldız Tozu", "Start Here", false, "Always",
                        {"Star Dust", "North Studio", "0.8.17.1", {}}};
    settings.options.mode = GameExportMode::Development;
    settings.options.distribution = GameDistribution::DedicatedServer;
    settings.options.server = {30123, 32, 120, true};
    EXPECT_TRUE(settings.options.packContent);
    EXPECT_FALSE(settings.options.Packed());
    settings.options.packContent = false;
    settings.options.developmentPackContent = true;
    settings.options.developmentZip = true;
    settings.options.developmentConsole = "Disabled";
    settings.exportsRoot = root / "Private Folder";
    ASSERT_TRUE(SaveGameExportSettings(project, settings).empty());
    const auto saved = Read(path);
    EXPECT_EQ(saved.find("Private Folder"), std::string::npos);
    const auto doc = nlohmann::json::parse(saved);
    EXPECT_EQ(doc["profiles"], nlohmann::json::parse(other)["profiles"]);
    EXPECT_EQ(doc["future"], 7);
    EXPECT_EQ(doc["gameExport"]["custom"], 3);
    EXPECT_EQ(doc["gameExport"]["development"]["future"], 8);
    EXPECT_EQ(doc["gameExport"]["server"]["future"], 9);
    GameExportSettings reopened;
    ASSERT_TRUE(ReadGameExportSettings(project, "First Game", reopened).empty());
    EXPECT_EQ(reopened.options.gameName, settings.options.gameName);
    EXPECT_EQ(reopened.options.launcherName, "Start Here");
    EXPECT_EQ(reopened.options.consoleMode, "Always");
    EXPECT_EQ(reopened.options.identity.title, "Star Dust");
    EXPECT_EQ(reopened.options.identity.company, "North Studio");
    EXPECT_EQ(reopened.options.identity.version, "0.8.17.1");
    EXPECT_FALSE(reopened.options.createZip);
    EXPECT_EQ(reopened.options.mode, GameExportMode::Development);
    EXPECT_TRUE(reopened.options.ZipEnabled());
    EXPECT_FALSE(reopened.options.packContent);
    EXPECT_TRUE(reopened.options.Packed());
    EXPECT_EQ(reopened.options.distribution, GameDistribution::DedicatedServer);
    EXPECT_EQ(reopened.options.server.port, 30123);
    EXPECT_EQ(reopened.options.server.maxPlayers, 32);
    EXPECT_EQ(reopened.options.server.playerRange, 120);
    EXPECT_TRUE(reopened.options.server.openPort);
    EXPECT_EQ(reopened.options.ConsoleMode(), "Disabled");
    EXPECT_EQ(reopened.profileRevision, settings.profileRevision);
    auto invalid = doc;
    invalid["gameExport"]["packContent"] = 1;
    Write(path, invalid.dump());
    EXPECT_FALSE(ReadGameExportSettings(project, "First Game", reopened).empty());
    invalid = doc;
    invalid["gameExport"]["distribution"] = "Unknown";
    Write(path, invalid.dump());
    EXPECT_FALSE(ReadGameExportSettings(project, "First Game", reopened).empty());
    for (const auto& server : nlohmann::json::parse(
        R"([{"port":0},{"port":65536},{"port":20.5},{"maxPlayers":65},{"playerRange":-1},{"openPort":1}])"))
    {
        invalid = doc;
        invalid["gameExport"]["server"] = server;
        Write(path, invalid.dump());
        EXPECT_FALSE(ReadGameExportSettings(project, "First Game", reopened).empty()) << server.dump();
    }
    invalid = doc;
    invalid["gameExport"]["mode"] = "Preview";
    Write(path, invalid.dump());
    EXPECT_FALSE(ReadGameExportSettings(project, "First Game", reopened).empty());
    invalid = doc;
    invalid["gameExport"]["development"]["createZip"] = "yes";
    Write(path, invalid.dump());
    EXPECT_FALSE(ReadGameExportSettings(project, "First Game", reopened).empty());
    invalid = doc;
    invalid["gameExport"]["development"]["consoleMode"] = "Sometimes";
    Write(path, invalid.dump());
    EXPECT_FALSE(ReadGameExportSettings(project, "First Game", reopened).empty());
    invalid = doc;
    invalid["gameExport"]["consoleMode"] = "Sometimes";
    Write(path, invalid.dump());
    EXPECT_FALSE(ReadGameExportSettings(project, "First Game", reopened).empty());
    Write(path, "{broken");
    EXPECT_FALSE(SaveGameExportSettings(project, settings).empty());
    EXPECT_EQ(Read(path), "{broken");
}

TEST_F(StandaloneBuildCoordinatorTests, InvalidNamesCannotEscapeOrReplaceOtherLaunchers)
{
    GameExportSettings settings{{"Game", "Start", true}, root, {}};
    for (const auto* version : {"", "1.0", "1.2.3.", "1.2.3.4.5", "-1.0.0", "1.65536.0", "1.x.2"})
    {
        settings.options.identity.version = version;
        EXPECT_FALSE(CheckGameExportSettings(settings).empty()) << version;
    }
    settings.options.identity.version = "1.2.65535.0";
    EXPECT_TRUE(CheckGameExportSettings(settings).empty());
    for (const auto* name : {"..", "../outside", "a/b", "C:\\game", "CON", "NUL.txt", "x."})
    {
        settings.options.gameName = name;
        EXPECT_FALSE(CheckGameExportSettings(settings).empty()) << name;
    }
    settings.options.gameName = "Game";
    for (const auto* name : {"../Game", "Join", "SeRvEr", "bin", "Project", "game.exe", "play.cmd"})
    {
        settings.options.launcherName = name;
        EXPECT_FALSE(CheckGameExportSettings(settings).empty()) << name;
    }
    request.launcherName = "../outside";
    const auto result = StandaloneBuildCoordinator{}.Build(request);
    ASSERT_FALSE(result.Succeeded());
    ASSERT_FALSE(result.diagnostics.empty());
    EXPECT_EQ(result.diagnostics.front().code, "Build.Launcher.NameInvalid");
    EXPECT_FALSE(fs::exists(request.outputDirectory));
}

TEST_F(StandaloneBuildCoordinatorTests, StreamingInventoryMatchesDocumentHashesAcrossChunkBoundaries)
{
    const auto path = root / "archive.bin";
    std::error_code error;
    EXPECT_TRUE(HashDocumentFile(path, error).empty());
    EXPECT_TRUE(error);
    for (const auto size : {0, 65535, 65536, 131073})
    {
        std::string bytes(static_cast<std::size_t>(size), '\0');
        if (!bytes.empty()) bytes.back() = 'x';
        Write(path, bytes);
        EXPECT_EQ(HashDocumentFile(path, error), HashDocumentBytes(bytes));
        EXPECT_FALSE(error);
    }
}

TEST_F(StandaloneBuildCoordinatorTests, PacksContentAndRejectsAChangedObjectBeforePublication)
{
    request.packContent = true;
    const auto publish = [&](bool corrupt)
    {
        return StandaloneBuildCoordinator{}.Build(request,
            [&](const auto& source, const auto& candidate, const auto& build)
            {
                auto execution = Execute(source, candidate, build);
                if (corrupt)
                {
                    const nlohmann::json paths = nlohmann::json::parse(Read(execution.localEnvelopePath));
                    Write(paths["artifacts"]["scene.demo"].get<std::string>(), "changed");
                }
                return execution;
            });
    };
    const auto result = publish(false);
    ASSERT_TRUE(result.Succeeded()) << (result.diagnostics.empty() ? "" : result.diagnostics.front().message);
    const auto data = request.outputDirectory / "Data";
    const auto session = data / "Project/Build/Editor/Play/standalone-test";
    const auto file = data / "Project/Content.pak";
    ASSERT_TRUE(fs::is_regular_file(file));
    EXPECT_FALSE(fs::exists(session / "Content/objects"));
    EXPECT_FALSE(fs::exists(session / "Content/manifests/current.json"));
    EXPECT_FALSE(fs::exists(session / "Transport/content-result.json"));
    EXPECT_EQ(result.contentObjects, 1U);
    EXPECT_EQ(result.contentBytes, std::string_view(R"({"asset":"demo"})").size());
    EXPECT_EQ(result.packBytes, fs::file_size(file));
    EXPECT_GT(result.totalBytes, result.packBytes);
    EXPECT_GT(result.totalFiles, 1U);
    for (const auto* name : {"local-launch-envelope-v1.json", "server-launch-v1.json"})
    {
        const auto envelope = nlohmann::json::parse(Read(session / "Transport" / name));
        EXPECT_FALSE(envelope["artifacts"].contains("content.current"));
        EXPECT_EQ(envelope.at("contentIndexHash"), result.artifactHashes.at("contentIndex"));
    }
    const auto before = Hash(file);
    const auto failed = publish(true);
    EXPECT_FALSE(failed.Succeeded());
    ASSERT_FALSE(failed.diagnostics.empty());
    EXPECT_EQ(failed.diagnostics.front().code, "Build.Content.Invalid");
    EXPECT_EQ(Hash(file), before);
}

TEST_F(StandaloneBuildCoordinatorTests, DevelopmentStagesVerifiedSymbolsAndProtectsTheLastGoodBuild)
{
    std::vector<DocumentDiagnostic> diagnostics;
    const auto release = StandaloneBuildCoordinator::Capture(request, diagnostics);
    ASSERT_TRUE(release.has_value());
    request.exportMode = GameExportMode::Development;
    bool tamper = false;
    const auto build = [&]
    {
        return StandaloneBuildCoordinator{}.Build(request,
            [&](const auto& source, const auto& candidate, const auto& settings)
            {
                auto execution = Execute(source, candidate, settings);
                if (tamper) Write(execution.scriptSymbols, "BSJB-modified");
                return execution;
            });
    };
    const auto result = build();
    ASSERT_TRUE(result.Succeeded()) << (result.diagnostics.empty() ? "" : result.diagnostics.front().message);
    EXPECT_NE(result.snapshot.snapshotId, release->snapshotId);
    EXPECT_FALSE(result.nativeGameCode);
    EXPECT_FALSE(result.nativeGameCodeNeedsCppTools);
    const auto report = nlohmann::json::parse(StandaloneBuildCoordinator::SerializeReport(result));
    EXPECT_EQ(report.at("exportMode"), "Development");
    EXPECT_EQ(report.at("scriptBackend"), "Managed");
    const auto data = StandaloneDataDirectory(result.outputDirectory);
    const auto run = nlohmann::json::parse(Read(data / "StandaloneRun.saga.json"));
    EXPECT_EQ(run.at("exportMode"), "Development");
    EXPECT_EQ(run.at("scriptBackend"), "Managed");
    EXPECT_TRUE(fs::is_directory(data / "runtime/dotnet"));
    const auto debug = data / "Project/Diagnostics";
    const auto info = nlohmann::json::parse(Read(debug / "build.json"));
    const auto artifacts = data / "Project/Build/Editor/Scripting/Artifacts/objects";
    const auto pdb = artifacts / "b/game.pdb";
    EXPECT_EQ(Read(pdb), "BSJB-test-symbols");
    EXPECT_EQ(info.at("symbolsHash"), Hash(pdb));
    EXPECT_EQ((debug / info.at("symbols").get<std::string>()).lexically_normal(), pdb);
    EXPECT_FALSE(fs::exists(artifacts / "a/source_map_v1.json"));
    EXPECT_FALSE(fs::exists(data / "Project/Scripts/Game.cs"));
    const auto transport = data / "Project/Build/Editor/Play/standalone-test/Transport";
    const auto envelope = nlohmann::json::parse(Read(transport / "local-launch-envelope-v1.json"));
    EXPECT_EQ((transport / envelope.at("resultPath").get<std::string>()).lexically_normal(),
              debug / "runtime-result-v1.json");

    tamper = true;
    const auto failed = build();
    ASSERT_FALSE(failed.Succeeded());
    ASSERT_FALSE(failed.diagnostics.empty());
    EXPECT_EQ(failed.diagnostics.back().code, "Build.Development.SymbolsInvalid");
    EXPECT_EQ(Read(pdb), "BSJB-test-symbols");

    tamper = false;
    request.exportMode = GameExportMode::Release;
    const auto collision = build();
    ASSERT_FALSE(collision.Succeeded());
    EXPECT_TRUE(collision.preservedPreviousOutput);
    ASSERT_FALSE(collision.diagnostics.empty());
    EXPECT_EQ(collision.diagnostics.front().code, "Build.Publish.ProfileConflict");
    EXPECT_EQ(Read(pdb), "BSJB-test-symbols");
}

TEST_F(StandaloneBuildCoordinatorTests, PublishesSeparatePlayerClientAndHeadlessServerDistributions)
{
    const auto build = [&]
    {
        return StandaloneBuildCoordinator{}.Build(request,
            [&](const auto& source, const auto& candidate, const auto& settings)
            { return Execute(source, candidate, settings); });
    };
    std::set<std::string> snapshots;
    std::set<fs::path> folders;
    for (const auto choice : {GameDistribution::GameOnly, GameDistribution::Client,
                              GameDistribution::DedicatedServer, GameDistribution::GameAndServer})
    {
        SCOPED_TRACE(DistributionName(choice));
        request.distribution = choice;
        request.server = {27020, 12, 300, true};
        request.outputDirectory = GameExportDirectory(root, "Demo", request.exportMode, choice);
        GameExportOptions options;
        options.distribution = choice;
        request.launcherName = GameLauncherStem(options, "Demo");
        ASSERT_TRUE(folders.insert(request.outputDirectory).second);
        const auto result = build();
        ASSERT_TRUE(result.Succeeded()) << (result.diagnostics.empty() ? "" : result.diagnostics.front().message);
        EXPECT_TRUE(snapshots.insert(result.snapshot.snapshotId).second);
        const auto data = StandaloneDataDirectory(request.outputDirectory);
        const auto run = nlohmann::json::parse(Read(data / "StandaloneRun.saga.json"));
        EXPECT_EQ(run.at("distribution"), DistributionName(choice));
        const auto entry = request.outputDirectory / GameLauncherFile(request.launcherName);
        ASSERT_TRUE(fs::is_regular_file(entry));
        EXPECT_EQ(fs::exists(data / "Server"), IncludesServer(choice));
        EXPECT_EQ(fs::exists(data / StandaloneJoinFileName()), choice == GameDistribution::GameAndServer);
        EXPECT_EQ(fs::exists(data / "Project/Build/Editor/Play/standalone-test/Transport/server-launch-v1.json"),
                  IncludesServer(choice));
        if (IncludesServer(choice))
        {
            const auto settings = Read(data / "Server/server-settings.txt");
            for (const auto* value : {"port=27020", "max-players=12", "player-range=300", "open-port=yes"})
                EXPECT_NE(settings.find(value), std::string::npos);
        }
#ifdef _WIN32
        if (choice == GameDistribution::DedicatedServer) EXPECT_EQ(entry.filename(), "Demo Server.exe");
        for (const auto& file : fs::recursive_directory_iterator(data))
            EXPECT_NE(file.path().extension(), ".cmd");
#else
        EXPECT_EQ(Read(entry).find("--net-join") != std::string::npos, choice == GameDistribution::Client);
        EXPECT_EQ(Read(entry).find("/Server/start-server.sh") != std::string::npos,
                  choice == GameDistribution::DedicatedServer);
#endif
    }
    request.distribution = GameDistribution::GameOnly;
    const auto conflict = build();
    ASSERT_FALSE(conflict.Succeeded());
    ASSERT_FALSE(conflict.diagnostics.empty());
    EXPECT_EQ(conflict.diagnostics.front().code, "Build.Publish.ProfileConflict");
    EXPECT_TRUE(fs::exists(StandaloneDataDirectory(request.outputDirectory) / "Server/server-settings.txt"));
    request.server.port = -1;
    EXPECT_FALSE(build().Succeeded());
}

TEST_F(StandaloneBuildCoordinatorTests, PublishesCustomLauncherWithPlatformPermissions)
{
    request.launcherName = "Start Here";
    request.consoleMode = "Disabled";
    request.identity = {"Night Flight", "North Studio", "2.3.4.5", {}};
    const auto result = StandaloneBuildCoordinator{}.Build(request,
        [&](const auto& source, const auto& candidate, const auto& build)
        { return Execute(source, candidate, build); });
    ASSERT_TRUE(result.Succeeded()) << (result.diagnostics.empty() ? "" : result.diagnostics.front().message);
    const auto file = result.outputDirectory / GameLauncherFile(request.launcherName);
    EXPECT_TRUE(fs::is_regular_file(file));
    EXPECT_FALSE(fs::exists(result.outputDirectory / StandaloneLauncherFileName()));
    EXPECT_TRUE(fs::is_regular_file(StandaloneDataDirectory(result.outputDirectory) / StandaloneJoinFileName()));
    const auto run = nlohmann::json::parse(Read(StandaloneDataDirectory(result.outputDirectory) /
                                                 "StandaloneRun.saga.json"));
    EXPECT_EQ(run.at("title"), "Night Flight");
    EXPECT_EQ(run.at("exportMode"), "Release");
    EXPECT_FALSE(fs::exists(StandaloneDataDirectory(result.outputDirectory) / "Project/Diagnostics"));
    EXPECT_EQ(run.at("company"), "North Studio");
    EXPECT_EQ(run.at("version"), "2.3.4.5");
#ifdef _WIN32
    EXPECT_EQ(file.filename(), "Start Here.exe");
    EXPECT_TRUE(Read(file).starts_with("MZ"));
    EXPECT_EQ(run.at("consoleMode"), "Disabled");
    EXPECT_EQ(result.artifactHashes.at("launcher"), Hash(file));
    const std::wstring text = L"Night Flight";
    EXPECT_NE(Read(file).find(std::string(reinterpret_cast<const char*>(text.data()),
                                         text.size() * sizeof(wchar_t))), std::string::npos);
#else
    EXPECT_EQ(file.filename(), "Start Here");
    EXPECT_NE(fs::status(file).permissions() & fs::perms::owner_exec, fs::perms::none);
#endif
}

#ifdef _WIN32
TEST_F(StandaloneBuildCoordinatorTests, RejectsBrokenGameIconsBeforePublication)
{
    request.identity.iconPng = "bm90LXBuZw==";
    const auto result = StandaloneBuildCoordinator{}.Build(request,
        [&](const auto& source, const auto& candidate, const auto& settings)
        { return Execute(source, candidate, settings); });
    ASSERT_FALSE(result.Succeeded());
    ASSERT_FALSE(result.diagnostics.empty());
    EXPECT_EQ(result.diagnostics.back().code, "Build.Stage.LauncherResourcesFailed");
    EXPECT_FALSE(fs::exists(request.outputDirectory));
}

TEST_F(StandaloneBuildCoordinatorTests, UpgradesFlatExportAndPreservesChangedLauncher)
{
    const auto output = request.outputDirectory;
    const auto runtime = output / "bin" / StandaloneRuntimeFileName();
    Write(runtime, "previous runtime");
    Write(output / "Play.cmd", "previous script");
    const std::string snapshot(64, 'a');
    const nlohmann::json identity = {{"snapshotId", snapshot},
        {"artifacts", {{"snapshot", snapshot}, {"executable", Hash(runtime)}}}};
    Write(output / "StandaloneManifest.saga.json", nlohmann::json({
        {"contentIdentity", identity}, {"contentIdentityHash", HashDocumentBytes(identity.dump() + "\n").substr(7)},
        {"schemaVersion", 1}}).dump());

    const auto build = [&]
    {
        return StandaloneBuildCoordinator{}.Build(request,
            [&](const auto& source, const auto& candidate, const auto& settings)
            { return Execute(source, candidate, settings); });
    };
    request.launcherName = "Y\xc4\xb1ld\xc4\xb1z Tozu";
    const auto first = build();
    ASSERT_TRUE(first.Succeeded());
    EXPECT_FALSE(fs::exists(output / "Play.cmd"));
    const auto launcher = output / GameLauncherFile(request.launcherName);
    ASSERT_TRUE(fs::is_regular_file(launcher));
    ASSERT_TRUE(build().Succeeded());
    Write(launcher, "changed");
    const auto next = build();
    EXPECT_FALSE(next.Succeeded());
    EXPECT_EQ(Read(launcher), "changed");
}
#endif

TEST_F(StandaloneBuildCoordinatorTests, CapturesMaterializesAndPublishesOneImmutableSnapshot)
{
    std::vector<StandaloneBuildProgress> progress;
    request.progress = [&](const auto& value) { progress.push_back(value); };
    const auto result = StandaloneBuildCoordinator{}.Build(request,
        [&](const auto& source, const auto& candidate, const auto& build)
        { return Execute(source, candidate, build); });

    ASSERT_TRUE(result.Succeeded()) << (result.diagnostics.empty() ? "" :
        result.diagnostics.front().code + ": " + result.diagnostics.front().message);
    EXPECT_EQ(result.snapshot.snapshotId.size(), 64U);
    EXPECT_EQ(result.snapshot.schemaVersion, 2);
    EXPECT_FALSE(result.snapshot.managedRuntimeClosure.entries.empty());
    EXPECT_EQ(result.snapshot.managedRuntimeClosure.hash.size(), 64U);
    EXPECT_TRUE(fs::is_regular_file(result.manifestPath));
    const auto data = StandaloneDataDirectory(request.outputDirectory);
    EXPECT_EQ(result.manifestPath.parent_path(), data);
    const auto run = nlohmann::json::parse(Read(data / "StandaloneRun.saga.json"));
    EXPECT_EQ(run["arguments"][1],
        "Project/Build/Editor/Play/standalone-test/Transport/local-launch-envelope-v1.json");
    EXPECT_EQ(run["executable"], "bin/" + StandaloneRuntimeFileName().string());
    EXPECT_EQ(nlohmann::json::parse(Read(data / "StandalonePublication.saga.json"))["destination"], ".");
#ifdef _WIN32
    EXPECT_EQ(run["consoleMode"], "OnDemand");
#endif
    EXPECT_EQ(data, request.outputDirectory / "Data");
    EXPECT_EQ(std::distance(fs::directory_iterator(request.outputDirectory),
                            fs::directory_iterator{}), 2);
    // The game ships what the runtime reads, never the creator's sources.
    EXPECT_FALSE(fs::exists(data / "Project/BuildInputSnapshot.json"));
    EXPECT_FALSE(fs::exists(data / "Project/Scripts/Game.cs"));
    EXPECT_FALSE(fs::exists(data / "Project/Game.sagaproj"));
    EXPECT_FALSE(fs::exists(data / "Project/BuildProfiles.saga.json"));
    EXPECT_TRUE(fs::is_regular_file(data / "Project/SagaPackage.lock"));
    // Editor-only artifacts that describe the code stay behind.
    EXPECT_TRUE(fs::is_regular_file(data /
        "Project/Build/Editor/Scripting/Artifacts/objects/b/game.dll"));
    EXPECT_FALSE(fs::exists(data /
        "Project/Build/Editor/Scripting/Artifacts/objects/a/source_map_v1.json"));
    EXPECT_FALSE(fs::exists(data / "Project/Build/Packages"));
    const auto envelope = nlohmann::json::parse(Read(data /
        "Project/Build/Editor/Play/standalone-test/Transport/local-launch-envelope-v1.json"));
    EXPECT_EQ(envelope["artifacts"]["packages.tracked-lock"], "../../../../../SagaPackage.lock");
    EXPECT_TRUE(fs::is_regular_file(
        data / "bin" / StandaloneRuntimeFileName()));
    // The publication carries the captured private runtime and one launcher.
    EXPECT_TRUE(fs::is_regular_file(data /
        "runtime/dotnet/host/fxr/10.0.10/libhostfxr.so"));
    EXPECT_FALSE(fs::exists(data / "tools"));
    const auto launcher = request.outputDirectory / StandaloneLauncherFileName();
    ASSERT_TRUE(fs::is_regular_file(launcher));
    std::ifstream launcherInput(launcher, std::ios::binary);
    const std::string launcherText{std::istreambuf_iterator<char>(launcherInput), {}};
#ifdef _WIN32
    EXPECT_TRUE(launcherText.starts_with("MZ"));
#else
    EXPECT_NE(fs::status(launcher).permissions() & fs::perms::owner_exec, fs::perms::none);
    EXPECT_NE(launcherText.find("$root/bin/SagaRuntime"), std::string::npos);
#endif
    EXPECT_EQ(launcherText.find(request.outputDirectory.string()), std::string::npos);
    const auto server = request.outputDirectory / StandaloneServerLauncherPath();
    const auto join = data / StandaloneJoinFileName();
    ASSERT_TRUE(fs::is_regular_file(server));
    ASSERT_TRUE(fs::is_regular_file(join));
    EXPECT_TRUE(fs::is_regular_file(data / "Server/README.txt"));
    const auto settings = Read(data / "Server/server-settings.txt");
    EXPECT_NE(settings.find("player-range=0"), std::string::npos);
    EXPECT_NE(settings.find("open-port=no"), std::string::npos);
    EXPECT_EQ(run.at("distribution"), "GameAndServer");
    const auto serverEnvelope = nlohmann::json::parse(Read(data /
        "Project/Build/Editor/Play/standalone-test/Transport/server-launch-v1.json"));
    EXPECT_EQ(serverEnvelope.at("stopPath"), "../stop-server-v1.json");
    EXPECT_EQ(serverEnvelope.at("artifacts"), envelope.at("artifacts"));
#ifdef _WIN32
    EXPECT_EQ(Hash(server), Hash(launcher));
    EXPECT_EQ(Hash(join), Hash(launcher));
    EXPECT_EQ(Hash(data / "Server/Stop Server.exe"), Hash(launcher));
    EXPECT_FALSE(fs::exists(data / "Join.cmd"));
    EXPECT_FALSE(fs::exists(data / "Server/start-server.cmd"));
#else
    EXPECT_NE(Read(server).find("--headless --net-server"), std::string::npos);
    EXPECT_NE(Read(server).find("--net-interest"), std::string::npos);
    EXPECT_NE(Read(server).find("--net-open-port"), std::string::npos);
    EXPECT_NE(Read(server).find("standalone-test/stop-server-v1.json"), std::string::npos);
    EXPECT_NE(Read(server).find("Transport/server-launch-v1.json"), std::string::npos);
    EXPECT_NE(Read(join).find("--net-join"), std::string::npos);
    EXPECT_NE(Read(join).find("Transport/local-launch-envelope-v1.json"), std::string::npos);
    EXPECT_NE(fs::status(server).permissions() & fs::perms::owner_exec, fs::perms::none);
    EXPECT_NE(fs::status(join).permissions() & fs::perms::owner_exec, fs::perms::none);
#endif
    EXPECT_EQ(progress.back().state, StandaloneBuildState::Succeeded);
    EXPECT_EQ(StandaloneBuildCoordinator::CompareReproducibility(result, result).Name(),
              "byte-reproducible");
}

} // namespace SagaEditor::Tests
