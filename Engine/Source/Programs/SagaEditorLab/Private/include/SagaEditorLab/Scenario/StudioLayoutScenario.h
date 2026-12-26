// SPDX-License-Identifier: MPL-2.0
/// @file StudioLayoutScenario.h
/// @brief EditorLab scenario for validating Saga Studio's layout.

#pragma once

#include "SagaEditorLab/Scenario/ScenarioStep.h"

#include <vector>

namespace SagaEditorLab
{

/// Opens the scene in Saga Studio's one layout while core services stay stable.
[[nodiscard]] std::vector<ScenarioStep> MakeStudioLayoutValidationScenario();

} // namespace SagaEditorLab
