// SPDX-License-Identifier: MPL-2.0

#include "SagaEditor/Standalone/GameExport.h"

#include "SagaEditor/Performance/BuildProfiles.h"
#include "SagaEditor/Play/PlaySourceSnapshot.h"
#include "SagaEditor/Workspace/EditorDocumentWorkspace.h"

#include <chrono>
#include <cstdlib>
#include <fstream>

namespace SagaEditor
{
namespace
{
constexpr const char* kDefaultProfiles =
    "{\n"
    "  \"profiles\": [\n"
    "    {\n"
    "      \"id\": \"standalone\",\n"
    "      \"kind\": \"Standalone\"\n"
    "    }\n"
    "  ],\n"
    "  \"schemaVersion\": 1\n"
    "}\n";

DocumentDiagnostic Problem(std::string code, std::string message,
                           std::filesystem::path path = {})
{ return {std::move(code), std::move(message), std::move(path), 0, 0}; }
} // namespace

std::filesystem::path DefaultGameExportsRoot()
{
#ifdef _WIN32
    const char* home = std::getenv("USERPROFILE");
#else
    const char* home = std::getenv("HOME");
#endif
    if (!home || !*home) return {};
    return std::filesystem::path(home) / "Saga Exports";
}

std::filesystem::path GameExportDirectory(const std::filesystem::path& exportsRoot,
                                          const std::string& gameName)
{
    std::string folder;
    for (const char character : gameName)
    {
        const bool plain = (character >= 'a' && character <= 'z') ||
            (character >= 'A' && character <= 'Z') ||
            (character >= '0' && character <= '9') ||
            character == '-' || character == '_' || character == ' ';
        folder.push_back(plain ? character : '-');
    }
    while (!folder.empty() && (folder.back() == ' ' || folder.back() == '-'))
        folder.pop_back();
    while (!folder.empty() && (folder.front() == ' ' || folder.front() == '-'))
        folder.erase(folder.begin());
    if (folder.empty()) folder = "Game";
    return exportsRoot / folder;
}

GameExportPlan PlanGameExport(const EditorDocumentWorkspace& workspace,
                              const std::filesystem::path& runtimeExecutable,
                              ScriptAnalysisToolchain toolchain,
                              std::filesystem::path exportsRoot)
{
    GameExportPlan plan;
    const auto* project = workspace.Project();
    if (!project || project->rootPath.empty())
    {
        plan.diagnostics.push_back(Problem("Export.Project.Missing",
            "Open a project before exporting a game."));
        return plan;
    }
    std::error_code error;
    if (runtimeExecutable.empty() || !std::filesystem::is_regular_file(runtimeExecutable, error))
    {
        plan.diagnostics.push_back(Problem("Export.Runtime.Missing",
            "Saga's game runtime is missing. Reinstall Saga, then export again.",
            runtimeExecutable));
        return plan;
    }
    const std::filesystem::path root(project->rootPath);
    const auto profilesPath = root / "BuildProfiles.saga.json";
    if (!std::filesystem::exists(profilesPath, error))
    {
        std::ofstream output(profilesPath, std::ios::binary);
        output << kDefaultProfiles;
        if (!output)
        {
            plan.diagnostics.push_back(Problem("Export.Profile.WriteFailed",
                "Saga could not write the project's build settings.", profilesPath));
            return plan;
        }
    }
    const auto loaded = BuildProfiles::Load(profilesPath, root);
    // A standalone profile when there is one; any declared profile can drive
    // a build, so a project with only measurement profiles still exports.
    const BuildProfileDefinition* standalone = nullptr;
    for (const auto& profile : loaded.document.profiles)
        if (profile.kind == BuildProfileKind::Standalone) { standalone = &profile; break; }
    if (!standalone && !loaded.document.profiles.empty())
        standalone = &loaded.document.profiles.front();
    if (!loaded.succeeded || !standalone)
    {
        plan.diagnostics.push_back(Problem("Export.Profile.Missing",
            loaded.succeeded
                ? "The project's build settings declare no build. Add one with kind "
                  "\"Standalone\" to BuildProfiles.saga.json."
                : "The project's build settings could not be read: " +
                  (loaded.diagnostics.empty() ? std::string("unknown problem")
                                              : loaded.diagnostics.front().message),
            profilesPath));
        return plan;
    }
    const auto [verified, profileProblems] =
        BuildProfiles::CreateBuildInput(loaded.document, standalone->id);
    if (!profileProblems.empty())
    {
        plan.diagnostics.push_back(Problem("Export.Profile.Invalid",
            profileProblems.front().message, profilesPath));
        return plan;
    }
    const auto ticks = std::chrono::steady_clock::now().time_since_epoch().count();
    auto captured = CapturePlaySourceSnapshot(workspace, "export-" + std::to_string(ticks));
    if (!captured.Succeeded())
    {
        plan.diagnostics = std::move(captured.diagnostics);
        if (plan.diagnostics.empty())
            plan.diagnostics.push_back(Problem("Export.Snapshot.Failed",
                "Saga could not read the project to export it."));
        return plan;
    }
    StandaloneBuildRequest request;
    request.source = std::move(*captured.snapshot);
    // An exported game starts where the project starts, whichever scene is
    // open in the editor.
    if (const auto* start = workspace.StartScene())
        request.source.startSceneId = start->SceneId();
    request.buildProfilesPath = profilesPath;
    request.profileId = verified.profileId;
    request.profileHash = verified.profileHash;
    request.runtimeIdentifier = "host";
    request.runtimeExecutable = runtimeExecutable;
    if (exportsRoot.empty()) exportsRoot = DefaultGameExportsRoot();
    if (exportsRoot.empty()) exportsRoot = root / "Build" / "Export";
    request.outputDirectory = GameExportDirectory(exportsRoot, project->name);
    request.toolchain = std::move(toolchain);
    plan.request = std::move(request);
    return plan;
}

} // namespace SagaEditor
