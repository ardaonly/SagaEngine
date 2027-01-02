// SPDX-License-Identifier: MPL-2.0

#include "SagaEditor/Play/RuntimeProcessController.h"

#include "SagaEditor/Documents/Document.h"
#include "SagaEditor/Processes/ToolProcessRunner.h"
#include "SagaEditor/Workspace/EditorDocumentWorkspace.h"
#include "SagaRuntime/Play/RuntimePlayContracts.hpp"

#include "SagaEngine/Core/Platform/ErrorText.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <sstream>

namespace SagaEditor
{
namespace
{
using Json = nlohmann::json;

std::map<std::string, std::string> ReadEnvelopeEnvironment(
    const std::filesystem::path& envelopePath)
{
    std::ifstream input(envelopePath, std::ios::binary);
    Json root;
    try { if (input) input >> root; }
    catch (const Json::exception&) { return {}; }
    std::map<std::string, std::string> result;
    if (root.contains("environment") && root["environment"].is_object())
        for (const auto& [name, value] : root["environment"].items())
            if (value.is_string()) result.emplace(name, value.get<std::string>());
    for (const char* name : {"DISPLAY", "WAYLAND_DISPLAY", "XAUTHORITY", "XDG_RUNTIME_DIR",
                             "DOTNET_ROOT", "DOTNET_ROOT_X64",
                             "DOTNET_SYSTEM_GLOBALIZATION_INVARIANT", "LD_LIBRARY_PATH",
                             // How a sanitizer build of the game reports.
                             "ASAN_OPTIONS", "TSAN_OPTIONS", "UBSAN_OPTIONS"})
        if (const char* value = std::getenv(name); value && *value) result[name] = value;
    return result;
}

std::string ReadBytes(const std::filesystem::path& path)
{
    std::ifstream input(path, std::ios::binary);
    std::ostringstream bytes;
    if (input) bytes << input.rdbuf();
    return bytes.str();
}

/// Says in one line why SagaRuntime stopped before it was ready: what it wrote
/// in its own result file, else the last error line it printed, else what the
/// exit code means. Empty when nothing says more than "it exited".
std::string StartupFailureReason(const ToolProcessResult& result,
                                 const std::filesystem::path& resultPath,
                                 const std::string& playSessionId,
                                 const std::string& manifestHash)
{
    std::error_code error;
    if (std::filesystem::is_regular_file(resultPath, error) && !error)
    {
        const auto parsed = SagaRuntime::Play::ParseRuntimeResultV1(
            ReadBytes(resultPath), playSessionId, manifestHash);
        if (parsed.Valid())
        {
            for (const auto* list : {&parsed.result->startupDiagnostics,
                                     &parsed.result->runtimeDiagnostics})
                if (!list->empty() && !list->front().message.empty())
                    return list->front().message;
        }
    }
    const auto lastErrorLine = [](const std::string& text) -> std::string
    {
        std::string found;
        std::istringstream lines(text);
        for (std::string line; std::getline(lines, line);)
        {
            while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
            std::string lower(line.size(), ' ');
            std::transform(line.begin(), line.end(), lower.begin(),
                [](const unsigned char value) { return static_cast<char>(std::tolower(value)); });
            if (lower.find("error") != std::string::npos ||
                lower.find("failed") != std::string::npos ||
                lower.find("exception") != std::string::npos)
                found = line;
        }
        if (found.size() > 300) found = found.substr(0, 297) + "...";
        return found;
    };
    if (auto line = lastErrorLine(result.standardError); !line.empty()) return line;
    if (auto line = lastErrorLine(result.standardOutput); !line.empty()) return line;
    switch (static_cast<std::uint32_t>(result.exitCode))
    {
    case 0xC0000135U: return "Windows could not find a DLL that SagaRuntime needs";
    case 0xC000007BU: return "a DLL next to SagaRuntime is for the wrong platform";
    case 0xC0000005U: return "SagaRuntime crashed (access violation) while starting";
    case 0xC0000409U: return "SagaRuntime stopped itself after a fatal error while starting";
    default: break;
    }
    if (result.classification == ToolProcessExitClassification::NotStarted)
        return result.diagnosticMessage.empty() ? "SagaRuntime could not be launched"
                                                : result.diagnosticMessage;
    if (result.exitCode != 0 && result.exitCode != -1)
        return "SagaRuntime exited with code " + std::to_string(result.exitCode);
    return {};
}


/// Each player window writes its own runtime files next to the server's:
/// result-v1.json becomes result-v1.player-2.json for player 2.
std::filesystem::path TaggedPath(const std::filesystem::path& path, const std::string& tag)
{
    return path.parent_path() /
        (path.stem().string() + "." + tag + path.extension().string());
}

std::uint16_t ChooseNetworkPort(const RuntimeProcessLaunchRequest& request)
{
    if (request.networkPort != 0) return request.networkPort;
    // The same session always gets the same port, and two editors playing at
    // once rarely collide.
    std::uint32_t hash = 2166136261U;
    for (const char character : request.playSessionId)
    {
        hash ^= static_cast<std::uint8_t>(character);
        hash *= 16777619U;
    }
    return static_cast<std::uint16_t>(27100U + hash % 900U);
}

/// One player window of a server Play. Its thread owns the process; the Play
/// worker reads the result only after joining it.
struct PlayerWindow
{
    std::string tag;
    std::thread thread;
    std::atomic_bool started{false};
    std::atomic_bool finished{false};
    bool readyChecked = false; // Only the Play worker reads startup records.
    ToolProcessResult result;
};

/// Ends every player window before Run leaves, even when it throws, because
/// a std::thread still running at destruction closes the editor.
struct PlayerWindowsGuard
{
    std::vector<std::unique_ptr<PlayerWindow>>& windows;
    std::atomic_bool& serverDone;
    void JoinAll()
    {
        serverDone = true;
        for (auto& window : windows)
            if (window->thread.joinable()) window->thread.join();
    }
    ~PlayerWindowsGuard() { JoinAll(); }
};
}

RuntimeProcessController::~RuntimeProcessController() { Shutdown(); }

bool RuntimeProcessController::Start(EditorDocumentWorkspace& workspace,
                                     RuntimeProcessLaunchRequest request)
{
    {
        std::scoped_lock lock(mutex_);
        if (snapshot_.state == RuntimePlayState::Preparing ||
            snapshot_.state == RuntimePlayState::Starting ||
            snapshot_.state == RuntimePlayState::Running ||
            snapshot_.state == RuntimePlayState::Stopping || request.playSessionId.empty() ||
            request.runtimeExecutable.empty()) return false;
    }
    const auto captured = CapturePlaySourceSnapshot(workspace, request.playSessionId);
    if (!captured.Succeeded())
    {
        std::scoped_lock lock(mutex_);
        snapshot_ = {};
        snapshot_.state = RuntimePlayState::Failed;
        snapshot_.playSessionId = request.playSessionId;
        snapshot_.diagnosticCode = captured.diagnostics.empty() ?
            "Play.Snapshot.Failed" : captured.diagnostics.front().code;
        snapshot_.message = captured.diagnostics.empty() ?
            "Saved-source snapshot failed." : captured.diagnostics.front().message;
        snapshot_.diagnostics = captured.diagnostics;
        return false;
    }
    if (worker_.joinable()) worker_.join();
    std::scoped_lock lock(mutex_);
    stopRequested_ = false;
    stopPath_.clear();
    snapshot_ = {};
    snapshot_.state = RuntimePlayState::Preparing;
    snapshot_.playSessionId = request.playSessionId;
    worker_ = std::thread([this, source = *captured.snapshot,
                           request = std::move(request)]() mutable
    { RunGuarded(std::move(source), std::move(request)); });
    return true;
}

void RuntimeProcessController::Stop()
{
    stopRequested_ = true;
    std::filesystem::path stopPath;
    std::string session;
    {
        std::scoped_lock lock(mutex_);
        if (snapshot_.state != RuntimePlayState::Preparing &&
            snapshot_.state != RuntimePlayState::Starting &&
            snapshot_.state != RuntimePlayState::Running) return;
        snapshot_.state = RuntimePlayState::Stopping;
        stopPath = stopPath_;
        session = snapshot_.playSessionId;
    }
    if (!stopPath.empty())
    {
        std::error_code error;
        (void)AtomicWriteDocument(stopPath,
            Json({{"operation", "Stop"}, {"playSessionId", session},
                  {"schemaVersion", 1}}).dump(2) + "\n", session, error);
    }
}

void RuntimeProcessController::Shutdown()
{
    Stop();
    if (worker_.joinable()) worker_.join();
}

RuntimeProcessSnapshot RuntimeProcessController::Snapshot() const
{
    std::scoped_lock lock(mutex_);
    return snapshot_;
}

RuntimePlayState RuntimeProcessController::CurrentPlayState() const
{
    std::scoped_lock lock(mutex_);
    return snapshot_.state;
}

void RuntimeProcessController::SetState(RuntimePlayState state, std::string code,
                                        std::string message)
{
    std::scoped_lock lock(mutex_);
    snapshot_.state = state;
    snapshot_.diagnosticCode = std::move(code);
    snapshot_.message = std::move(message);
}

void RuntimeProcessController::RunGuarded(PlaySourceSnapshot sourceSnapshot,
                                          RuntimeProcessLaunchRequest request)
{
    // An exception leaving a std::thread calls std::terminate, which closes
    // the whole editor. Play owns this thread, so a failure ends only Play.
    std::string reason;
    try
    {
        Run(std::move(sourceSnapshot), std::move(request));
        return;
    }
    catch (const std::exception& error) { reason = error.what(); }
    catch (...) { reason = "unknown error"; }
    SetState(RuntimePlayState::Failed, "Play.Internal.Error",
             "Play stopped because Saga hit an internal error: " + reason);
}

void RuntimeProcessController::Run(PlaySourceSnapshot sourceSnapshot,
                                   RuntimeProcessLaunchRequest request)
{
    auto prepared = PlayPreparationPipeline{}.Prepare(sourceSnapshot,
        {request.playSessionId, request.runtimeExecutable,
         [this] { return stopRequested_.load(); }, request.progress, {}});
    if (!prepared.passed)
    {
        const auto code = prepared.diagnostics.empty() ? "Play.Prepare.Failed" :
            prepared.diagnostics.front().code;
        const auto message = prepared.diagnostics.empty() ? "Play preparation failed." :
            prepared.diagnostics.front().message;
        SetState(stopRequested_ ? RuntimePlayState::Completed : RuntimePlayState::Failed,
                 code, message);
        std::scoped_lock lock(mutex_);
        snapshot_.diagnostics = std::move(prepared.diagnostics);
        return;
    }
    const auto freshness = VerifyPlaySourceSnapshot(sourceSnapshot);
    if (!freshness.empty())
    {
        SetState(RuntimePlayState::Failed, "Play.Prepare.StaleSource",
                 freshness.front().message);
        return;
    }
    std::error_code fileError;
    auto removeStale = [&](const std::filesystem::path& path)
    {
        if (!std::filesystem::exists(path, fileError)) return !fileError;
        return std::filesystem::remove(path, fileError) && !fileError;
    };
    const auto startupReadyPath = prepared.buildRoot / "startup-ready-v1.json";
    const std::uint32_t playerCount = std::min<std::uint32_t>(request.networkPlayers, 8U);
    const bool networked = playerCount > 0;
    bool stalePlayerFiles = false;
    for (std::uint32_t index = 1; index <= playerCount; ++index)
    {
        const auto tag = "player-" + std::to_string(index);
        stalePlayerFiles = stalePlayerFiles ||
            !removeStale(TaggedPath(prepared.resultPath, tag)) ||
            !removeStale(TaggedPath(startupReadyPath, tag));
    }
    // What each object sends is measured by the game itself, one report per
    // process, next to its result.
    std::vector<std::filesystem::path> networkCostPaths;
    if (networked)
    {
        networkCostPaths.push_back(prepared.resultPath.parent_path() / "net-cost.json");
        for (std::uint32_t index = 1; index <= playerCount; ++index)
            networkCostPaths.push_back(prepared.resultPath.parent_path() /
                ("net-cost.player-" + std::to_string(index) + ".json"));
    }
    for (const auto& path : networkCostPaths)
        stalePlayerFiles = stalePlayerFiles || !removeStale(path);
    // A recording is only ever saved to a new file, so the last Play's go first.
    const auto recordingPath = prepared.resultPath.parent_path() / "net-record.saganet";
    std::vector<std::filesystem::path> networkRecordingPaths;
    if (networked && request.recordNetwork)
    {
        networkRecordingPaths.push_back(recordingPath);
        for (std::uint32_t index = 1; index <= playerCount; ++index)
            networkRecordingPaths.push_back(TaggedPath(recordingPath, "player-" + std::to_string(index)));
    }
    for (const auto& path : networkRecordingPaths)
        stalePlayerFiles = stalePlayerFiles || !removeStale(path);
    // What the game and each player window say went wrong while they keep
    // playing, one line at a time, read as it is written.
    struct WarningFile
    {
        std::filesystem::path path;
        std::string who; ///< "" for the game itself, else "Player window 2: ".
        std::uintmax_t read = 0;
    };
    std::vector<WarningFile> warningFiles{
        {SagaRuntime::Play::PlayWarningsPathFor(prepared.resultPath), {}, 0}};
    for (std::uint32_t index = 1; index <= playerCount; ++index)
        warningFiles.push_back({SagaRuntime::Play::PlayWarningsPathFor(
            TaggedPath(prepared.resultPath, "player-" + std::to_string(index))),
            "Player window " + std::to_string(index) + ": ", 0});
    for (const auto& file : warningFiles)
        stalePlayerFiles = stalePlayerFiles || !removeStale(file.path);
    auto lastWarningRead = std::chrono::steady_clock::time_point{};
    const auto readWarnings = [&, this](bool now)
    {
        const auto at = std::chrono::steady_clock::now();
        if (!now && at - lastWarningRead < std::chrono::milliseconds(250)) return;
        lastWarningRead = at;
        std::vector<DocumentDiagnostic> found;
        for (auto& file : warningFiles)
        {
            std::error_code sizeError;
            const auto size = std::filesystem::file_size(file.path, sizeError);
            if (sizeError || size <= file.read) continue;
            std::ifstream in(file.path, std::ios::binary);
            in.seekg(static_cast<std::streamoff>(file.read));
            std::string text(static_cast<std::size_t>(size - file.read), '\0');
            in.read(text.data(), static_cast<std::streamsize>(text.size()));
            text.resize(static_cast<std::size_t>(in.gcount()));
            std::size_t consumed = 0;
            for (auto& warning : SagaRuntime::Play::ParsePlayWarningLines(text, &consumed))
                found.push_back({std::move(warning.code), file.who + warning.message, {}, 0, 0});
            file.read += consumed;
        }
        if (found.empty()) return;
        std::scoped_lock lock(mutex_);
        snapshot_.warnings.insert(snapshot_.warnings.end(),
            std::make_move_iterator(found.begin()), std::make_move_iterator(found.end()));
    };
    if (stalePlayerFiles || !removeStale(prepared.resultPath) || !removeStale(prepared.stopPath) ||
        !removeStale(startupReadyPath) || !removeStale(startupReadyPath.string() + ".tmp"))
    {
        SetState(RuntimePlayState::Failed, "Play.Runtime.StaleTransportRemoveFailed",
                 "A stale runtime result, startup-ready record, or Stop marker could not be removed before launch.");
        return;
    }
    if (fileError)
    {
        SetState(RuntimePlayState::Failed, "Play.Runtime.ResultPathInvalid", SagaEngine::Core::ErrorText(fileError));
        return;
    }
    {
        std::scoped_lock lock(mutex_);
        stopPath_ = prepared.stopPath;
        snapshot_.resultPath = prepared.resultPath;
        snapshot_.startupReadyPath = startupReadyPath;
        snapshot_.networkCostPaths = networkCostPaths;
        snapshot_.networkRecordingPaths = networkRecordingPaths;
        snapshot_.state = RuntimePlayState::Starting;
    }
    const std::uint16_t port = networked ? ChooseNetworkPort(request) : 0;
    if (networked)
    {
        std::scoped_lock lock(mutex_);
        snapshot_.networkPort = port;
    }
    const auto launchedAt = std::chrono::steady_clock::now();
    auto readyAt = launchedAt;
    std::atomic_bool internalCancellation{false};
    bool startupReady = false;
    bool startupTimedOut = false;
    bool runtimeTimedOut = false;
    bool startupInvalid = false;
    std::string startupDiagnosticCode;
    std::string startupDiagnosticMessage;
    ToolProcessRequest process;
    process.executable = request.runtimeExecutable;
    process.arguments = {"--play-envelope", prepared.localEnvelopePath.string()};
    if (networked)
    {
        // The server runs the rules and keeps the score. It needs no window;
        // the players open their own.
        process.arguments.insert(process.arguments.end(),
            {"--headless", "--net-server", std::to_string(port),
             "--net-max-players", std::to_string(playerCount), "--net-cost"});
        if (request.recordNetwork)
            process.arguments.insert(process.arguments.end(), {"--record-net", recordingPath.string()});
        if (request.playerRange > 0)
            process.arguments.insert(process.arguments.end(),
                                     {"--net-interest", std::to_string(request.playerRange)});
    }
    else
    {
        if (request.headless) process.arguments.emplace_back("--headless");
        if (request.smokeInteractions) process.arguments.emplace_back("--smoke-interactions");
    }
    process.workingDirectory = prepared.buildRoot;
    process.inheritEnvironment = false;
    process.environment = ReadEnvelopeEnvironment(prepared.localEnvelopePath);
    process.timeout = request.startupTimeout + request.runtimeTimeout +
        request.gracefulStopTimeout + request.sigtermGrace + request.sigkillGrace +
        std::chrono::seconds(1);
    process.cancellationRequested = [this, &internalCancellation]
    { return stopRequested_.load() || internalCancellation.load(); };
    process.requestCancellation = [this]
    { if (stopRequested_.load()) Stop(); };
    process.cancellationGraceOverride = [this, &request]
    { return stopRequested_.load() ? request.gracefulStopTimeout :
                                     std::chrono::milliseconds::zero(); };
    process.cancellationGrace = request.gracefulStopTimeout;
    process.terminationGrace = request.sigtermGrace;
    process.forceKillGrace = request.sigkillGrace;

    std::atomic_bool serverDone{false};
    bool playersLeft = false;
    std::vector<std::unique_ptr<PlayerWindow>> players;
    PlayerWindowsGuard playersGuard{players, serverDone};
    const auto openPlayerWindow = [&, this](std::uint32_t index)
    {
        auto window = std::make_unique<PlayerWindow>();
        window->tag = "player-" + std::to_string(index);
        ToolProcessRequest client;
        client.executable = request.runtimeExecutable;
        client.arguments = {"--play-envelope", prepared.localEnvelopePath.string(),
            "--net-join", "127.0.0.1:" + std::to_string(port),
            "--player-name", "Player " + std::to_string(index),
            "--net-output-tag", window->tag, "--net-cost"};
        if (request.headless) client.arguments.emplace_back("--headless");
        if (request.recordNetwork)
            client.arguments.insert(client.arguments.end(),
                {"--record-net", TaggedPath(recordingPath, window->tag).string()});
        client.workingDirectory = prepared.buildRoot;
        client.inheritEnvironment = false;
        client.environment = process.environment;
        client.timeout = request.runtimeTimeout + request.gracefulStopTimeout +
            request.sigtermGrace + request.sigkillGrace + std::chrono::seconds(1);
        client.cancellationRequested = [this, &serverDone]
        { return stopRequested_.load() || serverDone.load(); };
        // The Stop marker, or the server saying goodbye, closes the window by
        // itself; give it the graceful time before forcing it.
        client.requestCancellation = [] {};
        client.cancellationGrace = request.gracefulStopTimeout;
        client.terminationGrace = request.sigtermGrace;
        client.forceKillGrace = request.sigkillGrace;
        PlayerWindow& slot = *window;
        client.onPoll = [&slot] { slot.started = true; };
        const auto logPath = prepared.buildRoot / ("SagaRuntime." + window->tag + ".log");
        slot.thread = std::thread([&slot, client = std::move(client), logPath]
        {
            try { slot.result = ToolProcessRunner{}.Run(client); }
            catch (const std::exception& error)
            {
                slot.result.classification = ToolProcessExitClassification::NotStarted;
                slot.result.diagnosticMessage = error.what();
            }
            catch (...) { slot.result.classification = ToolProcessExitClassification::NotStarted; }
            std::ofstream log(logPath, std::ios::binary | std::ios::trunc);
            log << slot.result.standardOutput;
            if (!slot.result.standardError.empty())
                log << "\n[stderr]\n" << slot.result.standardError;
            slot.finished = true;
        });
        players.push_back(std::move(window));
    };

    // Starting a process does not mean it joined. The runtime publishes its
    // own ready record atomically after joining and loading the first world.
    const auto collectPlayerReadiness = [&]
    {
        for (const auto& window : players)
        {
            if (window->readyChecked) continue;
            const auto path = TaggedPath(startupReadyPath, window->tag);
            std::error_code error;
            if (!std::filesystem::is_regular_file(path, error)) continue;
            const auto bytes = ReadBytes(path);
            if (bytes.empty()) continue;
            window->readyChecked = true;
            if (!SagaRuntime::Play::ParseRuntimeStartupReadyV1(
                    bytes, request.playSessionId, prepared.canonicalManifestHash).Valid())
                continue;
            std::scoped_lock lock(mutex_);
            ++snapshot_.playersJoined;
        }
    };

    process.onPoll = [&, this]
    {
        readWarnings(false);
        const auto now = std::chrono::steady_clock::now();
        if (!startupReady)
        {
            std::error_code existsError;
            if (std::filesystem::exists(startupReadyPath, existsError) && !existsError)
            {
                const auto parsed = SagaRuntime::Play::ParseRuntimeStartupReadyV1(
                    ReadBytes(startupReadyPath), request.playSessionId,
                    prepared.canonicalManifestHash);
                if (!parsed.Valid())
                {
                    startupInvalid = true;
                    startupDiagnosticCode = parsed.diagnostics.empty() ?
                        "Play.Runtime.StartupFailure" : parsed.diagnostics.front().code;
                    startupDiagnosticMessage = parsed.diagnostics.empty() ?
                        "Runtime startup-ready validation failed." :
                        parsed.diagnostics.front().message;
                    internalCancellation = true;
                    return;
                }
                startupReady = true;
                readyAt = now;
                std::scoped_lock lock(mutex_);
                if (snapshot_.state == RuntimePlayState::Starting)
                    snapshot_.state = RuntimePlayState::Running;
            }
            else if (now - launchedAt >= request.startupTimeout)
            {
                startupTimedOut = true;
                internalCancellation = true;
            }
        }
        else if (now - readyAt >= request.runtimeTimeout)
        {
            runtimeTimedOut = true;
            internalCancellation = true;
        }
        if (!networked || !startupReady || stopRequested_.load() || playersLeft) return;
        collectPlayerReadiness();
        // Start windows one at a time to avoid sharing output pipes. If a
        // process failed before its first poll, still launch the next one.
        if (players.size() < playerCount)
        {
            if (players.empty() || players.back()->started.load() || players.back()->finished.load())
                openPlayerWindow(static_cast<std::uint32_t>(players.size()) + 1);
            return;
        }
        // Every player closed their window: the game is over, so stop the
        // server the normal way and keep its result.
        if (std::all_of(players.begin(), players.end(),
                [](const auto& window) { return window->finished.load(); }))
        {
            playersLeft = true;
            Stop();
        }
    };
    const auto result = ToolProcessRunner{}.Run(process);
    playersGuard.JoinAll();
    collectPlayerReadiness();
    readWarnings(true);
    std::string playerProblem;
    for (const auto& window : players)
    {
        const auto& ended = window->result;
        if (ended.classification == ToolProcessExitClassification::Cancelled ||
            ended.Succeeded() ||
            ended.shutdownClassification == ToolProcessShutdownClassification::Graceful)
            continue;
        std::string reason = ended.diagnosticMessage;
        const auto playerResult = TaggedPath(prepared.resultPath, window->tag);
        if (std::filesystem::is_regular_file(playerResult))
        {
            const auto parsed = SagaRuntime::Play::ParseRuntimeResultV1(
                ReadBytes(playerResult), request.playSessionId,
                prepared.canonicalManifestHash);
            if (parsed.Valid())
            {
                const auto& reported = !parsed.result->runtimeDiagnostics.empty()
                    ? parsed.result->runtimeDiagnostics : parsed.result->startupDiagnostics;
                if (!reported.empty()) reason = reported.front().message;
            }
        }
        while (!reason.empty() && (reason.back() == '.' || reason.back() == '\n')) reason.pop_back();
        playerProblem = "Player window " + window->tag.substr(7) +
            " stopped with an error" + (reason.empty() ? std::string{} : ": " + reason) +
            ". Its log is SagaRuntime." + window->tag + ".log.";
        break;
    }
    {
        std::ofstream log(prepared.buildRoot / "SagaRuntime.log",
                          std::ios::binary | std::ios::trunc);
        log << result.standardOutput;
        if (!result.standardError.empty())
            log << "\n[stderr]\n" << result.standardError;
    }
    {
        std::scoped_lock lock(mutex_);
        snapshot_.exitCode = result.exitCode;
        snapshot_.shutdownClassification = result.shutdownClassification;
    }
    const bool userStopRequested = stopRequested_.load();
    if (userStopRequested &&
        (result.shutdownClassification == ToolProcessShutdownClassification::Terminated ||
         result.shutdownClassification == ToolProcessShutdownClassification::Forced))
    {
        SetState(RuntimePlayState::Completed, "Play.Runtime.ForcedStop",
                 "SagaRuntime exceeded graceful Stop and was force-terminated.");
        return;
    }
    if (!userStopRequested && (runtimeTimedOut ||
        (startupReady && result.classification == ToolProcessExitClassification::TimedOut)))
    {
        SetState(RuntimePlayState::Failed, "Play.Runtime.RuntimeTimeout",
                 "SagaRuntime exceeded the normal runtime deadline.");
        return;
    }
    if (!startupReady)
    {
        if (startupInvalid)
            SetState(RuntimePlayState::Failed, std::move(startupDiagnosticCode),
                     std::move(startupDiagnosticMessage));
        else if (startupTimedOut || result.classification == ToolProcessExitClassification::TimedOut)
            SetState(RuntimePlayState::Failed, "Play.Runtime.StartupTimeout",
                     "SagaRuntime did not publish a valid startup-ready record before the deadline.");
        else
        {
            auto reason = StartupFailureReason(result, prepared.resultPath,
                request.playSessionId, prepared.canonicalManifestHash);
            while (!reason.empty() && (reason.back() == '.' || reason.back() == '\n'))
                reason.pop_back();
            SetState(RuntimePlayState::Failed, "Play.Runtime.StartupFailure",
                (reason.empty() ? std::string("SagaRuntime exited before it was ready") : reason) +
                    ". Its log is SagaRuntime.log in " + prepared.buildRoot.string() + ".");
        }
        return;
    }
    if (!std::filesystem::is_regular_file(prepared.resultPath))
    {
        if (result.classification == ToolProcessExitClassification::Crashed ||
            (result.classification == ToolProcessExitClassification::Failed && result.exitCode != 0))
            SetState(RuntimePlayState::Failed, "Play.Runtime.Crash",
                     "SagaRuntime crashed after startup readiness without a structured result.");
        else
            SetState(RuntimePlayState::Failed, "Play.Runtime.ResultMissing",
                     "SagaRuntime exited without a structured runtime result.");
        return;
    }
    const auto parsed = SagaRuntime::Play::ParseRuntimeResultV1(
        ReadBytes(prepared.resultPath), request.playSessionId,
        prepared.canonicalManifestHash);
    if (!parsed.Valid())
    {
        SetState(RuntimePlayState::Failed,
            parsed.diagnostics.empty() ? "Play.Runtime.ResultInvalid" : parsed.diagnostics.front().code,
            parsed.diagnostics.empty() ? "Runtime result validation failed." :
                parsed.diagnostics.front().message);
        return;
    }
    {
        std::scoped_lock lock(mutex_);
        snapshot_.runtimeResult = parsed.result;
    }
    if (!parsed.result->Successful())
    {
        // Say what the game itself reported, not only that it failed.
        const auto& reported = !parsed.result->runtimeDiagnostics.empty()
            ? parsed.result->runtimeDiagnostics : parsed.result->startupDiagnostics;
        std::string message = "The game stopped with an error.";
        if (!reported.empty())
            message = "The game stopped: " + reported.front().message +
                (reported.front().subject.empty() ? std::string{}
                                                  : " (" + reported.front().subject + ")");
        SetState(RuntimePlayState::Failed, reported.empty()
                     ? std::string("Play.Runtime.ReportedFailure") : reported.front().code,
                 message);
        return;
    }
    if (!playerProblem.empty())
    {
        SetState(RuntimePlayState::Failed, "Play.Network.PlayerFailed", playerProblem);
        return;
    }
    if (playersLeft && parsed.result->shutdownClassification == "GracefulStop")
    {
        SetState(RuntimePlayState::Completed, "Play.Network.PlayersLeft",
                 "Every player closed their window, so the server stopped.");
        return;
    }
    if (userStopRequested && parsed.result->shutdownClassification == "GracefulStop")
    {
        SetState(RuntimePlayState::Completed, "Play.Runtime.GracefulStop",
                 "SagaRuntime acknowledged Stop and returned a validated graceful result.");
        return;
    }
    if (!result.Succeeded() && result.shutdownClassification !=
        ToolProcessShutdownClassification::Graceful)
    {
        SetState(RuntimePlayState::Failed,
            result.diagnosticCode.empty() ? "Play.Runtime.ProcessFailed" : result.diagnosticCode,
            result.standardError.empty() ? result.diagnosticMessage : result.standardError);
        return;
    }
    SetState(RuntimePlayState::Completed, {}, "SagaRuntime returned a validated structured result.");
}
} // namespace SagaEditor
