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

/// Empty for a Play session that has not failed.
[[nodiscard]] PlayProblemReport DescribePlayFailure(const RuntimeProcessSnapshot& snapshot);

/// The same report for any build step that failed: the creator's own files
/// first, plain words, and a status line that starts with the headline.
[[nodiscard]] PlayProblemReport DescribeProblems(std::vector<DocumentDiagnostic> diagnostics,
                                                 const char* source,
                                                 std::string_view headline);

} // namespace SagaEditor
