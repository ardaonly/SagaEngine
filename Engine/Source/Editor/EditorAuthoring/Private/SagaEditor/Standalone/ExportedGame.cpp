// SPDX-License-Identifier: MPL-2.0

#include "SagaEditor/Standalone/ExportedGame.h"
#include "SagaRuntime/Play/ExportRunPaths.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <exception>
#include <fstream>
#include <optional>
#include <random>
#include <system_error>

#ifndef _WIN32
#include <sys/stat.h>
#endif

namespace SagaEditor
{
namespace
{
using Json = nlohmann::json;
using Paths = SagaRuntime::Play::ExportRunPaths;
using Clock = std::chrono::steady_clock;
namespace fs = std::filesystem;

std::optional<Paths> Reserve(std::string& id)
{
    std::random_device random;
    std::uniform_int_distribution<int> digit(0, 15);
    id.resize(32);
    for (auto& c : id) c = "0123456789abcdef"[digit(random)];
    const auto paths = Paths::ForId(id);
    if (!paths) return {};
#ifdef _WIN32
    std::error_code error;
    if (!fs::create_directory(paths->directory, error)) return {};
#else
    if (::mkdir(paths->directory.c_str(), 0700) != 0) return {};
#endif
    return paths;
}

bool MatchesFile(const ExportedGame& game, const fs::path& relative, const char* key)
{
    const auto expected = game.hashes.find(key);
    if (expected == game.hashes.end() || expected->second.empty() || relative.has_root_path())
        return false;
    std::error_code error;
    auto path = game.folder;
    for (const auto& name : relative)
    {
        if (name == ".." || name == "." || name.empty()) return false;
        path /= name;
        if (fs::is_symlink(fs::symlink_status(path, error)) || error) return false;
    }
    return fs::is_regular_file(path, error) && !error &&
        HashDocumentFile(path, error) == expected->second && !error;
}

bool Unchanged(const ExportedGame& game, bool extraServer)
{
    std::error_code error;
    if (!game.folder.is_absolute() || !fs::is_directory(fs::symlink_status(game.folder, error)) ||
        error || game.launcher.has_parent_path() || game.launcher.empty() || game.session.empty() ||
        game.session.find_first_of("/\\:") != std::string::npos ||
        !game.hashes.contains("launchManifest") || game.hashes.at("launchManifest").empty()) return false;
    const auto data = StandaloneDataDirectory({});
    const bool server = extraServer || game.distribution == GameDistribution::DedicatedServer;
    const auto transport = data / "Project/Build/Editor/Play" / game.session / "Transport";
    if (!MatchesFile(game, game.launcher, "launcher") ||
        !MatchesFile(game, data / "StandaloneRun.saga.json", "run") ||
        !MatchesFile(game, transport / "local-launch-envelope-v1.json", "localEnvelope") ||
        (server && !MatchesFile(game, transport / "server-launch-v1.json", "serverEnvelope")))
        return false;
#ifdef _WIN32
    if (extraServer && !MatchesFile(game, StandaloneServerLauncherPath(), "launcher")) return false;
#else
    if (server && !MatchesFile(game, StandaloneServerLauncherPath(), "serverScript")) return false;
#endif
    return MatchesFile(game, data / "bin" / StandaloneRuntimeFileName(), "executable");
}

bool ValidArgument(const std::string& value, std::size_t limit)
{
    return !value.empty() && value.size() <= limit && value.front() != '-' &&
        std::none_of(value.begin(), value.end(), [](unsigned char c) { return c < 32 || c == 127; });
}

Json ReadReport(const fs::path& file, const ExportedGame& game, std::uintmax_t limit)
{
    try
    {
        std::error_code error;
        if (!fs::is_regular_file(fs::symlink_status(file, error)) || error ||
            fs::file_size(file, error) > limit || error) return {};
        const auto record = Json::parse(std::ifstream(file, std::ios::binary));
        if (record.at("schemaVersion") == 1 &&
            record.at("playSessionId").get<std::string>() == game.session &&
            record.at("canonicalLaunchManifestHash").get<std::string>() == game.hashes.at("launchManifest"))
            return record;
    }
    catch (const std::exception&) {} // The writer may still be finishing a record.
    return {};
}
} // namespace

ExportedGame ExportedGame::From(const StandaloneBuildResult& build, const GameZipResult& archive)
{
    ExportedGame game;
    if (!build.Succeeded()) return game;
    game.folder = build.outputDirectory;
    game.launcher = build.launcherFile;
    game.session = build.playSessionId;
    game.title = build.title;
    game.consoleMode = build.consoleMode;
    game.distribution = build.snapshot.distribution;
    game.mode = build.snapshot.exportMode;
    game.packed = build.snapshot.packContent;
    game.native = build.nativeGameCode;
    game.needsCppTools = build.nativeGameCodeNeedsCppTools;
    game.nativeNotice = build.nativeGameCodeNotice;
    game.hashes = build.artifactHashes;
    game.files = build.totalFiles;
    game.bytes = build.totalBytes;
    game.objects = build.contentObjects;
    game.contentBytes = build.contentBytes;
    game.packBytes = build.packBytes;
    if (archive.Succeeded()) game.zip = archive.zip;
    game.zipProblem = archive.problem;
    return game;
}

ExportRunResult RunExportedGame(const ExportedGame& game, const ExportRunOptions& options,
    ExportRunControl& control, LaunchExport launch)
{
    using namespace std::chrono_literals;
    ExportRunResult run;
    try
    {
        const bool client = game.distribution == GameDistribution::Client;
        if (client && (!ValidArgument(options.address, 255) || !ValidArgument(options.playerName, 32)))
        {
            run.issue = "Enter a join code or server address and a player name (up to 32 bytes).";
            return run;
        }
        if ((options.server && game.distribution != GameDistribution::GameAndServer) ||
            !Unchanged(game, options.server))
        {
            run.issue = "The exported launcher, runtime or launch files are missing or changed. Export again.";
            return run;
        }
        if (control.stop.load()) { run.stopped = true; return run; }

        ToolProcessRequest request;
        request.executable = game.folder / (options.server ? StandaloneServerLauncherPath() : game.launcher);
        request.workingDirectory = game.folder;
        request.superviseLauncher = true;
        if (client)
        {
#ifdef _WIN32
            request.arguments = {"--net-join", options.address, "--player-name", options.playerName};
#else
            request.arguments = {options.address, options.playerName};
#endif
        }
#ifdef _WIN32
        if (options.console && game.consoleMode == "OnDemand") request.arguments.push_back("--console");
#endif
        if (options.headless) request.arguments.push_back("--headless");
        std::string id;
        const auto paths = Reserve(id);
        if (!paths)
        {
            run.issue = "Could not reserve a temporary folder for the game reports.";
            return run;
        }
        run.reports = paths->directory;
        request.arguments.insert(request.arguments.end(), {"--export-run", id});
        request.timeout = 24h;
        request.cancellationGrace = 5s;
        const auto started = Clock::now();
        auto nextCheck = started;
        bool timedOut = false;
        auto checkReady = [&]
        {
            if (control.readyMs.load() >= 0) return;
            const auto ready = ReadReport(paths->ready, game, 16384);
            if (ready.is_object() && ready.contains("status") && ready.at("status") == "Ready")
                control.readyMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                    Clock::now() - started).count();
        };
        request.onPoll = [&]
        {
            const auto now = Clock::now();
            if (control.readyMs.load() >= 0 || now < nextCheck) return;
            nextCheck = now + 100ms;
            checkReady();
            if (control.readyMs.load() < 0 && now - started >= 90s) timedOut = true;
        };
        request.cancellationRequested = [&] { return control.stop.load() || timedOut; };
        request.requestCancellation = [&]
        {
            std::ofstream(paths->stop, std::ios::binary) << R"({"operation":"Stop","schemaVersion":1})";
        };
        const auto process = launch ? launch(request) : ToolProcessRunner{}.Run(request);
        run.duration = process.duration;
        run.exitCode = process.exitCode;
        checkReady();
        if (!process.standardError.empty() || !process.standardOutput.empty())
            std::ofstream(paths->directory / "launcher.log", std::ios::binary)
                << process.standardOutput << '\n' << process.standardError;
        const auto report = ReadReport(paths->result, game, 32 * 1024 * 1024);
        const bool forced = process.shutdownClassification == ToolProcessShutdownClassification::Terminated ||
            process.shutdownClassification == ToolProcessShutdownClassification::Forced;
        if (timedOut)
            run.issue = "The game did not report ready within 90 seconds.";
        else if (process.classification == ToolProcessExitClassification::TimedOut)
            run.issue = "The editor's 24-hour test run limit was reached.";
        else if (forced)
            run.issue = "The game did not respond to Stop and was terminated.";
        else if (process.classification == ToolProcessExitClassification::NotStarted)
            run.issue = "Could not start the launcher. " + process.diagnosticMessage;
        else if (!report.is_object())
        {
            run.issue = control.readyMs.load() < 0 ? "No matching startup report." : "No matching exit report.";
            if (!process.diagnosticMessage.empty()) run.issue += " " + process.diagnosticMessage;
            if (!process.standardError.empty()) run.issue += "\n" + process.standardError.substr(0, 1024);
        }
        else
        {
            run.frames = report.value("framesExecuted", std::uint64_t{});
            const auto shutdown = report.at("shutdownClassification").get<std::string>();
            run.stopped = shutdown == "GracefulStop" && control.stop.load();
            const bool exited = process.Succeeded() || (run.stopped &&
                process.classification == ToolProcessExitClassification::Cancelled);
            if (report.at("status") != "Succeeded" || report.at("exitCode") != 0 ||
                (shutdown != "Clean" && shutdown != "GracefulStop") || !exited || process.exitCode != 0)
            {
                run.issue = "The game reported a failure or exited unexpectedly.";
                if (report.contains("runtimeDiagnostics") && report.at("runtimeDiagnostics").is_array() &&
                    !report.at("runtimeDiagnostics").empty())
                {
                    const auto& first = report.at("runtimeDiagnostics").front();
                    run.issue = (first.value("code", "Runtime") + ": " + first.value("message", "")).substr(0, 1024);
                }
            }
            else if (control.readyMs.load() < 0) run.issue = "No matching startup report.";
            else run.succeeded = true;
        }
    }
    catch (const std::exception& error)
    {
        run.issue = std::string("Cannot verify the game or its reports. ") + error.what();
    }
    return run;
}
} // namespace SagaEditor
