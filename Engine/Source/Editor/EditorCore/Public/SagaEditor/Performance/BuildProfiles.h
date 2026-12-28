// SPDX-License-Identifier: MPL-2.0

#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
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

/// Portable project defaults. The developer's absolute output path stays in
/// their editor settings, outside the checked-in profile and its hash.
struct GameExportOptions final
{
    std::string gameName;
    std::string launcherName; // Empty follows the game name on Windows, run on Unix.
    bool createZip = true;
    std::string consoleMode = "OnDemand";
    GameIdentity identity{};

    static bool ValidConsoleMode(std::string_view mode)
    {
        return mode == "Disabled" || mode == "OnDemand" || mode == "Always";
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
