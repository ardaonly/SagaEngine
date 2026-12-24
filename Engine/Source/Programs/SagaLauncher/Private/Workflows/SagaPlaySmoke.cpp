// SPDX-License-Identifier: MPL-2.0

#include "Workflows/SagaPlaySmoke.h"

#include "SagaEditor/Diagnostics/EditorDiagnosticsService.h"
#include "SagaEditor/Packages/PackageWorkflowController.h"
#include "SagaEditor/Play/RuntimeProcessController.h"
#include "SagaEditor/Project/SagaProjectKitClient.h"
#include "SagaEditor/Scripting/ScriptAnalysisCoordinator.h"
#include "SagaEditor/Scripting/ScriptProjectionSession.h"
#include "SagaEditor/Workspace/EditorDocumentWorkspace.h"

#include <nlohmann/json.hpp>

#include <fstream>
#include <memory>
#include <thread>

namespace SagaProduct
{
namespace
{
const char* StateName(SagaEditor::RuntimePlayState state)
{
    using State = SagaEditor::RuntimePlayState;
    switch (state)
    {
    case State::Idle: return "Idle";
    case State::Preparing: return "Preparing";
    case State::Starting: return "Starting";
    case State::Running: return "Running";
    case State::Stopping: return "Stopping";
    case State::Completed: return "Completed";
    case State::Failed: return "Failed";
    }
    return "Unknown";
}

nlohmann::json Diagnostics(const std::vector<SagaEditor::DocumentDiagnostic>& diagnostics)
{
    auto list = nlohmann::json::array();
    for (const auto& diagnostic : diagnostics)
        list.push_back({{"code", diagnostic.code}, {"message", diagnostic.message},
                        {"path", diagnostic.path.string()}, {"line", diagnostic.line}});
    return list;
}

std::string FirstProblem(const std::vector<SagaEditor::DocumentDiagnostic>& diagnostics)
{
    return diagnostics.empty() ? std::string{}
        : diagnostics.front().code + ": " + diagnostics.front().message;
}

bool WriteReport(const std::filesystem::path& path, const nlohmann::json& report)
{
    std::error_code error;
    if (path.has_parent_path()) std::filesystem::create_directories(path.parent_path(), error);
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    file << report.dump(2) << '\n';
    return static_cast<bool>(file);
}
} // namespace

SagaPlaySmokeResult RunPlaySmoke(const SagaPlaySmokeRequest& request)
{
    SagaPlaySmokeResult result;
    nlohmann::json report = {
        {"schema", "saga.play-smoke.v1"},
        {"project", request.projectManifestPath.string()},
        {"saga", request.executablePath.string()},
    };

    const auto toolchain = SagaEditor::ResolveEditorToolchain(request.executablePath);
    report["toolchain"] = {
        {"engineRoot", toolchain.engineRoot.string()},
        {"runtimeBridge", toolchain.runtimeBridge.string()},
    };

    SagaEditor::EditorDocumentWorkspace workspace(
        std::make_shared<SagaEditor::SagaProjectKitClient>(toolchain.managedRuntime));
    if (!workspace.OpenProject(request.projectManifestPath))
    {
        result.state = "NotOpened";
        result.problem = FirstProblem(workspace.LastOpenDiagnostics());
        if (result.problem.empty()) result.problem = "The project could not be opened.";
        report["state"] = result.state;
        report["problem"] = result.problem;
        report["diagnostics"] = Diagnostics(workspace.LastOpenDiagnostics());
        (void)WriteReport(request.reportPath, report);
        return result;
    }

    // The editor refreshes the project's packages when it opens a project
    // (the Packages panel's OpenOrRefresh, with EditorHost's parts); Play
    // itself only verifies the generation that refresh selected.
    {
        SagaEditor::ProjectReadinessSession readiness;
        SagaEditor::PackageStateCatalog catalog;
        SagaEditor::PackageModuleWorkflow workflow(readiness, catalog);
        SagaEditor::ScriptAnalysisCoordinator analysis;
        SagaEditor::ScriptProjectionSession projection;
        SagaEditor::EditorDiagnosticsService diagnostics;
        SagaEditor::PackageWorkflowController packages(workspace, readiness, catalog,
            workflow, analysis, projection, diagnostics);
        const auto refreshed = packages.OpenOrRefresh();
        const bool applied = refreshed.status == SagaEditor::PackageWorkflowStatus::Applied ||
            refreshed.status == SagaEditor::PackageWorkflowStatus::NoChanges;
        report["packages"] = {{"applied", applied}, {"code", refreshed.code},
                              {"message", refreshed.message}};
        if (!applied)
        {
            result.state = "PackagesNotReady";
            result.problem = refreshed.code + ": " + refreshed.message;
            report["state"] = result.state;
            report["problem"] = result.problem;
            workspace.Close();
            (void)WriteReport(request.reportPath, report);
            return result;
        }
    }

    SagaEditor::RuntimeProcessLaunchRequest launch;
    launch.playSessionId = "package-play-smoke-" +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    // The same SagaRuntime the editor's Play button starts.
    launch.runtimeExecutable = request.executablePath.parent_path() / "SagaRuntime";
    launch.headless = true;
    launch.startupTimeout = request.startupLimit;
    launch.runtimeTimeout = request.startupLimit + std::chrono::seconds(60);

    SagaEditor::RuntimeProcessController controller;
    bool reachedRunning = false;
    if (controller.Start(workspace, launch))
    {
        using State = SagaEditor::RuntimePlayState;
        const auto giveUp = std::chrono::steady_clock::now() + request.startupLimit +
            std::chrono::seconds(30);
        for (auto state = controller.Snapshot().state;
             (state == State::Preparing || state == State::Starting) &&
             std::chrono::steady_clock::now() < giveUp;
             state = controller.Snapshot().state)
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        reachedRunning = controller.Snapshot().state == State::Running;
        if (reachedRunning) std::this_thread::sleep_for(std::chrono::seconds(1));
        controller.Stop();
    }
    controller.Shutdown();
    const auto played = controller.Snapshot();

    result.state = StateName(played.state);
    const bool runtimeOk = played.runtimeResult.has_value() &&
        played.runtimeResult->Successful() && played.runtimeResult->framesExecuted > 1;
    result.ok = reachedRunning && played.state == SagaEditor::RuntimePlayState::Completed &&
        runtimeOk;
    if (!result.ok)
    {
        result.problem = played.diagnosticCode.empty() ? FirstProblem(played.diagnostics)
            : played.diagnosticCode + ": " + played.message;
        if (result.problem.empty())
            result.problem = reachedRunning ? "The game ran but did not end cleanly."
                                            : "The game never started.";
    }

    report["state"] = result.state;
    report["reachedRunning"] = reachedRunning;
    report["ok"] = result.ok;
    report["problem"] = result.problem;
    report["diagnosticCode"] = played.diagnosticCode;
    report["message"] = played.message;
    report["diagnostics"] = Diagnostics(played.diagnostics);
    report["exitCode"] = played.exitCode;
    if (played.runtimeResult)
    {
        report["runtime"] = {
            {"status", played.runtimeResult->status},
            {"exitCode", played.runtimeResult->exitCode},
            {"framesExecuted", played.runtimeResult->framesExecuted},
            {"log", played.runtimeResult->logPath.value_or("")},
        };
    }
    workspace.Close();
    if (!WriteReport(request.reportPath, report) && result.ok)
    {
        result.ok = false;
        result.problem = "Could not write " + request.reportPath.string();
    }
    return result;
}
} // namespace SagaProduct
