// SPDX-License-Identifier: MPL-2.0

#include "SagaEditor/Play/PlayCheck.h"

#include "SagaEditor/Play/PlayProblemReport.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <thread>

namespace SagaEditor
{
namespace
{
bool Ended(const RuntimePlayState state)
{
    return state == RuntimePlayState::Completed || state == RuntimePlayState::Failed ||
           state == RuntimePlayState::Idle;
}

const char* SeverityWord(const EditorDiagnosticSeverity severity)
{
    switch (severity)
    {
        case EditorDiagnosticSeverity::Error: return "error";
        case EditorDiagnosticSeverity::Warning: return "warning";
        default: return "info";
    }
}
} // namespace

std::size_t PlayCheckReport::Errors() const noexcept
{
    return static_cast<std::size_t>(std::count_if(problems.begin(), problems.end(),
        [](const auto& problem) { return problem.severity == EditorDiagnosticSeverity::Error; }));
}

std::size_t PlayCheckReport::Warnings() const noexcept
{
    return static_cast<std::size_t>(std::count_if(problems.begin(), problems.end(),
        [](const auto& problem) { return problem.severity == EditorDiagnosticSeverity::Warning; }));
}

std::string PlayCheckReport::ToText(const std::string_view projectName) const
{
    std::string text = "Saga Check: " + std::string(projectName) + "\n";
    if (played)
        text += "  The game started and played for " + std::to_string(frames) + " frames.\n";
    else
        text += "  Play stops before the game can play.\n";
    for (const auto& problem : problems)
    {
        text += std::string("  ") + (problem.severity == EditorDiagnosticSeverity::Error ? "x " : "! ") +
            problem.message;
        if (!problem.location.resource.empty())
        {
            text += " (" + std::filesystem::path(problem.location.resource).filename().string();
            if (problem.location.line > 0) text += " line " + std::to_string(problem.location.line);
            text += ")";
        }
        text += "\n";
    }
    if (Clean()) text += "Nothing to fix: the game plays with nothing left out.\n";
    else if (played)
        text += "The game plays, but " + std::to_string(Warnings()) +
            (Warnings() == 1 ? " thing does" : " things do") + " not work.\n";
    else
        text += std::to_string(Errors()) + (Errors() == 1 ? " problem stops" : " problems stop") +
            " Play. Fix the first one, then check again.\n";
    return text;
}

std::string PlayCheckReport::ToJson() const
{
    nlohmann::json list = nlohmann::json::array();
    for (const auto& problem : problems)
        list.push_back({{"severity", SeverityWord(problem.severity)}, {"code", problem.code},
                        {"message", problem.message}, {"path", problem.location.resource},
                        {"line", problem.location.line}});
    return nlohmann::json{{"schemaVersion", 1}, {"played", played}, {"frames", frames},
                          {"errors", Errors()}, {"warnings", Warnings()}, {"problems", list}}
        .dump(2, ' ', false, nlohmann::json::error_handler_t::replace);
}

PlayCheckReport DescribePlayCheck(const RuntimeProcessSnapshot& snapshot)
{
    PlayCheckReport report;
    report.played = snapshot.state == RuntimePlayState::Completed && snapshot.runtimeResult &&
                    snapshot.runtimeResult->Successful();
    if (snapshot.runtimeResult) report.frames = snapshot.runtimeResult->framesExecuted;
    if (snapshot.state == RuntimePlayState::Failed)
        report.problems = DescribePlayFailure(snapshot).problems;
    else if (!report.played)
    {
        // It ran but did not end the normal way, such as a game that ignored Stop.
        EditorDiagnostic problem;
        problem.severity = EditorDiagnosticSeverity::Error;
        problem.source = kPlayDiagnosticSource;
        problem.code = snapshot.diagnosticCode.empty() ? "Play.Check.Incomplete" : snapshot.diagnosticCode;
        problem.message = snapshot.message.empty()
            ? "The game did not start and stop the normal way." : snapshot.message;
        report.problems.push_back(std::move(problem));
    }
    auto warnings = DescribePlayWarnings(snapshot.warnings).problems;
    report.problems.insert(report.problems.end(), std::make_move_iterator(warnings.begin()),
                           std::make_move_iterator(warnings.end()));
    return report;
}

PlayCheckReport CheckGame(EditorDocumentWorkspace& workspace, const PlayCheckRequest& request)
{
    RuntimeProcessController controller;
    RuntimeProcessLaunchRequest launch;
    launch.playSessionId = request.playSessionId;
    launch.runtimeExecutable = request.runtimeExecutable;
    launch.headless = true;
    launch.startupTimeout = request.startupTimeout;
    launch.runtimeTimeout = request.playFor + std::chrono::seconds(30);
    if (!controller.Start(workspace, launch))
    {
        PlayCheckReport report;
        EditorDiagnostic problem;
        problem.severity = EditorDiagnosticSeverity::Error;
        problem.source = kPlayDiagnosticSource;
        problem.code = "Play.Check.NotStarted";
        problem.message = "Saga Check could not start the game. Open the project and save it, then check again.";
        report.problems.push_back(std::move(problem));
        return report;
    }
    // Building the project and starting the game.
    const auto startDeadline = std::chrono::steady_clock::now() + request.startupTimeout +
        std::chrono::seconds(10);
    while (controller.CurrentPlayState() != RuntimePlayState::Running &&
           !Ended(controller.CurrentPlayState()) && std::chrono::steady_clock::now() < startDeadline)
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    // Playing, unless the game ends by itself first.
    if (controller.CurrentPlayState() == RuntimePlayState::Running)
    {
        const auto playUntil = std::chrono::steady_clock::now() + request.playFor;
        while (controller.CurrentPlayState() == RuntimePlayState::Running &&
               std::chrono::steady_clock::now() < playUntil)
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    controller.Stop();
    controller.Shutdown();
    return DescribePlayCheck(controller.Snapshot());
}

} // namespace SagaEditor
