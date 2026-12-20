// SPDX-License-Identifier: MPL-2.0
/// @file SceneBatchCheck.h
/// @brief Unattended editor transactions on disposable scene copies.

#pragma once

#include <QStringList>

namespace SagaEditorLab
{

/// Arguments after --check-scenes: --report <new.json> [--recovery] [--bulk] <scene> [<scene> ...].
/// Recovery checks unsaved changes and conflicting saves on the same private copy.
/// Bulk duplicates a hierarchy and deletes 256 selected children on a separate copy.
/// Returns 0 on success, 1 for scene failures and 2 for usage or report errors.
[[nodiscard]] int RunSceneBatchCheck(const QStringList& arguments);

} // namespace SagaEditorLab
