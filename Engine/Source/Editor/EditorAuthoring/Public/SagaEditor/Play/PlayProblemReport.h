// SPDX-License-Identifier: MPL-2.0

#pragma once

#include "SagaEditor/Diagnostics/EditorDiagnostic.h"
#include "SagaEditor/Play/RuntimeProcessController.h"

#include <string>
#include <string_view>
#include <vector>

namespace SagaEditor
{

/// Why Play stopped, said for a person: one line for the status bar and
/// every problem, with its file and line, for the Problems panel.
struct PlayProblemReport
{
    std::string statusMessage;
    std::vector<EditorDiagnostic> problems;
};

/// The Problems panel source Play reports under.
inline constexpr const char* kPlayDiagnosticSource = "play";

/// The Problems panel source Export Game reports under.
inline constexpr const char* kExportDiagnosticSource = "export";

/// The Problems panel source for what a game says went wrong while it keeps
/// playing. It stays after Play ends and is cleared when Play starts again.
inline constexpr const char* kPlayWarningSource = "play-warnings";

/// Empty for a Play session that has not failed.
[[nodiscard]] PlayProblemReport DescribePlayFailure(const RuntimeProcessSnapshot& snapshot);

/// What the running game said went wrong while it kept playing, as
/// warnings, and a status line that counts them. Empty for no warnings.
[[nodiscard]] PlayProblemReport DescribePlayWarnings(const std::vector<DocumentDiagnostic>& warnings);

/// The same report for any build step that failed: the creator's own files
/// first, plain words, and a status line that starts with the headline.
[[nodiscard]] PlayProblemReport DescribeProblems(std::vector<DocumentDiagnostic> diagnostics,
                                                 const char* source,
                                                 std::string_view headline);

} // namespace SagaEditor
