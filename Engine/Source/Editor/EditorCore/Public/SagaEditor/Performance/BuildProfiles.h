// SPDX-License-Identifier: MPL-2.0

#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <initializer_list>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace SagaEditor
{
enum class BuildProfileKind
{
    Diagnostics,
    Benchmark,
    /// Plain standalone build of the project; declares no measurement.
    Standalone,
};

struct BuildProfileDiagnostic final
{
    std::string code;
    std::string message;
};

struct BuildProfileDefinition final
{
    std::string id;
    BuildProfileKind kind = BuildProfileKind::Diagnostics;
    std::string scenarioId;
    int warmup = 0;
    int trials = 0;
    int measuredIterations = 0;
    double fixedStepSeconds = 0.0;
    std::uint64_t seed = 0;
    int workload = 0;
    std::vector<std::string> requestedCounters;
    std::string runtimeMode;
    std::filesystem::path evidencePath;
};

struct GameIdentity final
{
    std::string title; // Empty follows the game name.
    std::string company;
    std::string version = "1.0.0";
    std::string iconPng; // Normalized 256 px PNG, base64. No machine-local source path.
};

// How the project's C# and diagnostics ship. Independent of the toolchain
// configuration and the project's named benchmark/standalone profile.
enum class GameExportMode { Release, Development };

[[nodiscard]] constexpr const char* GameExportModeName(GameExportMode mode) noexcept
{
    return mode == GameExportMode::Development ? "Development" : "Release";
}

[[nodiscard]] inline bool ParseGameExportMode(std::string_view text, GameExportMode& mode)
{
    if (text == "Release") mode = GameExportMode::Release;
    else if (text == "Development") mode = GameExportMode::Development;
    else return false;
    return true;
}

enum class GameDistribution { GameOnly, GameAndServer, DedicatedServer, Client };

[[nodiscard]] constexpr const char* DistributionName(GameDistribution value) noexcept
{
    switch (value)
    {
    case GameDistribution::GameOnly: return "GameOnly";
    case GameDistribution::GameAndServer: return "GameAndServer";
    case GameDistribution::DedicatedServer: return "DedicatedServer";
    case GameDistribution::Client: return "Client";
    }
    return "";
}

[[nodiscard]] inline bool ParseDistribution(std::string_view text, GameDistribution& value)
{
    for (const auto option : {GameDistribution::GameOnly, GameDistribution::GameAndServer,
                              GameDistribution::DedicatedServer, GameDistribution::Client})
        if (text == DistributionName(option)) { value = option; return true; }
    return false;
}

[[nodiscard]] constexpr bool IncludesServer(GameDistribution value) noexcept
{
    return value == GameDistribution::GameAndServer || value == GameDistribution::DedicatedServer;
}

struct GameServerSettings
{
    int port = 27015;
    int maxPlayers = 8;
    int playerRange = 0;
    bool openPort = false;

    [[nodiscard]] bool Valid() const noexcept
    {
        return port >= 1 && port <= 65535 && maxPlayers >= 1 && maxPlayers <= 64 &&
               playerRange >= 0 && playerRange <= 100000;
    }
};

/// Portable project defaults. The developer's absolute output path stays in
/// their editor settings, outside the checked-in profile and its hash.
struct GameExportOptions final
{
    std::string gameName;
    std::string launcherName; // Empty follows the game name on Windows, run on Unix.
    // The original fields remain the Release preferences for existing projects.
    bool createZip = true;
    std::string consoleMode = "OnDemand";
    GameIdentity identity{};
    GameExportMode mode = GameExportMode::Release;
    bool developmentZip = false;
    std::string developmentConsole = "Always";
    GameDistribution distribution = GameDistribution::GameOnly;
    GameServerSettings server{};
    bool packContent = true;
    bool developmentPackContent = false;

    [[nodiscard]] bool Packed() const
    {
        return mode == GameExportMode::Development ? developmentPackContent : packContent;
    }

    [[nodiscard]] bool ZipEnabled() const
    {
        return mode == GameExportMode::Development ? developmentZip : createZip;
    }

    [[nodiscard]] const std::string& ConsoleMode() const
    {
        return mode == GameExportMode::Development ? developmentConsole : consoleMode;
    }

    static bool ValidConsoleMode(std::string_view value)
    {
        return value == "Disabled" || value == "OnDemand" || value == "Always";
    }
};

struct BuildProfilesDocument final
{
    static constexpr int CurrentSchemaVersion = 1;
    int schemaVersion = CurrentSchemaVersion;
    std::vector<BuildProfileDefinition> profiles;
    std::string canonicalJson;
    std::string contentHash;
    GameExportOptions gameExport;
};

struct BuildProfilesLoadResult final
{
    bool succeeded = false;
    BuildProfilesDocument document;
    std::vector<BuildProfileDiagnostic> diagnostics;
};

struct VerifiedBenchmarkRunInput final
{
    int schemaVersion = 1;
    std::string profileId;
    std::string profileHash;
    std::string scenarioId;
    int warmup = 0;
    int trials = 0;
    int measuredIterations = 0;
    double fixedStepSeconds = 0.0;
    std::uint64_t seed = 0;
    int workload = 0;
    std::vector<std::string> requestedCounters;
    std::string runtimeMode;
    std::filesystem::path evidencePath;
    std::string canonicalJson;
};

/// Identity a standalone build binds: one validated profile of any kind and
/// the content hash of the document that declares it.
struct VerifiedBuildProfileInput final
{
    std::string profileId;
    std::string profileHash;
};

struct BenchmarkStatistics final
{
    double medianNanoseconds = 0.0;
    double p95Nanoseconds = 0.0;
    double p99Nanoseconds = 0.0;
    double varianceNanosecondsSquared = 0.0;
};

class BuildProfiles final
{
public:
    [[nodiscard]] static BuildProfilesLoadResult Load(
        const std::filesystem::path& profilePath,
        const std::filesystem::path& projectRoot);
    [[nodiscard]] static std::pair<VerifiedBenchmarkRunInput,
        std::vector<BuildProfileDiagnostic>> CreateRunInput(
        const BuildProfilesDocument& document, std::string_view profileId);
    [[nodiscard]] static std::pair<VerifiedBuildProfileInput,
        std::vector<BuildProfileDiagnostic>> CreateBuildInput(
        const BuildProfilesDocument& document, std::string_view profileId);
    [[nodiscard]] static BenchmarkStatistics CalculateStatistics(
        const std::vector<double>& rawNanoseconds);
};
}
