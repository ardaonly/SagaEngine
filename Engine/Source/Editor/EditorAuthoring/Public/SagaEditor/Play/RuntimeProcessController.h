// SPDX-License-Identifier: MPL-2.0

#pragma once

#include "SagaEditor/Play/PlayPreparationPipeline.h"
#include "SagaRuntime/Play/RuntimePlayContracts.hpp"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace SagaEditor
{
class EditorDocumentWorkspace;

enum class RuntimePlayState { Idle, Preparing, Starting, Running, Stopping, Completed, Failed };

struct RuntimeProcessLaunchRequest
{
    std::string playSessionId;
    std::filesystem::path runtimeExecutable;
    /// Run without a window, including each client of a local multiplayer session.
    bool headless = false;
    bool smokeInteractions = false;
    /// 0 plays alone. Above 0, Play starts a headless server on this
    /// computer and launches this many clients to join it.
    /// At most 8; smoke runs stay single player.
    std::uint32_t networkPlayers = 0;
    /// With networkPlayers: the server sends each player only the objects
    /// within this many metres of their character. 0 sends everything.
    std::uint32_t playerRange = 0;
    /// For a server Play: the server and each player window record what they
    /// keep in step (SagaRuntime --record-net), saved when the game stops.
    /// The editor reads them as the session's events (LocalSession.h).
    bool recordNetwork = false;
    /// The server's UDP port. 0 picks one from 27100 to 27999 by session.
    std::uint16_t networkPort = 0;
    std::chrono::milliseconds startupTimeout{30000};
    std::chrono::milliseconds runtimeTimeout{300000};
    std::chrono::milliseconds gracefulStopTimeout{5000};
    std::chrono::milliseconds sigtermGrace{1000};
    std::chrono::milliseconds sigkillGrace{1000};
    std::function<void(std::string_view)> progress;
};

struct RuntimeProcessSnapshot
{
    RuntimePlayState state = RuntimePlayState::Idle;
    std::string playSessionId;
    std::string diagnosticCode;
    std::string message;
    /// Every problem behind a failed preparation, such as each compile error.
    std::vector<DocumentDiagnostic> diagnostics;
    std::filesystem::path resultPath;
    std::filesystem::path startupReadyPath;
    int exitCode = -1;
    /// The port the local server listens on, or 0 when playing alone.
    std::uint16_t networkPort = 0;
    /// Player windows that reported ready for this session and manifest, including those since closed.
    std::uint32_t playersJoined = 0;
    /// For a server Play: where the server and each player window write,
    /// once a second, what each object and behavior sends (net-cost*.json).
    /// A file appears after the first second of play.
    std::vector<std::filesystem::path> networkCostPaths;
    /// For a recorded server Play: where the server and each player window
    /// save their recording (net-record*.saganet) once the game stops.
    std::vector<std::filesystem::path> networkRecordingPaths;
    ToolProcessShutdownClassification shutdownClassification =
        ToolProcessShutdownClassification::None;
    std::optional<SagaRuntime::Play::RuntimeResultV1> runtimeResult;
    /// What the game said went wrong while it kept playing (a control it
    /// could not read, a behavior that threw), in the order it said it.
    /// Read from the warnings file while the game runs; grows during Play.
    std::vector<DocumentDiagnostic> warnings;
};

/// Owns one separate SagaRuntime child process. Preparation and process I/O run
/// off the UI thread; Stop first publishes the session stop marker and only
/// then falls back to bounded process-tree termination.
class RuntimeProcessController
{
public:
    RuntimeProcessController() = default;
    ~RuntimeProcessController();
    RuntimeProcessController(const RuntimeProcessController&) = delete;
    RuntimeProcessController& operator=(const RuntimeProcessController&) = delete;

    [[nodiscard]] bool Start(EditorDocumentWorkspace& workspace,
                             RuntimeProcessLaunchRequest request);
    void Stop();
    void Shutdown();
    [[nodiscard]] RuntimePlayState CurrentPlayState() const;
    [[nodiscard]] RuntimeProcessSnapshot Snapshot() const;

private:
    /// Runs one Play session on the worker thread. Any error it throws ends
    /// that session as Failed; it never reaches std::terminate.
    void RunGuarded(PlaySourceSnapshot sourceSnapshot, RuntimeProcessLaunchRequest request);
    void Run(PlaySourceSnapshot sourceSnapshot, RuntimeProcessLaunchRequest request);
    void SetState(RuntimePlayState state, std::string code = {}, std::string message = {});

    mutable std::mutex mutex_;
    RuntimeProcessSnapshot snapshot_;
    std::thread worker_;
    std::atomic_bool stopRequested_{false};
    std::filesystem::path stopPath_;
};
} // namespace SagaEditor
