// SPDX-License-Identifier: MPL-2.0

#pragma once

#include "SagaEditor/Documents/Document.h"
#include "SagaEditor/Performance/BuildProfiles.h"
#include "SagaEditor/Play/PlaySourceSnapshot.h"
#include "SagaEditor/Scripting/ScriptAnalysisCoordinator.h"
#include "SagaEditor/Standalone/StandalonePublicationTransaction.h"

#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace SagaEditor
{
enum class StandaloneBuildState
{
    Idle, Capturing, Materializing, Building, Verifying, Publishing,
    Succeeded, Failed, Cancelled
};

struct BuildInputFile
{
    std::filesystem::path sourcePath;
    std::filesystem::path snapshotPath;
    std::string hash;
    std::uintmax_t size = 0;
    std::shared_ptr<const std::string> ownedBytes;
};

enum class ManagedRuntimeClosureRole
{
    Manifest, Host, HostFxr, HostPolicy, Framework, Tool, AdjacentAsset
};

struct ManagedRuntimeClosureEntry
{
    std::filesystem::path sourcePath;
    std::filesystem::path relativePath;
    std::string hash;
    std::uintmax_t size = 0;
    ManagedRuntimeClosureRole role = ManagedRuntimeClosureRole::AdjacentAsset;
    std::string frameworkVersion;
    std::string runtimeIdentifier;
    ManagedToolResolutionMode resolutionMode = ManagedToolResolutionMode::Unresolved;
    std::shared_ptr<const std::string> ownedBytes;
};

struct ManagedRuntimeClosure
{
    std::string hash;
    std::vector<ManagedRuntimeClosureEntry> entries;
};

struct BuildInputSnapshot
{
    int schemaVersion = 2;
    std::string snapshotId;
    std::string projectId;
    std::string projectHash;
    std::string lockHash;
    std::string packageGenerationId;
    std::string packageGenerationHash;
    std::string packageGraphHash;
    std::string profileId;
    std::string profileHash;
    GameExportMode exportMode = GameExportMode::Release;
    GameDistribution distribution = GameDistribution::GameAndServer;
    GameServerSettings server{};
    bool packContent = false;
    std::string target;
    std::string runtimeIdentifier;
    std::string configuration;
    std::string runtimeHash;
    std::map<std::string, std::string> toolHashes;
    ManagedRuntimeClosure managedRuntimeClosure;
    std::shared_ptr<const std::string> runtimeBytes;
    /// Shared libraries that sit beside the runtime and ship with it
    /// (Windows: the C++ runtime and nethost DLLs). Empty elsewhere.
    std::vector<BuildInputFile> runtimeLibraries;
    std::vector<BuildInputFile> files;
    std::string canonicalJson;
};

enum class ReproducibilityClassification
{
    NotComparable,
    ByteReproducible,
    SemanticContentAddressed,
    NonReproducible,
};

struct ReproducibilityFileDifference
{
    std::filesystem::path path;
    std::string firstHash;
    std::string secondHash;
    bool publicationMetadata = false;
};

struct ReproducibilityComparison
{
    ReproducibilityClassification classification =
        ReproducibilityClassification::NotComparable;
    std::vector<ReproducibilityFileDifference> differences;
    [[nodiscard]] std::string Name() const;
};

struct StandaloneBuildProgress
{
    StandaloneBuildState state = StandaloneBuildState::Idle;
    unsigned completed = 0;
    unsigned total = 0;
    std::string message;
};

struct StandaloneBuildRequest
{
    PlaySourceSnapshot source;
    std::filesystem::path buildProfilesPath;
    std::string profileId;
    std::string profileHash;
    std::string target = "desktop";
    std::string runtimeIdentifier;
    std::string configuration = "RelWithDebInfo";
    std::filesystem::path runtimeExecutable;
    std::filesystem::path outputDirectory;
    ScriptAnalysisToolchain toolchain;
    unsigned captureAttempts = 2;
    std::function<bool()> cancellationRequested;
    std::function<void(const StandaloneBuildProgress&)> progress;
    std::function<void()> beforeIdentitySecondRead;
    std::function<void()> afterCapture;
    std::function<void()> beforePublish;
    /// Optional publication policy/failure-injection boundary. Production
    /// callers leave it empty; false preserves the prior valid output.
    std::function<bool()> publicationAllowed;
    std::function<bool(StandalonePublicationBoundary)> publicationTransitionAllowed;
    std::string launcherName; // Optional file stem from BuildProfiles.saga.json.
    std::string consoleMode = "OnDemand";
    GameIdentity identity{};
    GameExportMode exportMode = GameExportMode::Release;
    // Existing programmatic callers used the combined package. The editor
    // and CLI always supply the project's explicit distribution.
    GameDistribution distribution = GameDistribution::GameAndServer;
    GameServerSettings server{};
    bool packContent = false;
};

struct StandaloneBuildExecution
{
    bool passed = false;
    bool cancelled = false;
    std::filesystem::path preparedRoot;
    std::filesystem::path canonicalManifestPath;
    std::filesystem::path localEnvelopePath;
    std::map<std::string, std::string> hashes;
    std::vector<DocumentDiagnostic> diagnostics;
    std::filesystem::path scriptSymbols{};
};

struct StandaloneBuildResult
{
    StandaloneBuildState state = StandaloneBuildState::Failed;
    bool published = false;
    bool preservedPreviousOutput = false;
    StandalonePublicationRecoveryResult publicationRecovery;
    BuildInputSnapshot snapshot;
    std::filesystem::path outputDirectory;
    std::filesystem::path manifestPath;
    std::string manifestHash;
    std::map<std::string, std::string> artifactHashes;
    std::filesystem::path launcherFile;
    std::string playSessionId;
    std::string title;
    std::string consoleMode;
    std::vector<DocumentDiagnostic> diagnostics;
    /// The game's C# was compiled to machine code; it ships no IL and no .NET.
    bool nativeGameCode = false;
    /// Why the game's C# shipped as IL, when it did.
    std::string nativeGameCodeNotice;
    /// Microsoft's C++ Build Tools were the missing piece; Saga can start
    /// their installer for the creator.
    bool nativeGameCodeNeedsCppTools = false;
    std::uint64_t contentObjects = 0;
    std::uint64_t contentBytes = 0;
    std::uint64_t packBytes = 0;
    std::uint64_t totalBytes = 0;
    std::uint64_t totalFiles = 0;
    [[nodiscard]] bool Succeeded() const noexcept
    { return state == StandaloneBuildState::Succeeded && published; }
};

using StandaloneBuildExecutor = std::function<StandaloneBuildExecution(
    const PlaySourceSnapshot&, const std::filesystem::path&,
    const StandaloneBuildRequest&)>;

/// Directory containing the runtime, project, multiplayer utilities and metadata.
[[nodiscard]] std::filesystem::path StandaloneDataDirectory(const std::filesystem::path& root);
/// File name of the native runtime inside a published build's bin folder.
[[nodiscard]] std::filesystem::path StandaloneRuntimeFileName();
/// File name of the one launcher a published build offers its player.
[[nodiscard]] std::filesystem::path StandaloneLauncherFileName();
/// Join utility file name relative to the data directory.
[[nodiscard]] std::filesystem::path StandaloneJoinFileName();
/// Server launcher relative to the top of the exported folder.
[[nodiscard]] std::filesystem::path StandaloneServerLauncherPath();

/// Shared snapshot, staging, verification, and publication authority used by
/// the Editor and the command-line entry point. Compilation remains delegated
/// to the existing Play, SagaScript, and SagaPackager authorities.
class StandaloneBuildCoordinator
{
public:
    [[nodiscard]] static bool CheckOutputPath(const StandaloneBuildRequest& request,
                                              std::vector<DocumentDiagnostic>& diagnostics);
    [[nodiscard]] StandaloneBuildResult Build(
        const StandaloneBuildRequest& request,
        StandaloneBuildExecutor executor = {}) const;
    [[nodiscard]] static std::optional<BuildInputSnapshot> Capture(
        const StandaloneBuildRequest& request,
        std::vector<DocumentDiagnostic>& diagnostics);
    [[nodiscard]] static ReproducibilityComparison CompareReproducibility(
        const StandaloneBuildResult& first,
        const StandaloneBuildResult& second);
    [[nodiscard]] static std::string SerializeReport(
        const StandaloneBuildResult& result);

private:
    [[nodiscard]] StandaloneBuildResult BuildUnguarded(
        const StandaloneBuildRequest& request, StandaloneBuildExecutor executor) const;
};
} // namespace SagaEditor
