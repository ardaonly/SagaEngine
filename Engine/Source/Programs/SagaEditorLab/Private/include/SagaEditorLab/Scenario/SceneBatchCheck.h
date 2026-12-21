// SPDX-License-Identifier: MPL-2.0
/// @file SceneBatchCheck.h
/// @brief Unattended editor transactions on disposable scene copies.

#pragma once

#include <QStringList>

#include <memory>

namespace SagaEditor
{
class IProjectToolClient;
}

namespace SagaEditorLab
{

/// After --check-scenes use --report <new.json>, optional --recovery and --bulk,
/// then scene paths, --project <manifest or directory> or --retry-failed <previous.json>.
/// Retry inherits the previous checks. A report with no failed scenes returns 2.
/// Recovery checks unsaved changes and conflicting saves on the same private copy.
/// Bulk duplicates a hierarchy, checks action targets and deletes 256 selected children.
/// The two surviving switches are reported in bulkBindings after save and reopen.
/// Returns 0 on success, 1 for project or scene failures and 2 for usage or report errors.
[[nodiscard]] int RunSceneBatchCheck(
    const QStringList& arguments, std::shared_ptr<SagaEditor::IProjectToolClient> projectClient = {});

} // namespace SagaEditorLab
