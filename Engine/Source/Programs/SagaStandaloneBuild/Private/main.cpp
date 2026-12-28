// SPDX-License-Identifier: MPL-2.0

#include "SagaEditor/Standalone/StandaloneBuildCoordinator.h"
#include "SagaEditor/Standalone/GameExportSettings.h"
#include "SagaEditor/Performance/BuildProfiles.h"
#include "SagaEditor/Play/PlaySourceSnapshot.h"
#include "SagaEditor/Workspace/EditorDocumentWorkspace.h"

#include <filesystem>
#include <iostream>
#include <map>
#include <optional>

namespace
{
struct Arguments
{
    std::filesystem::path project;
    std::filesystem::path output;
    std::filesystem::path runtime;
    std::string profile;
    std::string runtimeIdentifier;
    std::string configuration = "RelWithDebInfo";
    std::optional<SagaEditor::GameExportMode> exportMode;
    std::optional<SagaEditor::GameDistribution> distribution;
    std::optional<bool> packContent;
};

bool Parse(int argc, char* argv[], Arguments& result)
{
    std::map<std::string, std::string*> strings = {
        {"--profile", &result.profile}, {"--rid", &result.runtimeIdentifier},
        {"--configuration", &result.configuration}};
    std::map<std::string, std::filesystem::path*> paths = {
        {"--project", &result.project}, {"--output", &result.output},
        {"--runtime", &result.runtime}};
    for (int index = 1; index < argc; ++index)
    {
        const std::string option = argv[index];
        if (option == "--help") return false;
        if (index + 1 >= argc) return false;
        if (option == "--export-mode")
        {
            SagaEditor::GameExportMode mode{};
            if (result.exportMode || !SagaEditor::ParseGameExportMode(argv[++index], mode))
                return false;
            result.exportMode = mode;
        }
        else if (option == "--content")
        {
            const std::string value = argv[++index];
            if (result.packContent || (value != "packed" && value != "loose")) return false;
            result.packContent = value == "packed";
        }
        else if (option == "--distribution")
        {
            SagaEditor::GameDistribution distribution{};
            if (result.distribution || !SagaEditor::ParseDistribution(argv[++index], distribution))
                return false;
            result.distribution = distribution;
        }
        else if (const auto found = strings.find(option); found != strings.end())
            *found->second = argv[++index];
        else if (const auto found = paths.find(option); found != paths.end())
            *found->second = argv[++index];
        else return false;
    }
    return !result.project.empty() && !result.output.empty() &&
        !result.runtime.empty() && !result.profile.empty() &&
        !result.runtimeIdentifier.empty();
}
}

int main(int argc, char* argv[])
{
    Arguments arguments;
    if (!Parse(argc, argv, arguments))
    {
        std::cerr << "Usage: SagaStandaloneBuild --project <file> --profile <id> "
                     "--output <directory> --runtime <SagaRuntime> --rid <runtime-id> "
                     "[--configuration <name>] [--export-mode Release|Development] "
                     "[--distribution GameOnly|GameAndServer|DedicatedServer|Client] [--content packed|loose]\n";
        return 2;
    }

    SagaEditor::EditorDocumentWorkspace workspace;
    if (!workspace.OpenProject(arguments.project))
    {
        std::cerr << "Standalone.Build.ProjectOpenFailed: '" << arguments.project.string()
                  << "' could not be opened.\n";
        for (const auto& diagnostic : workspace.LastOpenDiagnostics())
            std::cerr << diagnostic.code << ": " << diagnostic.message
                      << (diagnostic.path.empty() ? "" : " [" + diagnostic.path.string() + "]")
                      << '\n';
        return 3;
    }
    const std::filesystem::path root = workspace.Project()->rootPath;
    auto profiles = SagaEditor::BuildProfiles::Load(
        root / "BuildProfiles.saga.json", root);
    if (!profiles.succeeded)
    {
        if (profiles.diagnostics.empty()) std::cerr << "BuildProfiles.Invalid\n";
        for (const auto& diagnostic : profiles.diagnostics)
            std::cerr << diagnostic.code << ": " << diagnostic.message << '\n';
        return 4;
    }
    const auto [verified, profileDiagnostics] =
        SagaEditor::BuildProfiles::CreateBuildInput(profiles.document, arguments.profile);
    if (!profileDiagnostics.empty())
    {
        for (const auto& diagnostic : profileDiagnostics)
            std::cerr << diagnostic.code << ": " << diagnostic.message << '\n';
        return 5;
    }
    const auto session = "standalone-" + verified.profileHash.substr(
        verified.profileHash.size() > 16 ? verified.profileHash.size() - 16 : 0);
    const auto captured = SagaEditor::CapturePlaySourceSnapshot(workspace, session);
    if (!captured.Succeeded())
    {
        if (captured.diagnostics.empty()) std::cerr << "Build.Snapshot.Failed\n";
        for (const auto& diagnostic : captured.diagnostics)
            std::cerr << diagnostic.code << ": " << diagnostic.message
                      << (diagnostic.path.empty() ? "" : " [" + diagnostic.path.string() + "]")
                      << '\n';
        return 6;
    }

    SagaEditor::StandaloneBuildRequest request;
    request.source = *captured.snapshot;
    request.buildProfilesPath = root / "BuildProfiles.saga.json";
    request.profileId = verified.profileId;
    request.profileHash = verified.profileHash;
    auto& options = profiles.document.gameExport;
    if (arguments.exportMode) options.mode = *arguments.exportMode;
    if (arguments.distribution) options.distribution = *arguments.distribution;
    request.exportMode = options.mode;
    request.distribution = options.distribution;
    request.packContent = arguments.packContent.value_or(options.Packed());
    request.server = options.server;
    request.launcherName = SagaEditor::GameLauncherStem(options, workspace.Project()->name);
    request.consoleMode = options.ConsoleMode();
    request.identity = SagaEditor::ResolveGameIdentity(options, workspace.Project()->name);
    request.runtimeIdentifier = arguments.runtimeIdentifier;
    request.configuration = arguments.configuration;
    request.runtimeExecutable = arguments.runtime;
    request.outputDirectory = arguments.output;
    request.toolchain = SagaEditor::DiscoverScriptAnalysisToolchain();
    request.progress = [](const SagaEditor::StandaloneBuildProgress& progress)
    { std::cerr << progress.message << '\n'; };

    const auto result = SagaEditor::StandaloneBuildCoordinator{}.Build(request);
    std::cout << SagaEditor::StandaloneBuildCoordinator::SerializeReport(result);
    for (const auto& diagnostic : result.diagnostics)
        std::cerr << diagnostic.code << ": " << diagnostic.message
                  << (diagnostic.path.empty() ? "" : " [" + diagnostic.path.string() + "]")
                  << '\n';
    if (result.Succeeded())
        std::cerr << "Published standalone build: " << result.outputDirectory.string() << '\n';
    return result.Succeeded() ? 0 : 7;
}
