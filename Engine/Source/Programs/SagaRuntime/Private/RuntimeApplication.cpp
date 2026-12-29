// SPDX-License-Identifier: MPL-2.0
/// @file RuntimeApplication.cpp
/// @brief Dispatches standalone runtime modes through Runtime-owned boundaries.

#include "RuntimeApplication.h"
#include "RuntimeAssetStartupBootstrap.hpp"
#include "RuntimeCommandLine.h"
#include "RuntimeHost.h"

#include <SagaEngine/Core/Log/Log.h>
#include <SagaEngine/ECS/StandardComponents.h>
#include <SagaEngine/Networking/JoinCode.h>
#include <SagaEngine/Replay/MultiplayerRecording.h>
#include <SagaEngine/Replay/WorldPlayback.h>
#include <SagaEngine/Replay/ReplayTest.h>
#include <nlohmann/json.hpp>
#include <SagaEngine/Resources/AssetRegistry.h>

#include <SagaRuntime/Play/ExportRunPaths.hpp>
#include <SagaRuntime/RuntimeStartupDiagnostics.hpp>
#include <SagaRuntime/RuntimeStartupSession.hpp>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <stdexcept>
#include <string>

namespace
{

constexpr const char* kLogTag = "Runtime";

void LogStartupDiagnostic(
    const SagaRuntime::RuntimeStartupDiagnosticView& diagnostic)
{
    const std::string manifestPath = diagnostic.manifestPath.string();
    const std::string resolvedPath =
        diagnostic.resolvedPath.has_value() ? diagnostic.resolvedPath->string() : "";

    LOG_ERROR(kLogTag,
              "Startup package validation failed: %s: %s (manifest='%s')",
              diagnostic.diagnosticId.c_str(),
              diagnostic.message.c_str(),
              manifestPath.c_str());
    if (!resolvedPath.empty())
    {
        LOG_ERROR(kLogTag, "Startup diagnostic resolved path: %s", resolvedPath.c_str());
    }
}

void LogAssetBootstrapDiagnostic(
    const SagaRuntime::RuntimeAssetBootstrapDiagnosticView& diagnostic)
{
    const std::string manifestPath = diagnostic.manifestPath.string();
    const std::string resolvedPath =
        diagnostic.resolvedPath.has_value() ? diagnostic.resolvedPath->string() : "";

    LOG_ERROR(kLogTag,
              "Startup asset bootstrap failed: %s: %s (manifest='%s')",
              diagnostic.diagnosticId.c_str(),
              diagnostic.message.c_str(),
              manifestPath.c_str());
    if (!resolvedPath.empty())
    {
        LOG_ERROR(kLogTag,
                  "Startup asset bootstrap resolved path: %s",
                  resolvedPath.c_str());
    }
}

SagaRuntime::RuntimeStartupReport PrepareRuntimeStartup(
    const SagaRuntime::RuntimeLaunchOptions& launchOptions)
{
    auto report = SagaRuntime::RuntimeStartupSession::Prepare(launchOptions);
    const auto summary = SagaRuntime::RuntimeStartupDiagnostics::Summarize(report);
    if (summary.state == SagaRuntime::RuntimeStartupReportState::PreflightSkipped)
    {
        LOG_INFO(kLogTag,
                 "No --package-manifest supplied; skipping startup package validation for dev compatibility.");
        return report;
    }

    if (summary.state == SagaRuntime::RuntimeStartupReportState::Ready)
    {
        if (report.sessionDescriptor.packageManifestPath.has_value())
        {
            LOG_INFO(kLogTag,
                     "Startup package validation accepted '%s'.",
                     report.sessionDescriptor.packageManifestPath->string().c_str());
        }
        else
        {
            LOG_INFO(kLogTag, "Startup package validation accepted.");
        }
        return report;
    }

    for (const auto& diagnostic :
         SagaRuntime::RuntimeStartupDiagnostics::BuildDiagnosticViews(report))
    {
        LogStartupDiagnostic(diagnostic);
    }

    return report;
}

bool BootstrapRuntimeAssets(
    const SagaRuntime::RuntimeSessionDescriptor& descriptor,
    SagaEngine::Resources::AssetRegistry& assetRegistry)
{
    const auto result =
        SagaRuntimeApp::RuntimeAssetStartupBootstrap::Bootstrap(
            descriptor,
            assetRegistry);

    if (result.bootstrapSkipped)
    {
        LOG_INFO(kLogTag,
                 "No --package-manifest supplied; skipping startup asset bootstrap for dev compatibility.");
        return true;
    }

    if (result.Succeeded())
    {
        LOG_INFO(kLogTag,
                 "Startup asset bootstrap accepted '%s': registeredAssets=%zu.",
                 result.summary.packageManifestPath.string().c_str(),
                 result.summary.registeredAssetCount);
        return true;
    }

    LOG_ERROR(kLogTag,
              "Startup asset bootstrap blocked: package='%s' diagnostics=%zu errors=%zu.",
              result.summary.packageManifestPath.string().c_str(),
              result.summary.diagnosticCount,
              result.summary.errorCount);
    for (const SagaRuntime::RuntimeAssetBootstrapDiagnosticView& diagnostic :
         result.diagnostics)
    {
        LogAssetBootstrapDiagnostic(diagnostic);
    }
    return false;
}

/// A whole number from `low` to `high`; anything else is a usage error.
unsigned long ParseWholeNumber(const std::string& text, const char* option,
                               unsigned long low, unsigned long high)
{
    std::size_t used = 0;
    unsigned long value = 0;
    try
    {
        value = std::stoul(text, &used);
    }
    catch (const std::exception&)
    {
        used = 0;
    }
    if (used == 0 || used != text.size() || value < low || value > high)
        throw std::invalid_argument(std::string(option) + " needs a number from " +
            std::to_string(low) + " to " + std::to_string(high) + ", not '" + text + "'.");
    return value;
}

std::uint16_t ParseNetPort(const std::string& text, const char* option)
{
    return static_cast<std::uint16_t>(ParseWholeNumber(text, option, 1, 65535));
}

/// `host`, `host:port` or a join code, as typed after --net-join.
void ParseNetAddress(const std::string& text, SagaRuntimeApp::RuntimeNetOptions& net)
{
    // An address has a dot or a colon; a join code has neither.
    if (text.find_first_of(".:") == std::string::npos)
    {
        if (const auto code = SagaEngine::Networking::ReadJoinCode(text))
        {
            net.host = code->host;
            net.port = code->port;
            return;
        }
    }
    const auto colon = text.rfind(':');
    net.host = colon == std::string::npos ? text : text.substr(0, colon);
    if (colon != std::string::npos) net.port = ParseNetPort(text.substr(colon + 1), "--net-join");
    if (net.host.empty())
        throw std::invalid_argument("--net-join needs the server's address, like 192.168.1.20:27015.");
}

SagaRuntimeApp::RuntimeCommandLine ParseArgs(int argc, char* argv[])
{
    SagaRuntimeApp::RuntimeCommandLine commandLine;

    for (int i = 1; i < argc; ++i)
    {
        std::string arg = argv[i];

        if (arg == "--headless" || arg == "-h")
        {
            commandLine.launchOptions.headless = true;
        }
        else if (arg == "--package-manifest" && i + 1 < argc)
        {
            commandLine.launchOptions.packageManifestPath =
                std::filesystem::path(argv[++i]);
        }
        else if (arg == "--package-base-directory" && i + 1 < argc)
        {
            commandLine.launchOptions.packageBaseDirectory =
                std::filesystem::path(argv[++i]);
        }
        else if (arg == "--play-envelope" && i + 1 < argc)
        {
            commandLine.playEnvelope = std::filesystem::path(argv[++i]);
        }
        else if (arg == "--local-zone")
        {
            commandLine.input.localZone = true;
        }
        else if (arg == "--record-input" && i + 1 < argc)
        {
            commandLine.input.localZone = true;
            commandLine.input.recording = std::filesystem::path(argv[++i]);
        }
        else if (arg == "--replay-input" && i + 1 < argc)
        {
            commandLine.launchOptions.headless = true;
            commandLine.input.replay = std::filesystem::path(argv[++i]);
        }
        else if (arg == "--replay-map" && i + 1 < argc)
        {
            commandLine.input.replayMap = std::filesystem::path(argv[++i]);
        }
        else if (arg == "--write-input-baseline" && i + 1 < argc)
        {
            commandLine.input.baseline.write = std::filesystem::path(argv[++i]);
        }
        else if (arg == "--check-input-baseline" && i + 1 < argc)
        {
            commandLine.input.baseline.check = std::filesystem::path(argv[++i]);
        }
        else if (arg == "--expect-input-hash" && i + 1 < argc)
        {
            commandLine.input.expectedHash = argv[++i];
        }
        else if (arg == "--smoke-interactions")
        {
            commandLine.smokeInteractions = true;
        }
        else if (arg == "--net-cost")
        {
            commandLine.net.measureCost = true;
        }
        else if (arg == "--net-server" && i + 1 < argc)
        {
            if (commandLine.net.role == SagaRuntimeApp::RuntimeNetRole::Client)
                throw std::invalid_argument("Choose --net-server or --net-join, not both.");
            commandLine.net.role = SagaRuntimeApp::RuntimeNetRole::Server;
            commandLine.net.port = ParseNetPort(argv[++i], "--net-server");
        }
        else if (arg == "--net-open-port")
        {
            commandLine.net.openRouterPort = true;
        }
        else if (arg == "--net-join" && i + 1 < argc)
        {
            if (commandLine.net.role == SagaRuntimeApp::RuntimeNetRole::Server)
                throw std::invalid_argument("Choose --net-server or --net-join, not both.");
            commandLine.net.role = SagaRuntimeApp::RuntimeNetRole::Client;
            ParseNetAddress(argv[++i], commandLine.net);
        }
        else if (arg == "--player-name" && i + 1 < argc)
        {
            commandLine.net.playerName = argv[++i];
            if (commandLine.net.playerName.size() > 32)
                throw std::invalid_argument("--player-name can be at most 32 characters.");
        }
        else if (arg == "--net-max-players" && i + 1 < argc)
        {
            commandLine.net.maxPlayers = static_cast<std::uint32_t>(
                ParseWholeNumber(argv[++i], "--net-max-players", 1, 64));
        }
        else if (arg == "--net-interest" && i + 1 < argc)
        {
            commandLine.net.interestRadius = static_cast<float>(
                ParseWholeNumber(argv[++i], "--net-interest", 0, 100000));
        }
        else if (arg == "--quality" && i + 1 < argc)
        {
            const std::string value = argv[++i];
            if (value == "auto")
                commandLine.graphics.autoQuality = true;
            else if (const auto quality = SagaRuntimeApp::ParseRuntimeQuality(value))
                commandLine.graphics.quality = quality;
            else
                throw std::invalid_argument("--quality takes auto, low, medium, high or ultra.");
        }
        else if (arg == "--render-scale" && i + 1 < argc)
        {
            commandLine.graphics.renderScale = static_cast<std::uint32_t>(
                ParseWholeNumber(argv[++i], "--render-scale", 50, 100));
        }
        else if ((arg == "--vsync" || arg == "--fullscreen") && i + 1 < argc)
        {
            const std::string value = argv[++i];
            if (value != "on" && value != "off")
                throw std::invalid_argument(arg + " takes on or off.");
            (arg == "--vsync" ? commandLine.graphics.vsync : commandLine.graphics.fullscreen) =
                value == "on";
        }
        else if (arg == "--record-net" && i + 1 < argc)
            commandLine.net.recording = argv[++i];
        else if (arg == "--replay-net" && i + 1 < argc)
            commandLine.netReplay = argv[++i];
        else if (arg == "--check-replay-test" && i + 1 < argc)
            commandLine.replayTest = argv[++i];
        else if (arg == "--net-tick" && i + 1 < argc)
            commandLine.netTick = static_cast<std::uint32_t>(ParseWholeNumber(argv[++i], "--net-tick", 0, UINT32_MAX));
        else if (arg == "--export-run" && i + 1 < argc)
        {
            const std::string id = argv[++i];
            if (!commandLine.exportRunId.empty() || !SagaRuntime::Play::ExportRunPaths::ValidId(id))
                throw std::invalid_argument("Invalid export test run ID.");
            commandLine.exportRunId = id;
        }
        else if (arg == "--net-output-tag" && i + 1 < argc)
        {
            const std::string tag = argv[++i];
            const bool valid = !tag.empty() && tag.size() <= 32 &&
                std::all_of(tag.begin(), tag.end(), [](unsigned char c)
                    { return std::isalnum(c) != 0 || c == '-'; });
            if (!valid)
                throw std::invalid_argument(
                    "--net-output-tag takes 1 to 32 letters, digits or dashes, like player-2.");
            commandLine.net.outputTag = tag;
        }
        else if (arg == "--help" || arg == "--?")
        {
            std::printf(
                "Usage: SagaRuntime [options]\n"
                "  --headless, -h        Run without window / renderer\n"
                "  --package-manifest <path>\n"
                "                         Validate startup package manifest before initialization\n"
                "  --package-base-directory <path>\n"
                "                         Resolve package-relative manifest and asset paths from "
                "this directory\n"
                "  --play-envelope <path>\n"
                "                         Run a verified local launch envelope\n"
                "  --local-zone          Stream Play input to a private loopback ZoneServer\n"
                "  --record-input <path> Record local zone commands to a new replay file\n"
                "  --replay-input <path> Verify movement with --play-envelope or --replay-map\n"
                "  --replay-map <path>   Load only a cooked input map for headless verification\n"
                "  --write-input-baseline <path> Save per-command replay results to a new file\n"
                "  --check-input-baseline <path> Report the first differing command and field\n"
                "  --expect-input-hash <hex> Fail if the replay result differs from this hash\n"
                "  --smoke-interactions  Inject the configured logical action twice for headless "
                "proof\n"
                "  --net-server <port>   Host a multiplayer game on this UDP port (usually with "
                "--headless)\n"
                "  --net-open-port       With --net-server: ask the router to forward the port\n"
                "                         (UPnP) and show a join code for friends\n"
                "  --net-join <host[:port]|code>\n"
                "                         Join a multiplayer game by address or join code; the\n"
                "                         port defaults to 27015\n"
                "  --player-name <name>  Name shown to other players when joining\n"
                "  --net-max-players <n> Players a server lets in, 1 to 64 (default 8)\n"
                "  --net-interest <metres>\n"
                "                         Send each player only the objects this near their\n"
                "                         character (default 0: every object)\n"
                "  --quality <level>     Graphics quality: auto, low, medium, high or ultra.\n"
                "                         The first run picks the level for this graphics card\n"
                "  --render-scale <percent>\n"
                "                         Draw the scene at 50 to 100 percent of the window size\n"
                "  --vsync <on|off>      Wait for the screen between frames (default on)\n"
                "  --fullscreen <on|off> Fill the screen (default off)\n"
                "                         Graphics options are saved for the next run of the game\n"
                "  --record-net <path>   Capture this server or client to a new file\n"
                "  --replay-net <path>   Inspect a trusted local multiplayer recording offline\n"
                "  --check-replay-test <case.sagatest>  Check --replay-net <client.saganet> "
                "offline\n"
                "  --net-tick <tick>     Seek a multiplayer recording (default last tick)\n"
                "  --net-output-tag <tag> Name this player's result and log files, like player-2\n"
                "  --net-cost            Write what each object and behavior sends, once a "
                "second,\n"
                "                         beside the result as net-cost.json (for the editor)\n"
                "  --help, --?           Show this help\n");
            commandLine.showHelp = true;
        }
    }

    if (!commandLine.replayTest.empty() && (commandLine.netReplay.empty() || commandLine.netTick))
        throw std::invalid_argument("--check-replay-test requires --replay-net and cannot use --net-tick.");
    if (commandLine.netTick && commandLine.netReplay.empty())
        throw std::invalid_argument("--net-tick requires --replay-net.");
    if (!commandLine.netReplay.empty() && (!commandLine.playEnvelope.empty() ||
        commandLine.net.role != SagaRuntimeApp::RuntimeNetRole::Offline || !commandLine.net.recording.empty() ||
        !commandLine.input.replay.empty() || !commandLine.input.recording.empty() ||
        commandLine.input.localZone || commandLine.smokeInteractions))
        throw std::invalid_argument("--replay-net is a standalone offline mode.");
    return commandLine;
}

[[nodiscard]] bool IsValueOption(const std::string& argument) noexcept
{
    return argument == "--package-manifest" || argument == "--package-base-directory" ||
           argument == "--write-input-baseline" || argument == "--check-input-baseline" ||
           argument == "--replay-input" || argument == "--replay-map" ||
           argument == "--expect-input-hash" || argument == "--record-input" ||
           argument == "--play-envelope" || argument == "--export-run" || argument == "--net-server" ||
           argument == "--net-join" || argument == "--player-name" ||
           argument == "--net-max-players" || argument == "--net-interest" ||
           argument == "--record-net" || argument == "--replay-net" ||
           argument == "--check-replay-test" || argument == "--net-tick" ||
           argument == "--net-output-tag" || argument == "--quality" ||
           argument == "--render-scale" || argument == "--vsync" || argument == "--fullscreen";
}

[[nodiscard]] bool IsFlagOption(const std::string& argument) noexcept
{
    return argument == "--headless" || argument == "-h" ||
           argument == "--local-zone" || argument == "--smoke-interactions" ||
           argument == "--net-cost" || argument == "--net-open-port" || argument == "--help" ||
           argument == "--?";
}

[[nodiscard]] bool ValidateArguments(int argc,
                                     char* argv[],
                                     std::string& error)
{
    for (int i = 1; i < argc; ++i)
    {
        const std::string argument = argv[i] ? argv[i] : "";
        if (IsFlagOption(argument))
        {
            continue;
        }
        if (!IsValueOption(argument))
        {
            error = "Unknown SagaRuntime argument: " + argument;
            return false;
        }
        if (i + 1 >= argc)
        {
            error = argument + " requires a value";
            return false;
        }
        const std::string value = argv[++i] ? argv[i] : "";
        if (value.empty())
        {
            error = argument + " requires a non-empty value";
            return false;
        }
    }
    return true;
}

// One machine-readable line alongside normal startup diagnostics.
// CI can distinguish a failed assertion (1) from unusable evidence (2).
int RunReplayTest(const std::filesystem::path& file, const std::filesystem::path& candidate)
{
    using namespace SagaEngine::Replay;
    MultiplayerRecording client;
    ReplayTestResult result;
    if (client.Load(candidate) != WorldRecordResult::Ok)
        result.status = ReplayTestStatus::InvalidClient;
    else
        result = CheckReplayTest(file, client);

    const auto& report = result.comparison;
    nlohmann::json output = {{"required", result.required}, {"paired", report.paired},
                             {"differences", report.differences}};
    int exitCode = 2;
    switch (result.status)
    {
    case ReplayTestStatus::Passed: output["status"] = "passed"; exitCode = 0; break;
    case ReplayTestStatus::Mismatch: output["status"] = "mismatch"; exitCode = 1; break;
    case ReplayTestStatus::MissingCheckpoint:
        output["status"] = "missing_checkpoint";
        output["clientTick"] = *result.missingClientTick;
        break;
    case ReplayTestStatus::InvalidClient: output["status"] = "invalid_client"; break;
    case ReplayTestStatus::InvalidTest: output["status"] = "invalid_test"; break;
    }
    if (!report.details.empty())
    {
        const auto& diff = report.details.front();
        output["first"] = {{"serverTick", diff.tickA}, {"clientTick", diff.tickB},
                           {"entity", diff.entity}, {"field", DifferenceFieldName(diff.field)},
                           {"behavior", diff.behavior}, {"key", diff.key},
                           {"expected", diff.valueA}, {"actual", diff.valueB}};
    }
    const auto json = output.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
    std::printf("REPLAY_TEST %s\n", json.c_str());
    return exitCode;
}

} // namespace

namespace SagaRuntimeApp
{

int RunRuntimeApplication(int argc, char* argv[])
{
    SagaEngine::Core::Log::Init();

    std::string argumentError;
    if (!ValidateArguments(argc, argv, argumentError))
    {
        LOG_ERROR(kLogTag, "%s", argumentError.c_str());
        SagaEngine::Core::Log::Shutdown();
        return 2;
    }

    SagaRuntimeApp::RuntimeCommandLine commandLine;
    try
    {
        commandLine = ParseArgs(argc, argv);
    }
    catch (const std::exception& error)
    {
        LOG_ERROR(kLogTag, "Invalid SagaRuntime arguments: %s", error.what());
        SagaEngine::Core::Log::Shutdown();
        return 2;
    }
    if (commandLine.showHelp)
    {
        SagaEngine::Core::Log::Shutdown();
        return 0;
    }
    if (const auto error = commandLine.input.Validate(commandLine.smokeInteractions); !error.empty())
    {
        LOG_ERROR(kLogTag, "%s", error.c_str());
        SagaEngine::Core::Log::Shutdown();
        return 2;
    }
    if (!commandLine.netReplay.empty())
    {
        using namespace SagaEngine::Replay;
        SagaEngine::ECS::EnsureStandardComponentsRegistered();
        if (!commandLine.replayTest.empty())
        {
            const auto exitCode = RunReplayTest(commandLine.replayTest, commandLine.netReplay);
            SagaEngine::Core::Log::Shutdown();
            return exitCode;
        }
        MultiplayerRecording tape;
        WorldPlayback playback;
        if (tape.Load(commandLine.netReplay) != WorldRecordResult::Ok ||
            playback.Open(tape.Worlds()) != PlaybackResult::Ok)
        {
            LOG_ERROR(kLogTag, "Cannot load multiplayer recording.");
            SagaEngine::Core::Log::Shutdown();
            return 1;
        }
        const auto tick = commandLine.netTick.value_or(*tape.Worlds().TickAt(tape.Worlds().FrameCount() - 1));
        const auto* frame = tape.At(tick);
        if (!frame || playback.Seek(tick) != PlaybackResult::Ok)
        {
            LOG_ERROR(kLogTag, "Cannot seek to multiplayer tick %u.", tick);
            SagaEngine::Core::Log::Shutdown();
            return 1;
        }
        std::printf("role=%s local=%u tick=%u checkpoint=%u hz=%u entities=%u "
                    "players=%zu owners=%zu state=%zu events=%zu\n",
                    frame->localPlayer ? "client" : "server", frame->localPlayer, tick,
                    *playback.CheckpointTick(), tape.Worlds().Rate(), playback.World()->EntityCount(),
                    frame->players.size(), frame->owners.size(), frame->state.size(), tape.Events(0, tick).size());
        SagaEngine::Core::Log::Shutdown();
        return 0;
    }
    auto startupReport = PrepareRuntimeStartup(commandLine.launchOptions);
    if (!startupReport.Succeeded())
    {
        SagaEngine::Core::Log::Shutdown();
        return 1;
    }

    SagaEngine::Resources::AssetRegistry assetRegistry;
    if (!BootstrapRuntimeAssets(
            startupReport.sessionDescriptor,
            assetRegistry))
    {
        SagaEngine::Core::Log::Shutdown();
        return 1;
    }

    const SagaRuntimeApp::RuntimeHostResult hostResult =
        SagaRuntimeApp::RuntimeHost(commandLine.playEnvelope,
            commandLine.launchOptions.headless,
            commandLine.smokeInteractions, commandLine.input, commandLine.net,
            commandLine.graphics, commandLine.exportRunId).Run();
    if (!hostResult.ok)
    {
        LOG_ERROR(kLogTag,
                  "%s: %s",
                  hostResult.diagnosticId.c_str(),
                  hostResult.message.c_str());
    }
    SagaEngine::Core::Log::Shutdown();
    return hostResult.exitCode;
}

} // namespace SagaRuntimeApp
