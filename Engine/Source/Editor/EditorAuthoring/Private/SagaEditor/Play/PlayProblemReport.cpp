// SPDX-License-Identifier: MPL-2.0

#include "SagaEditor/Play/PlayProblemReport.h"

#include <algorithm>
#include <string_view>

namespace SagaEditor
{
namespace
{
/// Plain words for the failures a creator can meet without knowing the
/// pipeline; anything else keeps the message its producer wrote.
std::string Explain(const std::string& code, const std::string& message)
{
    if (code == "Play.Prepare.UnsavedDocuments") return "Save your changes, then press Play again.";
    if (code == "Play.Runtime.Crash") return "The game closed unexpectedly.";
    if (code == "Play.Runtime.StartupTimeout") return "The game took too long to start.";
    if (code == "Play.Runtime.StartupFailure") return "The game could not start. " + message;
    if (code == "Play.Runtime.RuntimeTimeout") return "The game ran longer than Play allows and was stopped.";
    if (code == "Build.Snapshot.PrivateClosureRequired" ||
        code == "Build.Snapshot.PrivateToolMissing" ||
        code == "Build.Snapshot.ClosureUnreadable")
        return "Saga's build tools are missing or damaged. Reinstall Saga, then try again.";
    if (code.rfind("Build.Snapshot.", 0) == 0 && code.find("Changed") != std::string::npos)
        return "A project file changed while the game was being built. Try again.";
    return message;
}

std::string Place(const DocumentDiagnostic& diagnostic)
{
    if (diagnostic.path.empty()) return {};
    auto place = diagnostic.path.filename().string();
    if (diagnostic.line > 0) place += " line " + std::to_string(diagnostic.line);
    return place;
}
} // namespace

PlayProblemReport DescribePlayFailure(const RuntimeProcessSnapshot& snapshot)
{
    if (snapshot.state != RuntimePlayState::Failed) return {};
    auto diagnostics = snapshot.diagnostics;
    if (diagnostics.empty())
        diagnostics.push_back({snapshot.diagnosticCode, snapshot.message, {}, 0, 0});
    return DescribeProblems(std::move(diagnostics), kPlayDiagnosticSource, "Play stopped");
}

PlayProblemReport DescribePlayWarnings(const std::vector<DocumentDiagnostic>& warnings)
{
    PlayProblemReport report;
    if (warnings.empty()) return report;
    for (const auto& warning : warnings)
    {
        EditorDiagnostic problem;
        problem.severity = EditorDiagnosticSeverity::Warning;
        problem.source = kPlayWarningSource;
        problem.code = warning.code;
        problem.message = warning.message;
        problem.location.resource = warning.path.generic_string();
        problem.location.line = static_cast<int>(warning.line);
        problem.location.column = static_cast<int>(warning.column);
        report.problems.push_back(std::move(problem));
    }
    report.statusMessage = "The game plays on, but " +
        (warnings.size() == 1 ? std::string("something does not work: ") + warnings.front().message
                              : std::to_string(warnings.size()) + " things do not work. See Problems.");
    return report;
}

PlayProblemReport DescribeProblems(std::vector<DocumentDiagnostic> diagnostics,
                                   const char* source, std::string_view headline)
{
    PlayProblemReport report;
    if (diagnostics.empty())
        diagnostics.push_back({"Problem.Unknown", "Something went wrong. Try again.", {}, 0, 0});
    // A problem in the creator's own file is the one to fix first.
    std::stable_sort(diagnostics.begin(), diagnostics.end(), [](const auto& left, const auto& right)
    { return (left.line > 0) > (right.line > 0); });
    for (const auto& diagnostic : diagnostics)
    {
        EditorDiagnostic problem;
        problem.severity = EditorDiagnosticSeverity::Error;
        problem.source = source;
        problem.code = diagnostic.code;
        problem.message = Explain(diagnostic.code, diagnostic.message);
        problem.location.resource = diagnostic.path.generic_string();
        problem.location.line = static_cast<int>(diagnostic.line);
        problem.location.column = static_cast<int>(diagnostic.column);
        report.problems.push_back(std::move(problem));
    }
    const auto& first = diagnostics.front();
    const auto place = Place(first);
    report.statusMessage = std::string(headline) + ": " + (place.empty() ? std::string{} : place + ": ") +
        report.problems.front().message;
    if (report.problems.size() > 1)
        report.statusMessage += " (" + std::to_string(report.problems.size() - 1) +
            " more in Problems)";
    return report;
}

} // namespace SagaEditor
