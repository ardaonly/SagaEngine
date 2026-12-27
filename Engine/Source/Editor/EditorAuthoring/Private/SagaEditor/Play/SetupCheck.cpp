// SPDX-License-Identifier: MPL-2.0

#include "SagaEditor/Play/SetupCheck.h"

#include "SagaEditor/Diagnostics/ToolchainDoctor.h"
#include "SagaEditor/Play/PlayCheck.h"
#include "SagaEditor/Workspace/EditorDocumentWorkspace.h"
#include "SagaEngine/Core/Platform/ProcessPaths.h"

#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdlib>
#include <fstream>
#include <system_error>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shlobj.h>
#ifdef _MSC_VER
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "ole32.lib")
#endif
#endif

namespace SagaEditor
{
namespace
{
namespace fs = std::filesystem;
using SagaEngine::Core::PathToUtf8;

EditorDiagnostic Problem(EditorDiagnosticSeverity severity, std::string code, std::string message,
                         const fs::path& path = {})
{
    EditorDiagnostic problem;
    problem.severity = severity;
    problem.source = kSetupCheckDiagnosticSource;
    problem.code = std::move(code);
    problem.message = std::move(message);
    if (!path.empty()) problem.location.resource = PathToUtf8(path);
    return problem;
}

SetupCheckStep MakeStep(std::string id, std::string title, bool passed = false)
{
    SetupCheckStep step;
    step.id = std::move(id);
    step.title = std::move(title);
    step.passed = passed;
    return step;
}

EditorDiagnostic Problem(const DocumentDiagnostic& diagnostic)
{
    return Problem(EditorDiagnosticSeverity::Error, diagnostic.code, diagnostic.message,
                   diagnostic.path);
}

SetupCheckStep TextStep()
{
    auto step = MakeStep("text", "Letters in folder names", true);
    if (!SagaEngine::Core::ProcessTextIsUtf8())
    {
        step.passed = false;
        step.problems.push_back(Problem(EditorDiagnosticSeverity::Error, "Setup.Text.NotUtf8",
            "This Saga reads folder names in the old Windows code page, so a folder "
            "with a letter such as I with a dot, g with a breve or e with an accent "
            "can break projects."));
        step.fix = "Update Windows to version 10 1903 or later, or install the newest Saga "
                   "again.";
    }
    return step;
}

SetupCheckStep ToolsStep(const fs::path& productExecutable)
{
    auto step = MakeStep("tools", "Installed tools", true);
    const auto health = DiagnoseToolchain(productExecutable);
    for (const auto& check : health.checks)
    {
        if (check.severity == EditorDiagnosticSeverity::Info) continue;
        step.problems.push_back(Problem(check.severity, check.code, check.message, check.path));
        if (check.severity == EditorDiagnosticSeverity::Error)
        {
            step.passed = false;
            if (step.fix.empty()) step.fix = check.suggestion;
        }
    }
    if (!step.passed && step.fix.empty())
        step.fix = "Install Saga again; a part of it is missing or damaged.";
    return step;
}

bool CanWriteIn(const fs::path& folder)
{
    std::error_code error;
    fs::create_directories(folder, error);
    if (error) return false;
    const auto probe = folder / ".saga-setup-check-write-test";
    {
        std::ofstream out(probe, std::ios::binary);
        if (!(out << "saga\n")) return false;
    }
    const bool written = fs::is_regular_file(probe, error) && !error;
    fs::remove(probe, error);
    return written && !error;
}

SetupCheckStep FolderStep(const fs::path& folder)
{
    auto step = MakeStep("folder", "Project folder", true);
    if (folder.empty() || !CanWriteIn(folder))
    {
        step.passed = false;
        step.problems.push_back(Problem(EditorDiagnosticSeverity::Error,
            "Setup.Folder.NotWritable", "Saga cannot save projects in this folder.", folder));
        step.fix = "Choose another project folder, or allow Saga in your antivirus or "
                   "Controlled folder access settings.";
        return step;
    }
    const auto text = PathToUtf8(folder);
    if (text.find("OneDrive") != std::string::npos)
        step.problems.push_back(Problem(EditorDiagnosticSeverity::Info,
            "Setup.Folder.OneDrive",
            "This folder is synced by OneDrive. Saga works there, but a sync in the "
            "middle of a build can lock files.", folder));
    return step;
}

std::string Stamp()
{
    return std::to_string(std::chrono::system_clock::now().time_since_epoch().count());
}

const char* SeverityWord(EditorDiagnosticSeverity severity)
{
    switch (severity)
    {
        case EditorDiagnosticSeverity::Error: return "error";
        case EditorDiagnosticSeverity::Warning: return "warning";
        default: return "info";
    }
}
} // namespace

bool SetupCheckReport::Clean() const noexcept
{
    for (const auto& step : steps)
        if (!step.skipped && !step.passed) return false;
    return !steps.empty();
}

std::string SetupCheckReport::ToText() const
{
    std::string text = "Saga setup check\n";
    for (const auto& step : steps)
    {
        text += std::string("  ") + (step.skipped ? "- " : step.passed ? "ok " : "x ") +
            step.title + (step.skipped ? " (not checked)" : "") + "\n";
        for (const auto& problem : step.problems)
        {
            text += std::string("      ") +
                (problem.severity == EditorDiagnosticSeverity::Error ? "x " :
                 problem.severity == EditorDiagnosticSeverity::Warning ? "! " : "i ") +
                problem.message;
            if (!problem.location.resource.empty()) text += " (" + problem.location.resource + ")";
            text += "\n";
        }
        if (!step.passed && !step.skipped && !step.fix.empty())
            text += "      What to do: " + step.fix + "\n";
    }
    text += Clean() ? "Saga is ready: a new project opens and plays here.\n"
                    : "Saga is not ready yet. Fix the first step marked x, then check again.\n";
    return text;
}

std::string SetupCheckReport::ToJson() const
{
    nlohmann::json rows = nlohmann::json::array();
    for (const auto& step : steps)
    {
        nlohmann::json problems = nlohmann::json::array();
        for (const auto& problem : step.problems)
            problems.push_back({{"severity", SeverityWord(problem.severity)},
                {"code", problem.code}, {"message", problem.message},
                {"path", problem.location.resource}});
        rows.push_back({{"id", step.id}, {"title", step.title}, {"passed", step.passed},
            {"skipped", step.skipped}, {"fix", step.fix}, {"problems", problems}});
    }
    return nlohmann::json{{"schemaVersion", 1}, {"tool", "saga-setup-check"},
                          {"ready", Clean()}, {"testProject", PathToUtf8(testProject)},
                          {"steps", rows}}
        .dump(2, ' ', false, nlohmann::json::error_handler_t::replace);
}

fs::path DefaultProjectsFolder()
{
#ifdef _WIN32
    PWSTR documents = nullptr;
    fs::path result;
    if (SUCCEEDED(::SHGetKnownFolderPath(FOLDERID_Documents, KF_FLAG_DEFAULT, nullptr,
                                         &documents)) && documents)
        result = fs::path(documents) / "Saga Projects";
    ::CoTaskMemFree(documents);
    if (!result.empty()) return result;
    if (const auto* profile = _wgetenv(L"USERPROFILE"))
        return fs::path(profile) / "Documents" / "Saga Projects";
    return {};
#else
    const char* home = std::getenv("HOME");
    if (!home || !*home) return {};
    std::error_code error;
    const auto documents = SagaEngine::Core::PathFromUtf8(home) / "Documents";
    return (fs::is_directory(documents, error) ? documents :
            SagaEngine::Core::PathFromUtf8(home)) / "Saga Projects";
#endif
}

SetupCheckReport CheckSetup(const SetupCheckRequest& request)
{
    SetupCheckReport report;
    const auto add = [&report](SetupCheckStep step)
    {
        report.steps.push_back(std::move(step));
        return report.steps.back().passed;
    };
    const auto skip = [&report](std::vector<std::pair<const char*, const char*>> rest)
    {
        for (const auto& [id, title] : rest)
        {
            auto step = MakeStep(id, title);
            step.skipped = true;
            report.steps.push_back(std::move(step));
        }
    };
    const auto product = request.productExecutable;
    const auto folder = request.projectsFolder.empty() ? DefaultProjectsFolder()
                                                       : request.projectsFolder;

    // Each step needs the one before it, so the first failure ends the run
    // and the rest are listed as not checked.
    const std::vector<std::pair<const char*, const char*>> later{
        {"tools", "Installed tools"}, {"folder", "Project folder"},
        {"create", "New project"}, {"play", "Play"}};
    const auto stopAfter = [&](std::size_t done)
    {
        skip({later.begin() + static_cast<std::ptrdiff_t>(done), later.end()});
        return report;
    };
    if (!add(TextStep())) return stopAfter(0);
    if (!add(ToolsStep(product))) return stopAfter(1);
    if (!add(FolderStep(folder))) return stopAfter(2);
    if (request.quick) return report;

    // A check that was cut short, say by closing Saga, left its project.
    std::error_code ignored;
    for (const auto& entry : fs::directory_iterator(folder, ignored))
        if (entry.is_directory(ignored) &&
            PathToUtf8(entry.path().filename()).starts_with(".saga-setup-check-"))
            fs::remove_all(entry.path(), ignored);

    // The test project sits where the creator's own projects go, so it meets
    // the same folder names, sync and antivirus rules they do.
    const auto destination = folder / (".saga-setup-check-" + Stamp());
    report.testProject = destination;
    auto tool = request.projectTool ? request.projectTool :
        std::make_shared<SagaProjectKitClient>(
            ResolveEditorToolchain(product).managedRuntime, request.toolTimeout);
    EditorDocumentWorkspace workspace(tool);
    const auto created = workspace.CreateProject(MakeProjectTemplateRequest(
        ProjectTemplateId::StarterArena, destination, "Saga Setup Check", product));
    auto create = MakeStep("create", "New project", created.passed);
    for (const auto& diagnostic : created.diagnostics)
        create.problems.push_back(Problem(diagnostic));
    if (!created.passed)
    {
        if (create.problems.empty())
            create.problems.push_back(Problem(EditorDiagnosticSeverity::Error,
                "Setup.Create.Failed", "Saga could not create and open a new project.",
                destination));
        create.fix = "Copy this report into a bug report for Saga. Until it is fixed, a "
                     "project folder with only English letters in its path may work.";
    }
    const bool canPlay = add(std::move(create));

    if (canPlay)
    {
        PlayCheckRequest play;
        play.runtimeExecutable = request.runtimeExecutable;
        play.playFor = request.playFor;
        play.playSessionId = "saga-setup-check";
        const auto played = CheckGame(workspace, play);
        auto step = MakeStep("play", "Play", played.played);
        for (const auto& problem : played.problems)
            if (problem.severity == EditorDiagnosticSeverity::Error || !played.played)
                step.problems.push_back(problem);
        if (!played.played)
            step.fix = "Check that your antivirus lets SagaRuntime start, then check again.";
        add(std::move(step));
    }
    else
    {
        skip({{"play", "Play"}});
    }
    workspace.Close();
    if (!request.keepProject)
    {
        fs::remove_all(destination, ignored);
        report.testProject.clear();
    }
    return report;
}

} // namespace SagaEditor
